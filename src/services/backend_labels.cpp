#include "services/backend_labels.h"

namespace services {
namespace {

std::string ChooseMeaningfulText(const std::string& value, const std::string& fallback) {
  return HasMeaningfulText(value) ? value : fallback;
}

}  // namespace

bool IsNullLiteral(const std::string& value) { return value == "null"; }

bool HasMeaningfulText(const std::string& value) { return !value.empty() && !IsNullLiteral(value); }

std::string DisplayNullableText(const std::string& value) {
  return HasMeaningfulText(value) ? value : "-";
}

std::string ChooseCreator(const std::string& auth_user_id, const std::string& fallback) {
  return ChooseMeaningfulText(auth_user_id, fallback);
}

std::string ChooseApplicant(const std::string& auth_user_id, const std::string& fallback) {
  return ChooseMeaningfulText(auth_user_id, fallback);
}

std::string InstanceStatusFromBackend(int status) {
  switch (status) {
    case 0:
      return "待审核";
    case 1:
      return "已授权";
    case 2:
      return "已拒绝";
    case 3:
      return "运行中";
    case 4:
      return "已结束";
    case 5:
      return "已关闭";
    default:
      return "未知";
  }
}

std::string DomainStatusFromBackend(int status) {
  if (status == 1) {
    return "运行中";
  }
  if (status == 0) {
    return "已关闭";
  }
  return "未知";
}

std::string PayerFromPayType(int pay_type, const std::string& fallback) {
  if (pay_type == 1) {
    return "创建者";
  }
  if (pay_type == 2) {
    return "使用者";
  }
  return fallback;
}

std::string AggregateWhitelistApplyStatus(int aggregated_status) {
  switch (aggregated_status) {
    case 0:
      return "待审核";
    case 1:
      return "已授权";
    case 2:
      return "已拒绝";
    default:
      return "待审核";
  }
}

}  // namespace services
