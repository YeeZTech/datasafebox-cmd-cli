#include "app_context.h"

namespace cli_support {

AppContext AppContext::Default() {
  return AppContext{Database::GetInstance(), api_client::Client::Instance(),
                    kernel::GetTrammelClient(), storage::GetDiskProvisioner()};
}

}  // namespace cli_support
