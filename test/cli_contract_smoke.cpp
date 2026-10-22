#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QTemporaryDir>
#include <QTime>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "bridge/app_paths.h"
#include "cli/command_parser.h"
#include "cli/commands/instance/common.h"
#include "config/cli_config.h"
#include "utils/expire_date.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

// argv 适配：CommandParser 期望 argv[0] 为程序名。
class ArgvBuilder {
 public:
  explicit ArgvBuilder(std::vector<std::string> args) : storage_(std::move(args)) {
    storage_.insert(storage_.begin(), "dv");
    for (std::string& arg : storage_) {
      argv_.push_back(arg.data());
    }
  }

  int argc() const { return static_cast<int>(argv_.size()); }
  char** argv() { return argv_.data(); }

 private:
  std::vector<std::string> storage_;
  std::vector<char*> argv_;
};

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication app(argc, argv);

  // 测试期间使用独立数据目录，确保无登录会话。
  QTemporaryDir temp_dir;
  CHECK_OR_FAIL(temp_dir.isValid(), "failed to create temp data dir");
  qputenv("DV_DATA_DIR", temp_dir.path().toUtf8());
  // 清除可能从外部继承的环境选择，保证默认解析为 prod。
  qunsetenv("DV_ENV");
  cli_config::SetEnvOverride(QString());

  {
    ArgvBuilder args({"domain", "show", "研发数据域", "--section", "users", "--format=json"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.GetCommandGroup() == "domain", "command group parse");
    CHECK_OR_FAIL(parser.GetAction() == "show", "action parse");
    CHECK_OR_FAIL(parser.GetOptions().GetPositionalArg(0) == "研发数据域", "positional parse");
    CHECK_OR_FAIL(parser.GetOptions().GetOption("section") == "users", "long option parse");
    CHECK_OR_FAIL(parser.GetOptions().format == "json", "format option parse");
  }

  {
    ArgvBuilder args({"domain", "create", "-n", "研发数据域", "--payer", "创建者"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.GetOptions().GetOption("n") == "研发数据域", "short option parse");
    CHECK_OR_FAIL(parser.GetOptions().GetOption("payer") == "创建者", "long option with value");
  }

  {
    ArgvBuilder args({"--version"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 0, "--version should exit 0");
  }

  {
    ArgvBuilder args({});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 0, "no args should print help and exit 0");
  }

  {
    ArgvBuilder args({"nosuchgroup", "list"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 1, "unknown group should exit 1");
  }

  {
    // 实例命令组：组帮助可用；未登录时业务操作要求先登录（同 domain）。
    ArgvBuilder args({"instance"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 0, "instance group help should exit 0");
  }
  {
    ArgvBuilder args({"instance", "list"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 3, "instance list without login should exit 3");
  }
  {
    // resolve 不走组级登录门，参数检查先于登录。
    ArgvBuilder args({"instance", "resolve"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 2, "instance resolve without path should exit 2");
  }
  {
    // Ordinary paths can be configured directory roots; no /mnt-only shortcut.
    ArgvBuilder args({"instance", "resolve", "/nonexistent/plain/dir", "--format=json"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 3, "all root-aware resolution requires a session");
  }

  {
    // 挂载根是 CoreLib 约定的镜像（瘦客户端不链接 CoreLib，只能自带一份，见
    // instance/common.h 的 kInstanceMountRoot）。这里钉住它与
    // dscc::storage::MountPointForInstance 一致——改了 CoreLib 却忘了改这边时，
    // 症状是"运行中的实例被判成普通路径"，不报错、很难查。
    // CoreLib 侧对应的用例：test/core/storage/gtest_instance_paths.cpp。
    CHECK_OR_FAIL(std::string(instance_commands::kInstanceMountRoot) == "/mnt/",
                  "instance mount root must mirror dscc::storage::MountPointForInstance");
    CHECK_OR_FAIL(instance_commands::InstanceCodeFromPathShape("/mnt/INS_1") == "INS_1",
                  "shape check should extract instance code");
    CHECK_OR_FAIL(instance_commands::InstanceCodeFromPathShape("/mnt/INS_1/sub/f.txt") == "INS_1",
                  "shape check should cover sub-paths");
    CHECK_OR_FAIL(instance_commands::InstanceCodeFromPathShape("/home/u/f.txt").empty(),
                  "shape check should ignore unrelated paths");
  }

  {
    // 未登录时业务命令组要求先登录（不触发任何网络/SDK 初始化）。
    ArgvBuilder args({"domain", "list"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 3, "domain list without login should exit 3");
  }
  {
    ArgvBuilder args({"audit", "list"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 3, "audit list without login should exit 3");
  }
  {
    ArgvBuilder args({"message", "list"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 3, "message list without login should exit 3");
  }

  {
    ArgvBuilder args({"auth", "whoami"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 0, "auth whoami without login should exit 0");
  }

  {
    // 帮助路径不应要求登录。
    ArgvBuilder args({"domain", "--help"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 0, "domain --help should exit 0");
  }

  // Presence, not nonempty values, chooses the storage source. Parse errors
  // precede login and cannot contact the resident daemon.
  for (const auto& selectors :
       std::vector<std::vector<std::string>>{{},
                                             {"--disk="},
                                             {"--disk"},
                                             {"--path="},
                                             {"--path"},
                                             {"--disk=", "--path=/tmp"},
                                             {"--disk=/dev/mock", "--path="},
                                             {"--disk=/dev/mock", "--path=/tmp"},
                                             {"--path=/"},
                                             {"--path=relative"},
                                             {"--disk=/dev/mock", "--storage-mode=99"}}) {
    std::vector<std::string> command{"instance", "create", "-d", "DOM", "-n", "new", "--force"};
    command.insert(command.end(), selectors.begin(), selectors.end());
    ArgvBuilder args(command);
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 2, "storage source validation must precede login");
  }
  {
    ArgvBuilder args({"instance", "create", "--disk=", "--path=/tmp"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.GetOptions().HasOption("disk") && parser.GetOptions().HasOption("path"),
                  "empty option must retain presence");
  }
  {
    ArgvBuilder args(
        {"instance", "create", "-d", "DOM", "-n", "new", "--disk=/dev/mock", "--force"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 3, "valid legacy disk selection reaches login gate");
  }

  // ---- 环境选择 (test/prod) ----
  {
    // --env 解析为 options.env。
    ArgvBuilder args({"--env", "test", "domain", "list"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.GetOptions().env == "test", "--env value parse");
    CHECK_OR_FAIL(parser.GetCommandGroup() == "domain", "group parse after --env");
  }
  {
    ArgvBuilder args({"domain", "list", "--env=prod"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.GetOptions().env == "prod", "--env= value parse");
  }
  {
    // 默认环境为 prod；config 组无需登录。
    cli_config::SetEnvOverride(QString());
    CHECK_OR_FAIL(cli_config::CurrentEnvId() == QLatin1String("prod"), "default env is prod");
    CHECK_OR_FAIL(app_paths::DataRoot().endsWith(QStringLiteral("/prod")),
                  "data root isolated under prod by default");
  }
  {
    ArgvBuilder args({"config"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 0, "config group help should exit 0");
  }
  {
    ArgvBuilder args({"config", "show"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 0, "config show should exit 0 without login");
  }
  {
    // 非法环境覆盖应返回参数错误码 2。
    ArgvBuilder args({"--env", "staging", "domain", "list"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 2, "invalid --env should exit 2");
  }
  {
    // config use bogus 应返回参数错误码 2。
    ArgvBuilder args({"config", "use", "bogus"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 2, "config use bogus should exit 2");
  }
  {
    // config use test 持久化默认环境，数据目录随之隔离到 test。
    ArgvBuilder args({"config", "use", "test"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(parser.Execute() == 0, "config use test should exit 0");
    cli_config::SetEnvOverride(QString());
    CHECK_OR_FAIL(cli_config::CurrentEnvId() == QLatin1String("test"),
                  "persisted default env should be test");
    CHECK_OR_FAIL(app_paths::DataRoot().endsWith(QStringLiteral("/test")),
                  "data root isolated under test after config use");
  }
  {
    // --env 单次覆盖优先于持久化默认 (当前持久化为 test)。
    cli_config::SetEnvOverride(QStringLiteral("prod"));
    CHECK_OR_FAIL(cli_config::CurrentEnvId() == QLatin1String("prod"),
                  "--env override beats persisted default");
    CHECK_OR_FAIL(app_paths::DataRoot().endsWith(QStringLiteral("/prod")),
                  "override isolates data root to prod");
    cli_config::SetEnvOverride(QString());
  }

  {
    // --expire-date 解析：空 = 永久；两种日期写法等价；落在当日 23:59:59。
    using utils::ParseExpireDateToMs;
    int64_t expire_ms = 12345;
    std::string error;
    CHECK_OR_FAIL(ParseExpireDateToMs("", &expire_ms, &error) && expire_ms == 0,
                  "empty expire date means permanent");
    CHECK_OR_FAIL(ParseExpireDateToMs("  ", &expire_ms, &error) && expire_ms == 0,
                  "blank expire date means permanent");

    const QDate future = QDate::currentDate().addDays(30);
    const std::string dashed = future.toString(QStringLiteral("yyyy-MM-dd")).toStdString();
    const std::string slashed = future.toString(QStringLiteral("yyyy/MM/dd")).toStdString();
    int64_t dashed_ms = 0;
    int64_t slashed_ms = 0;
    CHECK_OR_FAIL(ParseExpireDateToMs(dashed, &dashed_ms, &error), "yyyy-MM-dd accepted");
    CHECK_OR_FAIL(ParseExpireDateToMs(slashed, &slashed_ms, &error), "yyyy/MM/dd accepted");
    CHECK_OR_FAIL(dashed_ms == slashed_ms, "both date formats resolve to the same instant");

    // 边界落在 UTC+8 日末而不是日初：需求是"该日期当天仍然有效"。
    const QDateTime parsed = QDateTime::fromMSecsSinceEpoch(dashed_ms, Qt::OffsetFromUTC,
                                                            utils::kExpireDateUtcOffsetSeconds);
    CHECK_OR_FAIL(parsed.date() == future, "deadline stays on the requested day");
    CHECK_OR_FAIL(parsed.time() == QTime(23, 59, 59), "deadline is the last second of that day");

    // 时区必须钉死在 UTC+8，不能跟随本机 —— 后端 spring.jackson.time-zone=GMT+8，
    // 跟随本机时区会让同一条命令在 UTC 主机上把截止时刻整体推后 8 小时（落到次日早上）。
    // 断言的是外部独立算出的 epoch 常量，不用 QDateTime 反推：反推会跟着实现一起错。
    // 2036-07-30T23:59:59+08:00 == 2101046399000
    int64_t pinned_ms = 0;
    CHECK_OR_FAIL(ParseExpireDateToMs("2036-07-30", &pinned_ms, &error),
                  "a far-future date parses");
    CHECK_OR_FAIL(pinned_ms == 2101046399000LL,
                  "2036-07-30 pins to 23:59:59+08:00 regardless of the machine timezone");
    CHECK_OR_FAIL(ParseExpireDateToMs("2036/01/01", &pinned_ms, &error), "slashed form parses");
    CHECK_OR_FAIL(pinned_ms == 2082815999000LL, "2036-01-01 pins to 23:59:59+08:00 too");

    // 展示侧同样按 UTC+8 渲染并标注时区，否则用户在非 UTC+8 机器上会看到一个
    // 与自己填的日期对不上的时刻。
    CHECK_OR_FAIL(utils::FormatExpireDate(2101046399000LL) == "2036-07-30 23:59:59 (UTC+8)",
                  "a deadline renders back as the date the user typed");

    // 非法输入必须报错而不是静默变成永久 —— 那会把限时授权变成永久授权。
    CHECK_OR_FAIL(!ParseExpireDateToMs("2026-13-45", &expire_ms, &error),
                  "impossible date rejected");
    CHECK_OR_FAIL(!ParseExpireDateToMs("2026-07-30 12:00:00", &expire_ms, &error),
                  "date with a time component rejected");
    CHECK_OR_FAIL(!ParseExpireDateToMs("26-07-30", &expire_ms, &error), "two-digit year rejected");
    CHECK_OR_FAIL(!ParseExpireDateToMs("7d", &expire_ms, &error), "old ttl syntax rejected");
    CHECK_OR_FAIL(!ParseExpireDateToMs("abc", &expire_ms, &error), "non-date rejected");
    CHECK_OR_FAIL(!ParseExpireDateToMs("2020-01-01", &expire_ms, &error), "past date rejected");

    // 闰年：Qt 的日历判定必须一并生效，否则 2027-02-29 会被当成合法日期。
    CHECK_OR_FAIL(ParseExpireDateToMs("2028-02-29", &expire_ms, &error), "leap day accepted");
    CHECK_OR_FAIL(!ParseExpireDateToMs("2027-02-29", &expire_ms, &error),
                  "non-leap Feb 29 rejected");

    // 失败路径必须把出参归零：调用方若忽略返回值，也不该拿到半个解析结果当期限。
    expire_ms = 12345;
    CHECK_OR_FAIL(!ParseExpireDateToMs("bad", &expire_ms, &error) && expire_ms == 0,
                  "a rejected date leaves no stale deadline behind");
  }
  {
    // 到期时刻展示：0 = 永久，其余按本地时间格式化。
    CHECK_OR_FAIL(instance_commands::FormatExpireAt(0) == "永久", "expire 0 shows as permanent");
    CHECK_OR_FAIL(instance_commands::FormatExpireAt(1753369200000ULL) != "永久",
                  "a real deadline shows a timestamp");
    CHECK_OR_FAIL(utils::FormatExpireDate(0) == "永久", "expire date 0 shows as permanent");
    CHECK_OR_FAIL(utils::FormatExpireDate(-1) == "永久", "a negative deadline reads as permanent");

    // 默认期限就是 UTC+8 今天往后 60 天的日末，与 create 未指定 --expire-date 时的取值一致。
    const int64_t default_ms = utils::ExpireDateFromToday(60);
    const QDateTime default_at = QDateTime::fromMSecsSinceEpoch(default_ms, Qt::OffsetFromUTC,
                                                                utils::kExpireDateUtcOffsetSeconds);
    const QDate today_utc8 =
        QDateTime::currentDateTimeUtc().toOffsetFromUtc(utils::kExpireDateUtcOffsetSeconds).date();
    CHECK_OR_FAIL(default_at.date() == today_utc8.addDays(60), "default deadline is 60 days out");
    CHECK_OR_FAIL(default_at.time() == QTime(23, 59, 59), "default deadline is a day end");
  }

  {
    // `--` 终止符：之后的一切都属于被授权程序的命令行，dv 不再解释。没有这一条，
    // `-- python3 infer.py --batch 8` 里的 --batch 会被当成 dv 的选项吃掉，用户
    // 申请到的命令行就少了尾巴——而那正是这次要收紧的东西。
    ArgvBuilder args({"instance", "add-whitelist", "I1", "--expire-date", "2026-07-30", "--",
                      "/usr/bin/python3", "/opt/infer.py", "--batch", "8"});
    CommandParser parser(args.argc(), args.argv());
    const CommandOptions& options = parser.GetOptions();
    CHECK_OR_FAIL(parser.GetCommandGroup() == "instance", "trailing args keep the command group");
    CHECK_OR_FAIL(parser.GetAction() == "add-whitelist", "trailing args keep the action");
    CHECK_OR_FAIL(options.GetPositionalArg(0) == "I1", "trailing args keep positionals");
    CHECK_OR_FAIL(options.GetOption("expire-date") == "2026-07-30",
                  "options before -- still parse");
    CHECK_OR_FAIL(options.HasTrailingArgs(), "-- produces trailing args");
    const std::vector<std::string> expected = {"/usr/bin/python3", "/opt/infer.py", "--batch", "8"};
    CHECK_OR_FAIL(options.trailing_args == expected, "everything after -- is taken verbatim");
    CHECK_OR_FAIL(!options.HasOption("batch"), "--batch after -- is not a dv option");
  }
  {
    // 没有 `--` 时解析必须与改动前逐字节一致：这是全局解析器上唯一的改动点，
    // 任何既有命令的解析结果都不能因此漂移。
    ArgvBuilder args({"instance", "add-whitelist", "I1", "-p", "/usr/bin/ls", "--reason", "测试"});
    CommandParser parser(args.argc(), args.argv());
    const CommandOptions& options = parser.GetOptions();
    CHECK_OR_FAIL(!options.HasTrailingArgs(), "no -- means no trailing args");
    CHECK_OR_FAIL(options.GetOption("p") == "/usr/bin/ls", "short option unaffected");
    CHECK_OR_FAIL(options.GetOption("reason") == "测试", "long option unaffected");
  }
  {
    // 空的 `--`：合法，只是没给命令行。不能把后面的位置参数吞掉，也不能崩。
    ArgvBuilder args({"instance", "show", "I1", "--"});
    CommandParser parser(args.argc(), args.argv());
    CHECK_OR_FAIL(!parser.GetOptions().HasTrailingArgs(), "a bare -- yields no trailing args");
    CHECK_OR_FAIL(parser.GetOptions().GetPositionalArg(0) == "I1",
                  "a bare -- does not disturb positionals");
  }

  std::cout << "cli_contract_smoke passed" << std::endl;
  return 0;
}
