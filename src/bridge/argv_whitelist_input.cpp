#include "bridge/argv_whitelist_input.h"

#include <QFileInfo>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "utils/utils.h"

namespace bridge {
namespace {

QString ToQ(const std::string& value) { return QString::fromStdString(value); }

enum class FileProbe { kRegularFile, kNotRegularFile, kNotFound, kPermissionDenied };

FileProbe ProbeFile(const std::string& path) {
  if (path.empty()) {
    return FileProbe::kNotFound;
  }
#ifndef _WIN32
  struct stat st {};
  if (::stat(path.c_str(), &st) == 0) {
    return S_ISREG(st.st_mode) ? FileProbe::kRegularFile : FileProbe::kNotRegularFile;
  }
  if (errno == EACCES || errno == EPERM) {
    return FileProbe::kPermissionDenied;
  }
  return FileProbe::kNotFound;
#else
  const QFileInfo info(ToQ(path));
  if (!info.exists()) {
    return FileProbe::kNotFound;
  }
  return info.isFile() ? FileProbe::kRegularFile : FileProbe::kNotRegularFile;
#endif
}

bool IsExistingRegularFile(const std::string& path) {
  return ProbeFile(path) == FileProbe::kRegularFile;
}

// 任何 POSIX shell 下都不需要引号的字符。
bool IsShellSafe(QChar c) {
  const ushort u = c.unicode();
  if (u > 127) {
    return false;
  }
  if ((u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9')) {
    return true;
  }
  switch (u) {
    case '@':
    case '%':
    case '+':
    case '=':
    case ':':
    case ',':
    case '.':
    case '/':
    case '-':
    case '_':
      return true;
    default:
      return false;
  }
}

}  // namespace

QString ShellQuoteArgument(const QString& argument) {
  if (argument.isEmpty()) {
    return QStringLiteral("''");
  }
  bool safe = true;
  for (QChar c : argument) {
    if (!IsShellSafe(c)) {
      safe = false;
      break;
    }
  }
  if (safe) {
    return argument;
  }
  // 单引号能护住除单引号本身以外的一切；单引号靠"收尾-转义-重开"拼。
  QString quoted = QStringLiteral("'");
  for (QChar c : argument) {
    if (c == QLatin1Char('\'')) {
      quoted += QStringLiteral("'\\''");
    } else {
      quoted += c;
    }
  }
  quoted += QLatin1Char('\'');
  return quoted;
}

bool ParseArgvDisplay(const QString& file_name, QString* cmdline, int* match_mode) {
  const QString prefix = QStringLiteral("argv[");
  const QString separator = QStringLiteral("]: ");
  if (!file_name.startsWith(prefix)) {
    return false;
  }
  const int at = file_name.indexOf(separator, prefix.size());
  if (at < 0) {
    return false;
  }
  const QString mode_text = file_name.mid(prefix.size(), at - prefix.size());
  int mode = 0;
  if (mode_text == QStringLiteral("exact")) {
    mode = dscc::ArgvWhitelistSpec::kMatchExact;
  } else if (mode_text == QStringLiteral("prefix")) {
    mode = dscc::ArgvWhitelistSpec::kMatchPrefix;
  } else {
    return false;
  }
  if (match_mode != nullptr) {
    *match_mode = mode;
  }
  if (cmdline != nullptr) {
    *cmdline = file_name.mid(at + separator.size());
  }
  return true;
}

QString MatchModeText(int match_mode) {
  return match_mode == dscc::ArgvWhitelistSpec::kMatchPrefix
             ? QStringLiteral("前缀（允许追加参数）")
             : QStringLiteral("全等");
}

QString FormatCommandLine(const dscc::ArgvWhitelistSpec& spec) {
  QStringList quoted;
  for (const QString& argument : spec.argv) {
    quoted.push_back(ShellQuoteArgument(argument));
  }
  return quoted.join(QLatin1Char(' '));
}

std::string ResolveExecutablePath(const std::string& program) {
  if (program.empty()) {
    return std::string();
  }
  if (program.find('/') != std::string::npos) {
    return utils::CanonicalizePath(program);
  }
  // 裸程序名按 shell 的规矩在 PATH 里找：用户敲的就是这个，解析结果也该是这个。
  // systemd 服务环境可能未设置 PATH，回退到标准系统可执行目录。
  const char* path_env = std::getenv("PATH");
  const std::string paths =
      (path_env != nullptr && *path_env != '\0')
          ? std::string(path_env)
          : std::string("/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin");
  size_t begin = 0;
  while (begin <= paths.size()) {
    const size_t end = paths.find(':', begin);
    const std::string dir =
        paths.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    if (!dir.empty()) {
      const std::string candidate = dir + "/" + program;
      if (IsExistingRegularFile(candidate)) {
        return utils::CanonicalizePath(candidate);
      }
    }
    if (end == std::string::npos) {
      break;
    }
    begin = end + 1;
  }
  return std::string();
}

ArgvWhitelistParse BuildArgvWhitelistSpec(const ArgvWhitelistInput& input) {
  ArgvWhitelistParse parse;

  if (input.argv.empty()) {
    parse.error = "请在 `--` 之后给出要授权的完整命令行，如 -- /usr/bin/python3 /opt/infer.py";
    return parse;
  }
  if (static_cast<int>(input.argv.size()) > kMaxArgvCount) {
    parse.error = "参数个数 " + std::to_string(input.argv.size()) + " 超过内核上限 " +
                  std::to_string(kMaxArgvCount);
    return parse;
  }

  parse.exec_path = input.exec_path_override.empty()
                        ? ResolveExecutablePath(input.argv.front())
                        : utils::CanonicalizePath(input.exec_path_override);
  if (parse.exec_path.empty()) {
    parse.error = "找不到可执行文件: " + input.argv.front() +
                  "（不在 PATH 中，请写成绝对路径，或用 -p 指定）";
    return parse;
  }
  const FileProbe exec_probe = ProbeFile(parse.exec_path);
  if (exec_probe == FileProbe::kPermissionDenied) {
    parse.error = "无法访问可执行文件（权限不足）: " + parse.exec_path;
    return parse;
  }
  if (exec_probe != FileProbe::kRegularFile) {
    parse.error = "应用程序不存在或不是普通文件: " + parse.exec_path;
    return parse;
  }

  // 内核把 argv 存成一串以 NUL 结尾的字符串，每个参数多花一个结束符。
  int argv_bytes = 0;
  for (const std::string& argument : input.argv) {
    parse.spec.argv.push_back(ToQ(argument));
    argv_bytes += static_cast<int>(argument.size()) + 1;
  }
  if (argv_bytes > kMaxArgvBytes) {
    parse.error = "命令行 " + std::to_string(argv_bytes) + " 字节，超过内核上限 " +
                  std::to_string(kMaxArgvBytes) + " 字节";
    return parse;
  }
  parse.spec.match_mode = input.allow_extra_args ? dscc::ArgvWhitelistSpec::kMatchPrefix
                                                 : dscc::ArgvWhitelistSpec::kMatchExact;

  const auto named = [](const std::vector<int>& list, int index) {
    return std::find(list.begin(), list.end(), index) != list.end();
  };
  for (const int index : input.file_indexes) {
    if (index == 0) {
      parse.error = "--arg-file 不能指定下标 0：argv[0] 是程序本身，已按可执行文件哈希锁定";
      return parse;
    }
    if (index < 0 || static_cast<size_t>(index) >= input.argv.size()) {
      parse.error = "--arg-file " + std::to_string(index) + " 指向的参数不存在";
      return parse;
    }
    const std::string& argument = input.argv[static_cast<size_t>(index)];
    if (argument.empty() || argument.front() != '/') {
      // 不替用户改成绝对路径：那样 argv 就和进程实际传的对不上，白名单永远命中
      // 不了。必须让用户自己改写命令行，并以同样的写法启动程序。
      parse.error = "第 " + std::to_string(index) + " 个参数 \"" + argument +
                    "\" 要按内容锁定就必须写成绝对路径："
                    "内核侧没有调用方的工作目录，解析不了相对路径。"
                    "请把命令行改成绝对路径，并以同样的写法启动程序";
      return parse;
    }
    if (ProbeFile(argument) == FileProbe::kPermissionDenied) {
      parse.error = "无法访问第 " + std::to_string(index) + " 个参数路径 \"" + argument +
                    "\"（权限不足），无法按内容锁定";
      return parse;
    }
  }
  for (const int index : input.no_file_indexes) {
    if (index == 0) {
      parse.error = "--no-arg-file 不能指定下标 0：argv[0] 是程序本身，已按可执行文件哈希锁定";
      return parse;
    }
    if (index < 0 || static_cast<size_t>(index) >= input.argv.size()) {
      parse.error = "--no-arg-file " + std::to_string(index) + " 指向的参数不存在";
      return parse;
    }
    if (named(input.file_indexes, index)) {
      parse.error = "第 " + std::to_string(index) +
                    " 个参数同时出现在 --arg-file 与 --no-arg-file 中，二者冲突";
      return parse;
    }
  }

  for (int i = 1; i < static_cast<int>(input.argv.size()); ++i) {
    if (named(input.no_file_indexes, i)) {
      continue;
    }
    if (named(input.file_indexes, i)) {
      parse.spec.arg_file_indexes.push_back(i);
      continue;
    }
    const std::string& argument = input.argv[static_cast<size_t>(i)];
    const FileProbe probe = ProbeFile(argument);
    if (probe == FileProbe::kPermissionDenied) {
      // 权限不足时不能当作"文件不存在"静默放行，否则自动内容锁会被绕过。
      parse.error = "无法访问第 " + std::to_string(i) + " 个参数路径 \"" + argument +
                    "\"（权限不足），无法判断是否需要按内容锁定；"
                    "请调整权限或显式使用 --no-arg-file " +
                    std::to_string(i);
      return parse;
    }
    if (probe != FileProbe::kRegularFile) {
      continue;
    }
    if (argument.front() != '/') {
      parse.relative_path_indexes.push_back(i);
      continue;
    }
    parse.spec.arg_file_indexes.push_back(i);
    parse.auto_detected_file_indexes.push_back(i);
  }

  if (parse.spec.arg_file_indexes.size() > kMaxArgvFileRefs) {
    parse.error = "按内容锁定的参数有 " + std::to_string(parse.spec.arg_file_indexes.size()) +
                  " 个，超过内核上限 " + std::to_string(kMaxArgvFileRefs) +
                  "，可用 --no-arg-file <下标> 排除其中一些";
    return parse;
  }

  // 后端 file_name 列是 VARCHAR(255)，渲染后的命令行就存在那一列里，超了没处放。
  // 选择拒绝而不是截断：审核人必须看到完整命令行，省略号后面藏着什么都不知道地
  // 签字，等于没审。
  const int display_bytes = FormatCommandLine(parse.spec).toUtf8().size() +
                            static_cast<int>(std::string("argv[prefix]: ").size());
  if (display_bytes > kMaxApplyFileNameBytes) {
    parse.error = "命令行渲染给审核人后有 " + std::to_string(display_bytes) +
                  " 字节，超过后端可存储的 " + std::to_string(kMaxApplyFileNameBytes) +
                  " 字节。请缩短参数——审核人必须看到完整命令行，"
                  "截断展示等于让人盲签";
    return parse;
  }

  parse.ok = true;
  return parse;
}

}  // namespace bridge
