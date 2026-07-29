#include "cli/commands/instance/common.h"

#include <QDir>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "cli/sdk_facade.h"
#include "utils/expire_date.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace instance_commands {

using cli_support::ToQ;
using cli_support::ToStd;

namespace {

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

}  // namespace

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

bool IsInstanceMounted(const std::string& instance_code) {
  const std::string mount_point = "/mnt/" + instance_code;
  const std::optional<MountEntry> mount = FindCoveringMount(CanonicalizePath(mount_point));
  return mount.has_value() && mount->mount_point == mount_point &&
         mount->source == "/dev/mapper/dv-" + instance_code;
}

std::string InstanceStatusDisplayText(const dscc::InstanceInfo& info) {
  std::string text = ToStd(bridge::InstanceStatusText(info.instance_status));
  if (info.instance_status == bridge::kInstanceStatusRunning &&
      !IsInstanceMounted(ToStd(info.instance_code))) {
    text += "（未挂载）";
  }
  return text;
}

std::optional<dscc::InstanceInfo> ResolveInstance(const cli_support::CommandRuntime& runtime,
                                                  const std::string& identifier, int& rc) {
  rc = 0;
  const QString id = ToQ(identifier).trimmed();
  if (id.isEmpty()) {
    output::PrintError("请提供实例编号");
    rc = cli_support::kUnknownActionErrorCode;
    return std::nullopt;
  }

  // 直接按实例编号查询本地缓存。
  std::optional<dscc::InstanceInfo> direct = runtime.bridge.DetailInstance(id);
  if (direct.has_value()) {
    return direct;
  }

  // 退化为遍历可见安全域，仅按实例编号匹配（名称可能重复，不再作为查找依据）。
  const QList<dscc::DomainInfo> domains = runtime.bridge.ListDomains();
  for (const dscc::DomainInfo& domain : domains) {
    const QList<dscc::InstanceInfo> instances = runtime.bridge.ListInstances(domain.domain_code);
    for (const dscc::InstanceInfo& instance : instances) {
      if (instance.instance_code == id) {
        std::optional<dscc::InstanceInfo> detail =
            runtime.bridge.DetailInstance(instance.instance_code);
        return detail.has_value() ? detail : std::optional<dscc::InstanceInfo>(instance);
      }
    }
  }

  output::PrintError("未找到安全域实例: " + identifier);
  rc = cli_support::kNotFoundErrorCode;
  return std::nullopt;
}

bool EnsureInstanceCreator(const cli_support::CommandRuntime& runtime,
                           const dscc::InstanceInfo& info, const std::string& action_text) {
  if (info.creator_user_id.trimmed() != runtime.session.user_id.trimmed()) {
    output::PrintError("只有实例创建者才能" + action_text);
    return false;
  }
  return true;
}

bool EnsureInstanceRunning(const dscc::InstanceInfo& info, const std::string& action_text) {
  if (info.instance_status != bridge::kInstanceStatusRunning) {
    output::PrintError("实例 \"" + ToStd(info.instance_name) + "\" 不在运行状态，无法" +
                       action_text);
    return false;
  }
  return true;
}

std::string FormatExpireAt(uint64_t expire_at_ms) {
  // 只展示后端给出的到期时刻本身，不在本地判定"是否已过期"：本机时间可被
  // 管理员任意修改，是否到期一律由内核按单调时钟裁决。
  //
  // 走 utils::FormatExpireDate 而不是 bridge::FormatTimestamp：后者按本机时区渲染，
  // 而授权日期是以 UTC+8 填写并存储的，两边不一致会让用户看到一个与自己填的日期
  // 对不上的截止时刻。createTime 那类时间戳不受影响，仍用 FormatTimestamp。
  return utils::FormatExpireDate(static_cast<int64_t>(expire_at_ms));
}

}  // namespace instance_commands
