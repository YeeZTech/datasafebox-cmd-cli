#ifndef DATASAFEBOX_CMD_CLI_SRC_SERVICES_BACKEND_LABELS_H_
#define DATASAFEBOX_CMD_CLI_SRC_SERVICES_BACKEND_LABELS_H_

#include <string>
#include <vector>

// Mappings between backend wire values (status enums, "null" literals, pay types) and the
// labels/semantics used across the CLI. Shared by command code and services so each mapping has
// exactly one definition.
namespace services {

bool IsNullLiteral(const std::string& value);
bool HasMeaningfulText(const std::string& value);
std::string DisplayNullableText(const std::string& value);
std::string ChooseCreator(const std::string& auth_user_id, const std::string& fallback);
std::string ChooseApplicant(const std::string& auth_user_id, const std::string& fallback);

std::string InstanceStatusFromBackend(int status);
std::string DomainStatusFromBackend(int status);
// pay_type 1 = creator, 2 = consumer; anything else maps to `fallback`.
std::string PayerFromPayType(int pay_type, const std::string& fallback = "");

std::string AggregateWhitelistApplyStatus(int aggregated_status);

template <typename BackendItem>
int AggregateWhitelistApplyState(const std::vector<BackendItem>& items) {
  int aggregated_status = -1;
  for (const auto& item : items) {
    if (aggregated_status < 0) {
      aggregated_status = item.is_approved;
    } else if (aggregated_status == 0 || item.is_approved == 0) {
      aggregated_status = 0;
    } else if (aggregated_status == 2 || item.is_approved == 2) {
      aggregated_status = 2;
    } else {
      aggregated_status = 1;
    }
  }
  return aggregated_status;
}

}  // namespace services

#endif  // DATASAFEBOX_CMD_CLI_SRC_SERVICES_BACKEND_LABELS_H_
