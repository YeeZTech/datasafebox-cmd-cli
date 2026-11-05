# This SDK build floor does not require local kernels to implement ABI 8.
function(check_dscc_sdk_abi8)
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_INCLUDES "${DSCC_INCLUDE_DIR}")
    set(CMAKE_REQUIRED_LIBRARIES "${DSCC_CORE_LIBRARY}" Qt5::Core)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
    # SDK contents and paths can change between configure runs.
    unset(DSCC_SDK_HAS_ABI8 CACHE)
    unset(DSCC_SDK_HAS_ABI8)
    check_cxx_source_compiles([=[
#include <dscc/core/kernel/trammel_dev.h>
#include <dscc/core/kernel/trammel_client.h>
static_assert(TRAMMEL_ABI_VERSION >= 8, "SDK ABI 8 required");
static_assert(TRAMMEL_STATUS_NFS_SINGLE_MOUNT == (1u << 7), "NFS enforcement required");
static_assert(TRAMMEL_STATUS_NFS_MOUNT_QUERY == (1u << 8), "NFS mount query required");
static_assert(_IOC_NR(TRAMMEL_IOCTL_CHECK_DIRECTORY_MOUNTS) == 16, "mount query ioctl required");
int main(int argc, char **argv) {
    // Suppress virtual dispatch and force an actual exported symbol reference.
    if (argc == 42) {
        auto *client = reinterpret_cast<dscc::kernel::TrammelClient *>(argv);
        auto *error = reinterpret_cast<dscc::Notification *>(argv);
        return client->dscc::kernel::TrammelClient::CheckDirectoryMounts(-1, *error);
    }
    return 0;
}
]=] DSCC_SDK_HAS_ABI8)
    if(NOT DSCC_SDK_HAS_ABI8)
        message(FATAL_ERROR "DSCC SDK headers and core library must support ABI 8 NFS mount query (CheckDirectoryMounts): ${DSCC_INCLUDE_DIR};${DSCC_CORE_LIBRARY}")
    endif()
endfunction()
