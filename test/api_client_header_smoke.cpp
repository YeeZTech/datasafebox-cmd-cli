#include <type_traits>

#include "net/api_client.h"

namespace {

using DomainDetailMethod =
    api_client::Client::DomainDetailResult (api_client::Client::*)(const std::string&,
                                                                   const std::string&);
using InstanceCreateMethod = api_client::Client::InstanceCreateResult (
    api_client::Client::*)(const DomainInstance&, const std::vector<api_client::Client::ApplyFile>&,
                           const std::string&, const std::string&);
using UserInfoMethod =
    api_client::Client::UserInfoResult (api_client::Client::*)(const std::string&);

static_assert(
    std::is_same<api_client::Client::DomainDetailResult,
                 decltype(api_client::Client::DomainDetailResult{})>::value,
    "Domain detail result type should remain available through api_client.h");
static_assert(
    std::is_same<api_client::Client::ApplyFile, decltype(api_client::Client::ApplyFile{})>::value,
    "Instance apply file type should remain available through api_client.h");
static_assert(
    std::is_same<api_client::Client::UserInfoResult,
                 decltype(api_client::Client::UserInfoResult{})>::value,
    "User info result type should remain available through api_client.h");
static_assert(std::is_same<decltype(&api_client::Client::DetailDomainInfo), DomainDetailMethod>::value,
              "Domain method signature changed unexpectedly");
static_assert(
    std::is_same<decltype(&api_client::Client::CreateDomainInstance), InstanceCreateMethod>::value,
    "Instance method signature changed unexpectedly");
static_assert(std::is_same<decltype(&api_client::Client::UserInfo), UserInfoMethod>::value,
              "User method signature changed unexpectedly");

}  // namespace

int main() { return 0; }
