// 细粒度应用白名单的输入契约。
//
// 这一层决定了用户敲的一条命令行会变成什么样的授权，所以它守的是"授权范围"
// 而不是"格式好不好看"：哪个参数会被按内容锁定、相对路径会不会被悄悄放过、
// 渲染给审核人的那一行会不会因为引号丢失而产生歧义。任何一条判错，用户拿到的
// 授权都比他以为的更宽。
//
// 权威规则在 CoreLib 的 dscc::ValidateArgvWhitelistSpec，由 dvagentd 强制执行；
// 这里守的是 dv / dvwebd 共用的前置副本（src/bridge/argv_whitelist_input.cpp）。

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <iostream>
#include <string>
#include <vector>

#include "bridge/argv_whitelist_input.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

std::string S(const QString& value) { return value.toStdString(); }

bool WriteFile(const QString& path, const char* content) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly)) {
    return false;
  }
  file.write(content);
  file.close();
  return true;
}

bool Contains(const QList<int>& list, int value) { return list.contains(value); }

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication app(argc, argv);

  QTemporaryDir temp_dir;
  CHECK_OR_FAIL(temp_dir.isValid(), "failed to create temp dir");
  const QString script = temp_dir.path() + QStringLiteral("/infer.py");
  const QString other = temp_dir.path() + QStringLiteral("/model.bin");
  CHECK_OR_FAIL(WriteFile(script, "print('hi')\n"), "failed to write script");
  CHECK_OR_FAIL(WriteFile(other, "weights"), "failed to write model");

  // 被授权的"解释器"用 /bin/sh：任何 Linux 上都在，且是真实的可执行文件。
  const std::string interpreter = "/bin/sh";

  {
    // 绝对路径且确实存在的参数自动按内容锁定——这正是本功能的要点：授权
    // `sh /tmp/xxx/infer.py` 时，脚本的内容也进入授权，换个脚本就不再命中。
    bridge::ArgvWhitelistInput input;
    input.argv = {interpreter, S(script), "--batch", "8"};
    const bridge::ArgvWhitelistParse parse = bridge::BuildArgvWhitelistSpec(input);
    CHECK_OR_FAIL(parse.ok, "a plain command line should parse: " + parse.error);
    CHECK_OR_FAIL(Contains(parse.spec.arg_file_indexes, 1), "argv[1] is an existing file");
    CHECK_OR_FAIL(Contains(parse.auto_detected_file_indexes, 1), "argv[1] was auto detected");
    CHECK_OR_FAIL(!Contains(parse.spec.arg_file_indexes, 0),
                  "argv[0] is pinned by the exec hash, not as a file argument");
    CHECK_OR_FAIL(!Contains(parse.spec.arg_file_indexes, 2), "--batch is not a file");
    CHECK_OR_FAIL(parse.spec.match_mode == dscc::ArgvWhitelistSpec::kMatchExact,
                  "exact is the default: widening is opt-in");
  }

  {
    // --allow-extra-args 是唯一放宽匹配的入口，且必须是显式的。
    bridge::ArgvWhitelistInput input;
    input.argv = {interpreter, S(script)};
    input.allow_extra_args = true;
    const bridge::ArgvWhitelistParse parse = bridge::BuildArgvWhitelistSpec(input);
    CHECK_OR_FAIL(parse.ok, "prefix mode should parse: " + parse.error);
    CHECK_OR_FAIL(parse.spec.match_mode == dscc::ArgvWhitelistSpec::kMatchPrefix,
                  "--allow-extra-args switches to prefix matching");
  }

  {
    // --no-arg-file 取消自动锁定；反过来 --arg-file 可以点名一个自动识别不到的。
    bridge::ArgvWhitelistInput input;
    input.argv = {interpreter, S(script)};
    input.no_file_indexes = {1};
    const bridge::ArgvWhitelistParse parse = bridge::BuildArgvWhitelistSpec(input);
    CHECK_OR_FAIL(parse.ok, "--no-arg-file should parse: " + parse.error);
    CHECK_OR_FAIL(!Contains(parse.spec.arg_file_indexes, 1), "--no-arg-file drops the pin");
  }

  {
    // 相对路径的文件参数：不能被悄悄锁定（内核解析不了），也不能被悄悄忽略。
    // 必须报告出来，否则用户以为脚本被钉住了，实际上没有。
    const QString previous = QDir::currentPath();
    CHECK_OR_FAIL(QDir::setCurrent(temp_dir.path()), "failed to chdir into temp dir");
    bridge::ArgvWhitelistInput input;
    input.argv = {interpreter, "infer.py"};
    const bridge::ArgvWhitelistParse parse = bridge::BuildArgvWhitelistSpec(input);
    QDir::setCurrent(previous);
    CHECK_OR_FAIL(parse.ok, "a relative file argument still parses: " + parse.error);
    CHECK_OR_FAIL(!Contains(parse.spec.arg_file_indexes, 1),
                  "a relative path cannot be pinned: the kernel has no caller cwd");
    CHECK_OR_FAIL(Contains(parse.relative_path_indexes, 1),
                  "a relative file argument must be reported, not silently skipped");
  }

  {
    // 显式点名一个相对路径是硬错误：用户明确要求锁定，做不到就得说，而不是降级。
    const QString previous = QDir::currentPath();
    CHECK_OR_FAIL(QDir::setCurrent(temp_dir.path()), "failed to chdir into temp dir");
    bridge::ArgvWhitelistInput input;
    input.argv = {interpreter, "infer.py"};
    input.file_indexes = {1};
    const bridge::ArgvWhitelistParse parse = bridge::BuildArgvWhitelistSpec(input);
    QDir::setCurrent(previous);
    CHECK_OR_FAIL(!parse.ok, "--arg-file on a relative path must be refused");
    CHECK_OR_FAIL(!parse.error.empty(), "the refusal must carry a message");
  }

  {
    // 点名一个不存在的下标同样是硬错误，而不是被静默忽略。
    bridge::ArgvWhitelistInput input;
    input.argv = {interpreter, S(script)};
    input.file_indexes = {7};
    const bridge::ArgvWhitelistParse parse = bridge::BuildArgvWhitelistSpec(input);
    CHECK_OR_FAIL(!parse.ok, "--arg-file pointing past the end must be refused");
  }

  {
    // argv[0] 已按主程序哈希锁定，--arg-file 0 / --no-arg-file 0 必须拒绝。
    bridge::ArgvWhitelistInput arg0;
    arg0.argv = {interpreter, S(script)};
    arg0.file_indexes = {0};
    CHECK_OR_FAIL(!bridge::BuildArgvWhitelistSpec(arg0).ok, "--arg-file 0 must be refused");

    bridge::ArgvWhitelistInput no_arg0;
    no_arg0.argv = {interpreter, S(script)};
    no_arg0.no_file_indexes = {0};
    CHECK_OR_FAIL(!bridge::BuildArgvWhitelistSpec(no_arg0).ok, "--no-arg-file 0 must be refused");
  }

  {
    // --no-arg-file 越界下标及负下标不能静默忽略。
    bridge::ArgvWhitelistInput past_end;
    past_end.argv = {interpreter, S(script)};
    past_end.no_file_indexes = {99};
    CHECK_OR_FAIL(!bridge::BuildArgvWhitelistSpec(past_end).ok,
                  "--no-arg-file pointing past the end must be refused");

    bridge::ArgvWhitelistInput negative;
    negative.argv = {interpreter, S(script)};
    negative.no_file_indexes = {-1};
    CHECK_OR_FAIL(!bridge::BuildArgvWhitelistSpec(negative).ok,
                  "--no-arg-file with negative index must be refused");
  }

  {
    // 同一下标同时出现在 --arg-file 和 --no-arg-file 必须报冲突，不能静默吞掉显式锁。
    bridge::ArgvWhitelistInput conflict;
    conflict.argv = {interpreter, S(script)};
    conflict.file_indexes = {1};
    conflict.no_file_indexes = {1};
    CHECK_OR_FAIL(!bridge::BuildArgvWhitelistSpec(conflict).ok,
                  "conflicting --arg-file and --no-arg-file must be refused");
  }

  {
    // 空字符串参数被 --arg-file 点名时应安全拒绝而不是越界崩溃。
    bridge::ArgvWhitelistInput empty_arg;
    empty_arg.argv = {interpreter, ""};
    empty_arg.file_indexes = {1};
    CHECK_OR_FAIL(!bridge::BuildArgvWhitelistSpec(empty_arg).ok,
                  "--arg-file pointing to empty string must be refused");
  }

  {
    // 空命令行、不存在的程序：都要给出可操作的报错。
    bridge::ArgvWhitelistInput empty;
    CHECK_OR_FAIL(!bridge::BuildArgvWhitelistSpec(empty).ok, "an empty command line is refused");

    bridge::ArgvWhitelistInput missing;
    missing.argv = {"/nonexistent/definitely-not-here"};
    CHECK_OR_FAIL(!bridge::BuildArgvWhitelistSpec(missing).ok,
                  "a nonexistent executable is refused");
  }

  {
    // 参数个数上限：内核 TRAMMEL_MAX_ARGV_COUNT。超了要在这里挡住，
    // 而不是等到 ioctl 返回一个 errno。
    bridge::ArgvWhitelistInput input;
    input.argv.push_back(interpreter);
    for (int i = 0; i < bridge::kMaxArgvCount; ++i) {
      input.argv.push_back("x");
    }
    CHECK_OR_FAIL(!bridge::BuildArgvWhitelistSpec(input).ok, "too many arguments is refused");
  }

  {
    // 命令行总字节上限：内核 TRAMMEL_MAX_ARGV_BYTES。
    bridge::ArgvWhitelistInput input;
    input.argv = {interpreter, std::string(bridge::kMaxArgvBytes + 1, 'a')};
    CHECK_OR_FAIL(!bridge::BuildArgvWhitelistSpec(input).ok,
                  "an oversized command line is refused");
  }

  {
    // 渲染给审核人的那一行要能存进后端的 file_name(VARCHAR(255))。超了必须拒绝，
    // 不能截断：审核人看到省略号后面藏着什么都不知道就签字，等于没审。
    bridge::ArgvWhitelistInput input;
    input.argv = {interpreter, std::string(300, 'a')};
    const bridge::ArgvWhitelistParse parse = bridge::BuildArgvWhitelistSpec(input);
    CHECK_OR_FAIL(!parse.ok, "a command line that cannot be shown in full is refused");
  }

  {
    // shell 引用：带空格/引号的参数渲染后必须还能被读成同一个参数，
    // 否则审核人看到的命令行与实际授权的不是一回事。
    CHECK_OR_FAIL(bridge::ShellQuoteArgument(QStringLiteral("plain")) == QStringLiteral("plain"),
                  "a safe argument is not quoted");
    CHECK_OR_FAIL(
        bridge::ShellQuoteArgument(QStringLiteral("two words")) == QStringLiteral("'two words'"),
        "a spaced argument is quoted");
    CHECK_OR_FAIL(bridge::ShellQuoteArgument(QString()) == QStringLiteral("''"),
                  "an empty argument stays visible");
    CHECK_OR_FAIL(
        bridge::ShellQuoteArgument(QStringLiteral("it's")) == QStringLiteral("'it'\\''s'"),
        "a single quote is escaped the POSIX way");

    dscc::ArgvWhitelistSpec spec;
    spec.argv.push_back(QStringLiteral("/bin/sh"));
    spec.argv.push_back(QStringLiteral("two words"));
    CHECK_OR_FAIL(bridge::FormatCommandLine(spec) == QStringLiteral("/bin/sh 'two words'"),
                  "the rendered command line keeps argument boundaries");
  }

  {
    // 命令行那一条申请文件的 file_name 要能被认回来：列表/详情按命令行展示它，
    // 而普通文件名不能被误认成命令行。
    QString cmdline;
    int match_mode = -1;
    CHECK_OR_FAIL(bridge::ParseArgvDisplay(QStringLiteral("argv[exact]: /bin/sh /opt/x.py"),
                                           &cmdline, &match_mode),
                  "an argv row is recognised");
    CHECK_OR_FAIL(cmdline == QStringLiteral("/bin/sh /opt/x.py"), "the command line round-trips");
    CHECK_OR_FAIL(match_mode == dscc::ArgvWhitelistSpec::kMatchExact, "the match mode round-trips");

    CHECK_OR_FAIL(
        bridge::ParseArgvDisplay(QStringLiteral("argv[prefix]: /bin/sh"), &cmdline, &match_mode) &&
            match_mode == dscc::ArgvWhitelistSpec::kMatchPrefix,
        "prefix mode round-trips");
    CHECK_OR_FAIL(!bridge::ParseArgvDisplay(QStringLiteral("libc.so.6"), &cmdline, &match_mode),
                  "an ordinary file name is not an argv row");
    CHECK_OR_FAIL(
        !bridge::ParseArgvDisplay(QStringLiteral("argv[bogus]: x"), &cmdline, &match_mode),
        "an unknown match mode is not accepted");
  }

  {
    // PATH 查找：裸程序名按 shell 的规矩解析，解析不到就报错而不是当成相对路径。
    CHECK_OR_FAIL(bridge::ResolveExecutablePath("sh").rfind("/", 0) == 0,
                  "a bare program name resolves through PATH");
    CHECK_OR_FAIL(bridge::ResolveExecutablePath("definitely-not-a-real-program-xyz").empty(),
                  "an unresolvable program name yields nothing");
  }

  std::cout << "argv_whitelist_contract passed" << std::endl;
  return 0;
}
