#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace instance_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

// mountinfo 字段的八进制转义还原（\040 空格、\011 制表、\012 换行、\134 反斜杠）。
std::string UnescapeMountField(const std::string& field) {
  std::string result;
  result.reserve(field.size());
  for (size_t i = 0; i < field.size(); ++i) {
    if (field[i] == '\\' && i + 3 < field.size() && field[i + 1] >= '0' && field[i + 1] <= '7' &&
        field[i + 2] >= '0' && field[i + 2] <= '7' && field[i + 3] >= '0' && field[i + 3] <= '7') {
      result += static_cast<char>((field[i + 1] - '0') * 64 + (field[i + 2] - '0') * 8 +
                                  (field[i + 3] - '0'));
      i += 3;
    } else {
      result += field[i];
    }
  }
  return result;
}

// 规范化路径但不要求路径存在：调用方传入的目标目录可能尚未创建，
// 对最深的已存在祖先做 realpath（解符号链接）后再拼回不存在的尾段。
std::string CanonicalizePath(const std::string& raw) {
  const QString absolute = QDir::cleanPath(QDir::current().absoluteFilePath(ToQ(raw)));
  std::string head = ToStd(absolute);
  std::string tail;
  char buf[PATH_MAX];
  while (true) {
    if (::realpath(head.c_str(), buf) != nullptr) {
      std::string canonical(buf);
      if (!tail.empty()) {
        if (canonical == "/") {
          canonical.clear();
        }
        canonical += tail;
      }
      return canonical;
    }
    const size_t slash = head.find_last_of('/');
    if (slash == std::string::npos || head == "/") {
      return ToStd(absolute);
    }
    tail = "/" + head.substr(slash + 1) + tail;
    head = slash == 0 ? "/" : head.substr(0, slash);
  }
}

struct MountEntry {
  std::string mount_point;
  std::string source;
};

// 返回覆盖该路径的最长挂载点（按路径分量前缀匹配）。
std::optional<MountEntry> FindCoveringMount(const std::string& canonical_path) {
  std::ifstream mountinfo("/proc/self/mountinfo");
  if (!mountinfo.is_open()) {
    return std::nullopt;
  }
  std::optional<MountEntry> best;
  std::string line;
  while (std::getline(mountinfo, line)) {
    // 格式: id parent major:minor root mount_point options... - fstype source super_options
    std::istringstream iss(line);
    std::vector<std::string> fields;
    std::string field;
    while (iss >> field) {
      fields.push_back(field);
    }
    if (fields.size() < 5) {
      continue;
    }
    size_t sep = 0;
    for (size_t i = 5; i < fields.size(); ++i) {
      if (fields[i] == "-") {
        sep = i;
        break;
      }
    }
    if (sep == 0 || sep + 2 >= fields.size()) {
      continue;
    }
    const std::string mount_point = UnescapeMountField(fields[4]);
    const std::string source = UnescapeMountField(fields[sep + 2]);
    const bool covers = mount_point == "/" || canonical_path == mount_point ||
                        canonical_path.rfind(mount_point + "/", 0) == 0;
    if (!covers) {
      continue;
    }
    if (!best.has_value() || mount_point.size() > best->mount_point.size()) {
      best = MountEntry{mount_point, source};
    }
  }
  return best;
}

// 从挂载信息/路径模式中提取候选实例编号。运行中实例以 mapper 设备名
// /dev/mapper/dv-<编号> 为准；挂载点 /mnt/<编号> 次之；路径前缀 /mnt/<编号>
// 兜底（实例停止时无挂载，只剩残留目录）。
std::string ExtractCandidateCode(const std::optional<MountEntry>& mount,
                                 const std::string& canonical_path) {
  static const std::string kMapperPrefix = "/dev/mapper/dv-";
  static const std::string kMntPrefix = "/mnt/";
  if (mount.has_value()) {
    if (mount->source.rfind(kMapperPrefix, 0) == 0) {
      return mount->source.substr(kMapperPrefix.size());
    }
    if (mount->mount_point.rfind(kMntPrefix, 0) == 0 &&
        mount->mount_point.find('/', kMntPrefix.size()) == std::string::npos) {
      return mount->mount_point.substr(kMntPrefix.size());
    }
  }
  if (canonical_path.rfind(kMntPrefix, 0) == 0) {
    const size_t end = canonical_path.find('/', kMntPrefix.size());
    return canonical_path.substr(
        kMntPrefix.size(), end == std::string::npos ? std::string::npos : end - kMntPrefix.size());
  }
  return "";
}

struct ResolveOutput {
  bool resolved = false;
  std::string reason;
  std::string requested_path;
  std::string canonical_path;
  std::string candidate_code;
  std::optional<dscc::InstanceInfo> instance;
  std::optional<dscc::DomainInfo> domain;
  std::string mount_point;
  bool path_is_mount_root = false;
};

// JSON 输出面向机器消费（典枢客户端）：单行 compact、stdout 最后一行。
void EmitJson(const ResolveOutput& out) {
  QJsonObject obj;
  obj["resolved"] = out.resolved;
  obj["reason"] = ToQ(out.reason);
  obj["requested_path"] = ToQ(out.requested_path);
  obj["canonical_path"] = ToQ(out.canonical_path);
  if (!out.candidate_code.empty()) {
    obj["candidate_instance_code"] = ToQ(out.candidate_code);
  }
  if (out.instance.has_value()) {
    obj["instance_code"] = out.instance->instance_code;
    obj["instance_name"] = out.instance->instance_name;
    obj["instance_status"] = static_cast<int>(out.instance->instance_status);
    obj["domain_code"] = out.instance->domain_code;
    obj["disk_partition"] = out.instance->disk_partition;
  }
  if (out.domain.has_value()) {
    obj["domain_name"] = out.domain->domain_name;
    obj["domain_type"] = static_cast<int>(out.domain->domain_type);
  }
  if (!out.mount_point.empty()) {
    obj["mount_point"] = ToQ(out.mount_point);
  }
  obj["path_is_mount_root"] = out.path_is_mount_root;
  std::cout << QJsonDocument(obj).toJson(QJsonDocument::Compact).toStdString() << std::endl;
}

void Emit(const ResolveOutput& out, bool json, const std::string& human_message) {
  if (json) {
    EmitJson(out);
    return;
  }
  if (!out.resolved) {
    output::PrintError(human_message);
    return;
  }
  output::PrintDetailBox(
      "路径解析结果",
      {{"路径", out.canonical_path},
       {"安全域实例编号", ToStd(out.instance->instance_code)},
       {"实例名称", ToStd(out.instance->instance_name)},
       {"状态", ToStd(bridge::InstanceStatusText(out.instance->instance_status))},
       {"所属安全域", ToStd(out.domain->domain_name)},
       {"安全域编号", ToStd(out.instance->domain_code)},
       {"安全域类型",
        out.domain->domain_type == bridge::kDomainTypeDianshu ? "典枢安全域" : "用户安全域"},
       {"挂载点", out.mount_point},
       {"磁盘分区", ToStd(out.instance->disk_partition)}});
}

class ResolveCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "resolve"; }
  const char* Summary() const override { return "解析路径所属的安全域实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ResolveCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string path = options.GetPositionalArg(0);
  if (path.empty()) {
    output::PrintError("请提供要解析的路径");
    return cli_support::kUnknownActionErrorCode;
  }
  const bool json = options.format == "json";

  ResolveOutput out;
  out.requested_path = path;
  out.canonical_path = CanonicalizePath(path);

  const std::optional<MountEntry> mount = FindCoveringMount(out.canonical_path);
  out.candidate_code = ExtractCandidateCode(mount, out.canonical_path);
  if (out.candidate_code.empty()) {
    // 普通路径是最常见情形，在此提前返回，不要求登录或守护进程可用。
    out.reason = "not_instance_path";
    Emit(out, json, "路径不是安全域实例挂载路径: " + out.canonical_path);
    return cli_support::kNotFoundErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  const QString candidate = ToQ(out.candidate_code);
  std::optional<dscc::InstanceInfo> instance = runtime.bridge.DetailInstance(candidate);
  if (!instance.has_value()) {
    // 静默遍历可见安全域兜底（不复用 ResolveInstance：它会打印错误干扰输出）。
    for (const dscc::DomainInfo& domain : runtime.bridge.ListDomains()) {
      for (const dscc::InstanceInfo& item : runtime.bridge.ListInstances(domain.domain_code)) {
        if (item.instance_code == candidate) {
          instance = item;
          break;
        }
      }
      if (instance.has_value()) {
        break;
      }
    }
  }
  if (!instance.has_value()) {
    out.reason = "unknown_instance_mount";
    Emit(out, json,
         "路径形似安全域实例挂载点，但本地没有实例 " + out.candidate_code +
             " 的记录（可能未同步或不属于当前账号可见范围）");
    return cli_support::kNotFoundErrorCode;
  }
  out.instance = instance;
  out.mount_point = "/mnt/" + ToStd(instance->instance_code);
  out.path_is_mount_root = out.canonical_path == out.mount_point;
  out.domain = runtime.bridge.DetailDomain(instance->domain_code);

  if (!out.domain.has_value() || out.domain->domain_type != bridge::kDomainTypeDianshu) {
    out.reason = "not_dianshu_domain";
    Emit(out, json,
         "实例 " + ToStd(instance->instance_code) + " 属于用户安全域，不是典枢安全域实例");
    return cli_support::kDomainTypeMismatchErrorCode;
  }
  if (instance->instance_status != bridge::kInstanceStatusRunning) {
    out.reason = "instance_not_running";
    Emit(out, json,
         "实例 " + ToStd(instance->instance_code) + " 未运行，请先执行: dv instance start " +
             ToStd(instance->instance_code));
    return cli_support::kInvalidStateErrorCode;
  }

  out.resolved = true;
  out.reason = "ok";
  Emit(out, json, "");
  return 0;
}

void ResolveCommand::PrintHelp() const {
  std::cout << "解析路径所属的安全域实例 (dv instance resolve)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance resolve <路径> [--format json]" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 判断给定路径是否为安全域实例的分区挂载路径，输出实例与所属" << std::endl;
  std::cout << "安全域信息（含安全域类型），供典枢客户端等外部程序做导入前校验。" << std::endl;
  std::cout << "JSON 输出为 stdout 最后一行的单行 JSON。" << std::endl;
  std::cout << std::endl;
  std::cout << "退出码:" << std::endl;
  std::cout << "  0  运行中的典枢安全域实例挂载路径 (reason=ok)" << std::endl;
  std::cout << "  5  非实例挂载路径 (reason=not_instance_path)，或形似挂载点但本地无记录"
            << std::endl;
  std::cout << "     (reason=unknown_instance_mount)" << std::endl;
  std::cout << "  7  实例存在但未运行 (reason=instance_not_running)" << std::endl;
  std::cout << "  8  实例属于用户安全域而非典枢安全域 (reason=not_dianshu_domain)" << std::endl;
  std::cout << "  3  未登录（仅当路径形似实例挂载点时才需要登录）" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance resolve /mnt/INS_xxx --format json" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeResolveCommand() {
  return std::make_unique<ResolveCommand>();
}

}  // namespace instance_commands
