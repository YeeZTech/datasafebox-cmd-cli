// 本地操作记录库的契约。
//
// 两条必须守住的性质：
//   1. 记录按 user_id 隔离。守护进程是单一全局会话，换账号登录后绝不能看到（更不能
//      删掉）上一个人的加密/传输流水——那里面是文件路径，属于用户隐私。
//   2. 发送端流水靠 transfer_id 做 Upsert：开始时写一条"进行中"，收尾时更新**同一行**。
//      一旦退化成两次 INSERT，界面上每次传输都会出现两条记录。
#include <QCoreApplication>
#include <QDir>
#include <cstdlib>
#include <iostream>
#include <string>

#include "bridge/app_paths.h"
#include "daemon/record_store.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

using daemon_rt::EncryptRecord;
using daemon_rt::RecordStore;
using daemon_rt::TransferRecord;

}  // namespace

int main(int argc, char* argv[]) {
  const std::string data_dir = "/tmp/dv_record_store_contract";
  ::setenv("DV_DATA_DIR", data_dir.c_str(), 1);
  QDir(QString::fromStdString(data_dir)).removeRecursively();
  QCoreApplication app(argc, argv);  // app_paths / QtSql 需要 Qt 运行时

  QString error;
  CHECK_OR_FAIL(RecordStore::Instance().Open(&error),
                "RecordStore::Open should succeed: " + error.toStdString());
  // 幂等：重复 Open 不应报错，也不该重建表。
  CHECK_OR_FAIL(RecordStore::Instance().Open(&error), "repeated Open should be a no-op");

  // ---- 加密记录：按用户隔离，按 domain 过滤，成败都记 ----
  {
    EncryptRecord ok_record;
    ok_record.user_id = QStringLiteral("user-a");
    ok_record.domain_code = QStringLiteral("DOM_1");
    ok_record.src_path = QStringLiteral("/data/a.xlsx");
    ok_record.dst_path = QStringLiteral("/data/a.xlsx.sealed");
    ok_record.size = 1024;
    ok_record.ok = true;
    RecordStore::Instance().AddEncryptRecord(ok_record);

    EncryptRecord failed;
    failed.user_id = QStringLiteral("user-a");
    failed.domain_code = QStringLiteral("DOM_2");
    failed.src_path = QStringLiteral("/data/b.bin");
    failed.ok = false;
    failed.error = QStringLiteral("公钥为空");
    RecordStore::Instance().AddEncryptRecord(failed);

    EncryptRecord other_user;
    other_user.user_id = QStringLiteral("user-b");
    other_user.domain_code = QStringLiteral("DOM_1");
    other_user.src_path = QStringLiteral("/data/secret.txt");
    other_user.ok = true;
    RecordStore::Instance().AddEncryptRecord(other_user);

    const auto all_a =
        RecordStore::Instance().ListEncryptRecords(QStringLiteral("user-a"), QString(), 0);
    CHECK_OR_FAIL(all_a.size() == 2, "user-a should see exactly its own 2 records, got " +
                                         std::to_string(all_a.size()));
    for (const EncryptRecord& record : all_a) {
      CHECK_OR_FAIL(record.user_id == QStringLiteral("user-a"),
                    "another user's encrypt record leaked into the listing");
    }

    // 失败的那条也必须在（"加密失败"同样是一条需要留痕的记录）。
    bool saw_failure = false;
    for (const EncryptRecord& record : all_a) {
      if (!record.ok) {
        saw_failure = true;
        CHECK_OR_FAIL(record.error == QStringLiteral("公钥为空"), "failure reason should persist");
      }
    }
    CHECK_OR_FAIL(saw_failure, "a failed encrypt must still be recorded");

    const auto dom1 = RecordStore::Instance().ListEncryptRecords(QStringLiteral("user-a"),
                                                                 QStringLiteral("DOM_1"), 0);
    CHECK_OR_FAIL(dom1.size() == 1, "the domain filter should narrow to 1 record");
    CHECK_OR_FAIL(dom1[0].dst_path == QStringLiteral("/data/a.xlsx.sealed"),
                  "dst_path should round-trip");
  }

  // ---- 传输记录：同一个 transfer_id 必须 Upsert 成一行 ----
  {
    TransferRecord running;
    running.user_id = QStringLiteral("user-a");
    running.transfer_id = QStringLiteral("TR_1");
    running.direction = daemon_rt::kTransferDirectionSend;
    running.file_path = QStringLiteral("/data/a.xlsx.sealed");
    running.file_name = QStringLiteral("a.xlsx.sealed");
    running.size = 2048;
    running.started_at = 1000;
    running.status = daemon_rt::kTransferStatusRunning;
    RecordStore::Instance().UpsertTransferRecord(running);

    TransferRecord finished = running;
    finished.room_code = QStringLiteral("A1B2C3");
    finished.bytes = 2048;
    finished.finished_at = 1100;
    finished.status = daemon_rt::kTransferStatusOk;
    RecordStore::Instance().UpsertTransferRecord(finished);

    const auto records = RecordStore::Instance().ListTransferRecords(QStringLiteral("user-a"), 0);
    CHECK_OR_FAIL(records.size() == 1, "the same transfer_id must collapse to one row, got " +
                                           std::to_string(records.size()));
    CHECK_OR_FAIL(records[0].status == daemon_rt::kTransferStatusOk, "status should be updated");
    CHECK_OR_FAIL(records[0].room_code == QStringLiteral("A1B2C3"), "room_code should be updated");
    CHECK_OR_FAIL(records[0].started_at == 1000, "started_at should survive the update");
  }

  // ---- 接收端：没有 transfer_id，多条互不覆盖 ----
  {
    TransferRecord recv;
    recv.user_id = QStringLiteral("user-a");
    recv.direction = daemon_rt::kTransferDirectionRecv;
    recv.file_path = QStringLiteral("/inbox/x.sealed");
    recv.file_name = QStringLiteral("x.sealed");
    recv.status = daemon_rt::kTransferStatusOk;
    RecordStore::Instance().UpsertTransferRecord(recv);
    recv.file_path = QStringLiteral("/inbox/y.sealed");
    recv.file_name = QStringLiteral("y.sealed");
    RecordStore::Instance().UpsertTransferRecord(recv);

    const auto records = RecordStore::Instance().ListTransferRecords(QStringLiteral("user-a"), 0);
    // 1 条发送 + 2 条接收
    CHECK_OR_FAIL(records.size() == 3,
                  "empty transfer_id rows must not collapse into each other, got " +
                      std::to_string(records.size()));
  }

  // ---- 删除：只能删自己的 ----
  {
    TransferRecord other;
    other.user_id = QStringLiteral("user-b");
    other.transfer_id = QStringLiteral("TR_B");
    other.direction = daemon_rt::kTransferDirectionSend;
    other.file_path = QStringLiteral("/data/b.sealed");
    other.status = daemon_rt::kTransferStatusOk;
    RecordStore::Instance().UpsertTransferRecord(other);

    const auto b_records = RecordStore::Instance().ListTransferRecords(QStringLiteral("user-b"), 0);
    CHECK_OR_FAIL(b_records.size() == 1, "user-b should see only its own transfer");
    const int64_t victim = b_records[0].id;

    // user-a 拿着 user-b 的行 id 来删，必须删不掉。
    CHECK_OR_FAIL(!RecordStore::Instance().DeleteTransferRecord(QStringLiteral("user-a"), victim),
                  "deleting another user's record must fail");
    CHECK_OR_FAIL(
        RecordStore::Instance().ListTransferRecords(QStringLiteral("user-b"), 0).size() == 1,
        "the record must survive a cross-user delete attempt");

    // 本人删则成功。
    CHECK_OR_FAIL(RecordStore::Instance().DeleteTransferRecord(QStringLiteral("user-b"), victim),
                  "the owner should be able to delete its own record");
    CHECK_OR_FAIL(RecordStore::Instance().ListTransferRecords(QStringLiteral("user-b"), 0).empty(),
                  "the record should be gone after the owner deleted it");
  }

  // ---- limit 生效 ----
  {
    const auto limited = RecordStore::Instance().ListTransferRecords(QStringLiteral("user-a"), 2);
    CHECK_OR_FAIL(limited.size() == 2, "limit should cap the result set");
  }

  QDir(QString::fromStdString(data_dir)).removeRecursively();
  std::cout << "record store contract OK" << std::endl;
  return 0;
}
