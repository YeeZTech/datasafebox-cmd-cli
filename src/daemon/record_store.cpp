#include "daemon/record_store.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>
#include <atomic>
#include <iostream>

#include "bridge/app_paths.h"

namespace daemon_rt {
namespace {

// 默认构造的 QString 是 null，Qt 会把它绑成 SQL NULL，撞上列上的 NOT NULL 约束。
// 这条路径在生产里很常见——加密成功时 error 就是个空 QString——因此所有文本绑定
// 一律先归一化成空串。
QVariant Text(const QString& value) { return QVariant(value.isNull() ? QString("") : value); }

bool Exec(QSqlDatabase db, const QString& sql, QString* error) {
  QSqlQuery query(db);
  if (query.exec(sql)) {
    return true;
  }
  if (error != nullptr) {
    *error = query.lastError().text();
  }
  return false;
}

bool EnsureSchema(QSqlDatabase db, QString* error) {
  // WAL：写入点在传输/加密收尾，读取点是另一条 gRPC 调用，别互相阻塞。
  Exec(db, QStringLiteral("PRAGMA journal_mode=WAL"), nullptr);

  const char* const kSchema[] = {
      "CREATE TABLE IF NOT EXISTS encrypt_record ("
      "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "  user_id TEXT NOT NULL,"
      "  domain_code TEXT NOT NULL DEFAULT '',"
      "  src_path TEXT NOT NULL DEFAULT '',"
      "  dst_path TEXT NOT NULL DEFAULT '',"
      "  size INTEGER NOT NULL DEFAULT 0,"
      "  created_at INTEGER NOT NULL DEFAULT 0,"
      "  ok INTEGER NOT NULL DEFAULT 0,"
      "  error TEXT NOT NULL DEFAULT '')",
      "CREATE INDEX IF NOT EXISTS idx_encrypt_user ON encrypt_record(user_id, created_at DESC)",
      "CREATE TABLE IF NOT EXISTS transfer_record ("
      "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "  user_id TEXT NOT NULL,"
      "  transfer_id TEXT NOT NULL DEFAULT '',"
      "  direction INTEGER NOT NULL DEFAULT 1,"
      "  file_path TEXT NOT NULL DEFAULT '',"
      "  file_name TEXT NOT NULL DEFAULT '',"
      "  size INTEGER NOT NULL DEFAULT 0,"
      "  bytes INTEGER NOT NULL DEFAULT 0,"
      "  room_code TEXT NOT NULL DEFAULT '',"
      "  domain_code TEXT NOT NULL DEFAULT '',"
      "  instance_code TEXT NOT NULL DEFAULT '',"
      "  started_at INTEGER NOT NULL DEFAULT 0,"
      "  finished_at INTEGER NOT NULL DEFAULT 0,"
      "  status INTEGER NOT NULL DEFAULT 0,"
      "  error TEXT NOT NULL DEFAULT '')",
      "CREATE INDEX IF NOT EXISTS idx_transfer_user ON transfer_record(user_id, started_at DESC)",
      // transfer_id 唯一，Upsert 才能靠它把"开始"与"收尾"合成同一行。空串（接收端）
      // 可能重复，故用部分索引把它排除在唯一约束之外。
      "CREATE UNIQUE INDEX IF NOT EXISTS idx_transfer_id ON transfer_record(transfer_id) "
      "  WHERE transfer_id <> ''",
  };
  for (const char* sql : kSchema) {
    if (!Exec(db, QLatin1String(sql), error)) {
      return false;
    }
  }
  return true;
}

std::atomic<uint64_t> g_connection_seq{0};

// 连接与线程同生共死。
//
// 不能只拿线程 id 当连接名缓存：gRPC 线程池的线程会退出，而 pthread id 会被后来
// 的线程复用。一旦复用到某个属于已退出线程的连接上，Qt 会拒绝交出它并报
// "database does not belong to the calling thread" + "database not open"——本记录
// 库此前每次读写都失败，正是这个原因。
//
// 因此：连接名用全局自增序号（永不重名），并靠 thread_local 的析构在线程退出时
// 注销连接，不给下一个线程留下任何可复用的残留。
struct ThreadConnection {
  QString name;
  ~ThreadConnection() {
    if (name.isEmpty()) {
      return;
    }
    {
      QSqlDatabase db = QSqlDatabase::database(name, /*open=*/false);
      if (db.isValid()) {
        db.close();
      }
    }
    QSqlDatabase::removeDatabase(name);
  }
};

}  // namespace

RecordStore& RecordStore::Instance() {
  static RecordStore store;
  return store;
}

QSqlDatabase RecordStore::ConnectionForCurrentThread(QString* error) const {
  if (db_path_.isEmpty()) {
    return QSqlDatabase();
  }
  static thread_local ThreadConnection tls;
  if (!tls.name.isEmpty()) {
    QSqlDatabase existing = QSqlDatabase::database(tls.name, /*open=*/false);
    if (existing.isValid() && existing.isOpen()) {
      return existing;
    }
    // 连接意外失效：丢弃重开，别把坏连接一直传下去。
    QSqlDatabase::removeDatabase(tls.name);
    tls.name.clear();
  }

  const QString name =
      QStringLiteral("dv_records_%1").arg(g_connection_seq.fetch_add(1, std::memory_order_relaxed));
  QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
  db.setDatabaseName(db_path_);
  if (!db.open()) {
    if (error != nullptr) {
      *error = db.lastError().text();
    }
    QSqlDatabase::removeDatabase(name);
    return QSqlDatabase();
  }
  if (!EnsureSchema(db, error)) {
    db.close();
    QSqlDatabase::removeDatabase(name);
    return QSqlDatabase();
  }
  tls.name = name;
  return db;
}

bool RecordStore::Open(QString* error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (opened_) {
    return true;
  }
  QString ignored;
  if (!app_paths::EnsureDataRoot(&ignored)) {
    if (error != nullptr) {
      *error = QStringLiteral("数据根不可用: ") + ignored;
    }
    return false;
  }

  db_path_ = app_paths::DataRoot() + QStringLiteral("/records.db");
  QString open_error;
  if (!ConnectionForCurrentThread(&open_error).isOpen()) {
    if (error != nullptr) {
      *error = open_error;
    }
    db_path_.clear();
    return false;
  }
  // 记录里含文件路径，属于用户隐私；库文件仅属主可读写。
  QFile::setPermissions(db_path_, QFile::ReadOwner | QFile::WriteOwner);

  opened_ = true;
  return true;
}

void RecordStore::AddEncryptRecord(const EncryptRecord& record) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!opened_) {
    return;
  }
  QSqlQuery query(ConnectionForCurrentThread(nullptr));
  query.prepare(QStringLiteral(
      "INSERT INTO encrypt_record (user_id, domain_code, src_path, dst_path, size, created_at,"
      " ok, error) VALUES (?, ?, ?, ?, ?, ?, ?, ?)"));
  query.addBindValue(Text(record.user_id));
  query.addBindValue(Text(record.domain_code));
  query.addBindValue(Text(record.src_path));
  query.addBindValue(Text(record.dst_path));
  query.addBindValue(static_cast<qlonglong>(record.size));
  query.addBindValue(static_cast<qlonglong>(
      record.created_at != 0 ? record.created_at : QDateTime::currentSecsSinceEpoch()));
  query.addBindValue(record.ok ? 1 : 0);
  query.addBindValue(Text(record.error));
  if (!query.exec()) {
    // 记录写失败不影响加密本身已经完成的事实，只留日志。
    std::cerr << "dvagentd: 写入加密记录失败: " << query.lastError().text().toStdString()
              << std::endl;
  }
}

std::vector<EncryptRecord> RecordStore::ListEncryptRecords(const QString& user_id,
                                                           const QString& domain_code,
                                                           int limit) const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<EncryptRecord> result;
  if (!opened_) {
    return result;
  }
  QSqlQuery query(ConnectionForCurrentThread(nullptr));
  const bool by_domain = !domain_code.trimmed().isEmpty();
  query.prepare(QStringLiteral("SELECT id, user_id, domain_code, src_path, dst_path, size,"
                               " created_at, ok, error FROM encrypt_record WHERE user_id = ?") +
                (by_domain ? QStringLiteral(" AND domain_code = ?") : QString()) +
                QStringLiteral(" ORDER BY created_at DESC, id DESC LIMIT ?"));
  query.addBindValue(Text(user_id));
  if (by_domain) {
    query.addBindValue(Text(domain_code.trimmed()));
  }
  query.addBindValue(limit > 0 ? limit : 200);
  if (!query.exec()) {
    std::cerr << "dvagentd: 读取加密记录失败: " << query.lastError().text().toStdString()
              << std::endl;
    return result;
  }
  while (query.next()) {
    EncryptRecord record;
    record.id = query.value(0).toLongLong();
    record.user_id = query.value(1).toString();
    record.domain_code = query.value(2).toString();
    record.src_path = query.value(3).toString();
    record.dst_path = query.value(4).toString();
    record.size = static_cast<uint64_t>(query.value(5).toLongLong());
    record.created_at = query.value(6).toLongLong();
    record.ok = query.value(7).toInt() != 0;
    record.error = query.value(8).toString();
    result.push_back(std::move(record));
  }
  return result;
}

void RecordStore::UpsertTransferRecord(const TransferRecord& record) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!opened_) {
    return;
  }
  QSqlQuery query(ConnectionForCurrentThread(nullptr));
  if (record.transfer_id.isEmpty()) {
    // 接收端：没有 transfer_id，直接插一条终态记录。
    query.prepare(QStringLiteral(
        "INSERT INTO transfer_record (user_id, transfer_id, direction, file_path, file_name,"
        " size, bytes, room_code, domain_code, instance_code, started_at, finished_at, status,"
        " error) VALUES (?, '', ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(Text(record.user_id));
    query.addBindValue(record.direction);
    query.addBindValue(Text(record.file_path));
    query.addBindValue(Text(record.file_name));
    query.addBindValue(static_cast<qlonglong>(record.size));
    query.addBindValue(static_cast<qlonglong>(record.bytes));
    query.addBindValue(Text(record.room_code));
    query.addBindValue(Text(record.domain_code));
    query.addBindValue(Text(record.instance_code));
    query.addBindValue(static_cast<qlonglong>(record.started_at));
    query.addBindValue(static_cast<qlonglong>(record.finished_at));
    query.addBindValue(record.status);
    query.addBindValue(Text(record.error));
    if (!query.exec()) {
      std::cerr << "dvagentd: 写入传输记录失败: " << query.lastError().text().toStdString()
                << std::endl;
    }
    return;
  }

  // 发送端：同一个 transfer_id 先写一条 running，收尾时更新**同一行**。
  //
  // 先 UPDATE、影响行数为 0 再 INSERT，而不是用 SQLite 的 UPSERT：
  // ON CONFLICT 的冲突目标必须是**非部分**唯一索引，而 transfer_id 上的唯一索引带
  // `WHERE transfer_id <> ''`（接收端那些空串行必须能重复），用不了。
  // 这里的"先查再改"没有竞态：所有写入都由本类的 mutex_ 串行化。
  query.prepare(
      QStringLiteral("UPDATE transfer_record SET file_name = ?, size = ?, bytes = ?, room_code = ?,"
                     " finished_at = ?, status = ?, error = ? WHERE transfer_id = ?"));
  query.addBindValue(Text(record.file_name));
  query.addBindValue(static_cast<qlonglong>(record.size));
  query.addBindValue(static_cast<qlonglong>(record.bytes));
  query.addBindValue(Text(record.room_code));
  query.addBindValue(static_cast<qlonglong>(record.finished_at));
  query.addBindValue(record.status);
  query.addBindValue(Text(record.error));
  query.addBindValue(Text(record.transfer_id));
  if (!query.exec()) {
    std::cerr << "dvagentd: 更新传输记录失败: " << query.lastError().text().toStdString()
              << std::endl;
    return;
  }
  if (query.numRowsAffected() > 0) {
    return;
  }

  QSqlQuery insert(ConnectionForCurrentThread(nullptr));
  insert.prepare(QStringLiteral(
      "INSERT INTO transfer_record (user_id, transfer_id, direction, file_path, file_name,"
      " size, bytes, room_code, domain_code, instance_code, started_at, finished_at, status,"
      " error) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
  insert.addBindValue(Text(record.user_id));
  insert.addBindValue(Text(record.transfer_id));
  insert.addBindValue(record.direction);
  insert.addBindValue(Text(record.file_path));
  insert.addBindValue(Text(record.file_name));
  insert.addBindValue(static_cast<qlonglong>(record.size));
  insert.addBindValue(static_cast<qlonglong>(record.bytes));
  insert.addBindValue(Text(record.room_code));
  insert.addBindValue(Text(record.domain_code));
  insert.addBindValue(Text(record.instance_code));
  insert.addBindValue(static_cast<qlonglong>(record.started_at));
  insert.addBindValue(static_cast<qlonglong>(record.finished_at));
  insert.addBindValue(record.status);
  insert.addBindValue(Text(record.error));
  if (!insert.exec()) {
    std::cerr << "dvagentd: 写入传输记录失败: " << insert.lastError().text().toStdString()
              << std::endl;
  }
}

std::vector<TransferRecord> RecordStore::ListTransferRecords(const QString& user_id,
                                                             int limit) const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<TransferRecord> result;
  if (!opened_) {
    return result;
  }
  QSqlQuery query(ConnectionForCurrentThread(nullptr));
  query.prepare(QStringLiteral(
      "SELECT id, user_id, transfer_id, direction, file_path, file_name, size, bytes, room_code,"
      " domain_code, instance_code, started_at, finished_at, status, error FROM transfer_record"
      " WHERE user_id = ? ORDER BY started_at DESC, id DESC LIMIT ?"));
  query.addBindValue(Text(user_id));
  query.addBindValue(limit > 0 ? limit : 200);
  if (!query.exec()) {
    std::cerr << "dvagentd: 读取传输记录失败: " << query.lastError().text().toStdString()
              << std::endl;
    return result;
  }
  while (query.next()) {
    TransferRecord record;
    record.id = query.value(0).toLongLong();
    record.user_id = query.value(1).toString();
    record.transfer_id = query.value(2).toString();
    record.direction = query.value(3).toInt();
    record.file_path = query.value(4).toString();
    record.file_name = query.value(5).toString();
    record.size = static_cast<uint64_t>(query.value(6).toLongLong());
    record.bytes = static_cast<uint64_t>(query.value(7).toLongLong());
    record.room_code = query.value(8).toString();
    record.domain_code = query.value(9).toString();
    record.instance_code = query.value(10).toString();
    record.started_at = query.value(11).toLongLong();
    record.finished_at = query.value(12).toLongLong();
    record.status = query.value(13).toInt();
    record.error = query.value(14).toString();
    result.push_back(std::move(record));
  }
  return result;
}

bool RecordStore::DeleteTransferRecord(const QString& user_id, int64_t id) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!opened_) {
    return false;
  }
  QSqlQuery query(ConnectionForCurrentThread(nullptr));
  // user_id 一并进 WHERE：删除只能删自己的记录，不接受靠 id 猜别人的行。
  query.prepare(QStringLiteral("DELETE FROM transfer_record WHERE id = ? AND user_id = ?"));
  query.addBindValue(static_cast<qlonglong>(id));
  query.addBindValue(Text(user_id));
  if (!query.exec()) {
    std::cerr << "dvagentd: 删除传输记录失败: " << query.lastError().text().toStdString()
              << std::endl;
    return false;
  }
  return query.numRowsAffected() > 0;
}

}  // namespace daemon_rt
