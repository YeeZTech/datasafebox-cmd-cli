#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "bridge/app_paths.h"
#include "cli/command_parser.h"
#include "config/cli_config.h"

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
    // resolve 普通路径：未登录也能完成分类（典枢普通下载场景零开销），
    // stdout 末行为 not_instance_path 的单行 JSON，退出码 5。
    ArgvBuilder args({"instance", "resolve", "/nonexistent/plain/dir", "--format=json"});
    CommandParser parser(args.argc(), args.argv());
    std::stringstream captured;
    std::streambuf* old_buf = std::cout.rdbuf(captured.rdbuf());
    const int resolve_rc = parser.Execute();
    std::cout.rdbuf(old_buf);
    CHECK_OR_FAIL(resolve_rc == 5, "instance resolve plain dir should exit 5");
    CHECK_OR_FAIL(captured.str().find("\"reason\":\"not_instance_path\"") != std::string::npos,
                  "resolve json should carry not_instance_path reason");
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

  std::cout << "cli_contract_smoke passed" << std::endl;
  return 0;
}
