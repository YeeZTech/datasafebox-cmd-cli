#include "cli/commands/instance/common.h"

#include <QDir>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "cli/sdk_facade.h"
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

bool ParseTtlOption(const std::string& raw, uint32_t* out, std::string* error) {
  *out = 0;
  const std::string value = utils::Trim(raw);
  if (value.empty()) {
    return true;  // 不填 = 永久
  }

  // 尾部单位后缀；无后缀按秒（与内核 ioctl 的粒度一致）。
  uint64_t multiplier = 1;
  std::string digits = value;
  const char suffix = value.back();
  if (suffix < '0' || suffix > '9') {
    switch (suffix) {
      case 's':
        multiplier = 1;
        break;
      case 'm':
        multiplier = 60;
        break;
      case 'h':
        multiplier = 60 * 60;
        break;
      case 'd':
        multiplier = 24 * 60 * 60;
        break;
      default:
        *error = "有效期单位无法识别: " + value + "（支持 s 秒 / m 分 / h 小时 / d 天）";
        return false;
    }
    digits = value.substr(0, value.size() - 1);
  }

  if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos) {
    *error = "有效期必须是非负整数（可带 s/m/h/d 后缀）: " + value;
    return false;
  }

  // 内核 ioctl 的 ttl 字段是 __u32；再长的"限时"也没有实际意义。
  constexpr uint64_t kMaxTtlSeconds = 3650ULL * 24 * 60 * 60;

  uint64_t amount = 0;
  try {
    amount = std::stoull(digits);
  } catch (const std::exception&) {
    *error = "有效期数值超出范围: " + value;
    return false;
  }
  // 先判上限再相乘：先乘会在 u64 上静默回绕，让 144115188075855873d 这种
  // 荒谬输入正好绕成 86400，被当作合法的 1 天通过。
  if (amount > kMaxTtlSeconds / multiplier) {
    *error = "有效期不能超过 3650d（约 10 年）: " + value;
    return false;
  }

  *out = static_cast<uint32_t>(amount * multiplier);
  return true;
}

std::string FormatTtlSeconds(uint32_t ttl_seconds) {
  if (ttl_seconds == 0) {
    return "永久";
  }
  const uint32_t days = ttl_seconds / (24 * 60 * 60);
  const uint32_t hours = ttl_seconds % (24 * 60 * 60) / (60 * 60);
  const uint32_t minutes = ttl_seconds % (60 * 60) / 60;
  const uint32_t seconds = ttl_seconds % 60;

  std::string text;
  if (days > 0) {
    text += std::to_string(days) + " 天";
  }
  if (hours > 0) {
    text += std::to_string(hours) + " 小时";
  }
  if (minutes > 0) {
    text += std::to_string(minutes) + " 分钟";
  }
  if (seconds > 0 || text.empty()) {
    text += std::to_string(seconds) + " 秒";
  }
  return text;
}

std::string FormatExpireAt(uint64_t expire_at_ms) {
  if (expire_at_ms == 0) {
    return "永久";
  }
  // 只展示后端给出的到期时刻本身，不在本地判定"是否已过期"：本机时间可被
  // 管理员任意修改，是否到期一律由内核按单调时钟裁决。
  return ToStd(bridge::FormatTimestamp(expire_at_ms));
}

}  // namespace instance_commands
