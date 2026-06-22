cmake_minimum_required(VERSION 3.14)
project(dv VERSION 1.0.5 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/lib/)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/bin/)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/lib/)

# Linux-only build
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "This project supports Linux only.")
endif()

# Backend service configuration (compile-time, dual environment).
# 单个 dv 二进制内置 test/prod 两套配置，运行时由 cli_config 选择
# (dv config use / --env / DV_ENV)。每套端点通过 <ENV>_<KEY> 宏注入。
# 兼容旧的单环境变量：若未提供 <ENV>_<KEY>，回退到同名旧变量（两环境取同值）。
set(DOMAIN_MGR_SERVICE_URL "" CACHE STRING "Legacy single-env domain manager base URL (fallback for both envs)")
set(DIANSHU_SSO_SERVICE_URL "" CACHE STRING "Legacy single-env Casdoor SSO base URL (fallback)")
set(CASDOOR_CLIENT_ID "$ENV{CASDOOR_CLIENT_ID}" CACHE STRING "Legacy single-env Casdoor client ID (fallback)" FORCE)
set(CASDOOR_REDIRECT_URI "" CACHE STRING "Legacy single-env Casdoor redirect URI (fallback)")
set(CASDOOR_STATE_URL "" CACHE STRING "Legacy single-env Casdoor state URL (fallback)")
set(OPENBAO_SERVICE_URL "" CACHE STRING "Legacy single-env OpenBao base URL (fallback)")

set(DV_ENV_KEYS
    DOMAIN_MGR_SERVICE_URL
    DIANSHU_SSO_SERVICE_URL
    OPENBAO_SERVICE_URL
    CASDOOR_CLIENT_ID
    CASDOOR_REDIRECT_URI
    CASDOOR_STATE_URL)

foreach(env PROD TEST)
    foreach(key ${DV_ENV_KEYS})
        # Per-env override; falls back to the legacy single-env value when empty.
        set(${env}_${key} "${${key}}" CACHE STRING "${env} ${key}")
    endforeach()
endforeach()

# DSCC-SDK (data-safebox-core). 业务核心逻辑统一由 SDK 提供，本项目仅保留
# UI(TUI) 与 Bridge 层。DSCC_DIR 指向 SDK 检出目录（源码布局）或打包目录
# （include/ + lib/ 布局）。
set(DSCC_DIR "$ENV{DSCC_DIR}" CACHE PATH "Path to DSCC SDK (data-safebox-core checkout or packaged SDK)")
if(NOT DSCC_DIR)
    message(FATAL_ERROR "DSCC_DIR not set. Please provide -DDSCC_DIR=/path/to/data-safebox-core when configuring.")
endif()
get_filename_component(DSCC_DIR "${DSCC_DIR}" ABSOLUTE)

if(EXISTS "${DSCC_DIR}/include/dscc/core/interface/user_assets.h")
    set(DSCC_INCLUDE_DIR "${DSCC_DIR}/include")
elseif(EXISTS "${DSCC_DIR}/dscc/core/interface/user_assets.h")
    set(DSCC_INCLUDE_DIR "${DSCC_DIR}")
else()
    message(FATAL_ERROR "DSCC SDK headers not found under '${DSCC_DIR}'. Expected dscc/core/interface/user_assets.h.")
endif()

find_library(DSCC_CORE_LIBRARY dscc_core
    HINTS "${DSCC_DIR}/build_debug/lib" "${DSCC_DIR}/build/lib" "${DSCC_DIR}/lib"
    NO_DEFAULT_PATH)
find_library(DSCC_COMMON_LIBRARY dscc_common
    HINTS "${DSCC_DIR}/build_debug/lib" "${DSCC_DIR}/build/lib" "${DSCC_DIR}/lib"
    NO_DEFAULT_PATH)
if(NOT DSCC_CORE_LIBRARY OR NOT DSCC_COMMON_LIBRARY)
    message(FATAL_ERROR "DSCC SDK libraries (libdscc_core/libdscc_common) not found under '${DSCC_DIR}'. Build the SDK first.")
endif()
get_filename_component(DSCC_LIBRARY_DIR "${DSCC_CORE_LIBRARY}" DIRECTORY)
message(STATUS "DSCC SDK include: ${DSCC_INCLUDE_DIR}")
message(STATUS "DSCC SDK libraries: ${DSCC_CORE_LIBRARY};${DSCC_COMMON_LIBRARY}")

# 运行期通过 RPATH 找到 SDK 动态库。
set(CMAKE_BUILD_RPATH "${DSCC_LIBRARY_DIR}")
set(CMAKE_INSTALL_RPATH "${DSCC_LIBRARY_DIR}")

find_package(Qt5 5.12 REQUIRED COMPONENTS Core Network)

# Source files
set(CLI_CORE_SOURCES
    src/config/cli_config.cpp
    src/bridge/app_paths.cpp
    src/bridge/session_store.cpp
    src/bridge/backend_client.cpp
    src/bridge/dscc_bridge.cpp
    src/cli/app_context.cpp
    src/cli/command.cpp
    src/cli/command_support.cpp
    src/cli/command_parser.cpp
    src/cli/config_commands.cpp
    src/cli/commands/config/show_command.cpp
    src/cli/commands/config/use_command.cpp
    src/cli/auth_commands.cpp
    src/cli/commands/auth/common.cpp
    src/cli/commands/auth/login_command.cpp
    src/cli/commands/auth/logout_command.cpp
    src/cli/commands/auth/whoami_command.cpp
    src/cli/domain_commands.cpp
    src/cli/commands/domain/common.cpp
    src/cli/commands/domain/create_command.cpp
    src/cli/commands/domain/list_command.cpp
    src/cli/commands/domain/show_command.cpp
    src/cli/commands/domain/update_command.cpp
    src/cli/commands/domain/close_command.cpp
    src/cli/commands/domain/delete_command.cpp
    src/cli/commands/domain/archive_command.cpp
    src/cli/commands/domain/unarchive_command.cpp
    src/cli/commands/domain/add_user_command.cpp
    src/cli/commands/domain/remove_user_command.cpp
    src/cli/commands/domain/encrypt_command.cpp
    src/cli/instance_commands.cpp
    src/cli/commands/instance/common.cpp
    src/cli/commands/instance/create_command.cpp
    src/cli/commands/instance/list_command.cpp
    src/cli/commands/instance/show_command.cpp
    src/cli/commands/instance/start_command.cpp
    src/cli/commands/instance/delete_command.cpp
    src/cli/commands/instance/add_whitelist_command.cpp
    src/cli/commands/instance/remove_whitelist_command.cpp
    src/cli/commands/instance/import_command.cpp
    src/cli/commands/instance/export_command.cpp
    src/cli/audit_commands.cpp
    src/cli/commands/audit/common.cpp
    src/cli/commands/audit/list_command.cpp
    src/cli/commands/audit/instance_command.cpp
    src/cli/commands/audit/instance_detail_command.cpp
    src/cli/commands/audit/whitelist_command.cpp
    src/cli/commands/audit/whitelist_detail_command.cpp
    src/cli/commands/audit/export_command.cpp
    src/cli/commands/audit/export_detail_command.cpp
    src/cli/message_commands.cpp
    src/cli/commands/message/common.cpp
    src/cli/commands/message/list_command.cpp
    src/cli/commands/message/show_command.cpp
    src/cli/commands/message/read_command.cpp
    src/cli/commands/message/read_all_command.cpp
    src/cli/commands/message/delete_command.cpp
    src/utils/table_printer.cpp
    src/utils/utils.cpp
)

set(BACKEND_COMPILE_DEFINITIONS DV_VERSION="${PROJECT_VERSION}")
foreach(env PROD TEST)
    foreach(key ${DV_ENV_KEYS})
        list(APPEND BACKEND_COMPILE_DEFINITIONS ${env}_${key}="${${env}_${key}}")
    endforeach()
endforeach()

function(dv_configure_target target)
    target_compile_definitions(${target} PRIVATE ${BACKEND_COMPILE_DEFINITIONS})
    target_include_directories(${target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${DSCC_INCLUDE_DIR}
    )
    target_link_libraries(${target} PRIVATE
        ${DSCC_CORE_LIBRARY}
        ${DSCC_COMMON_LIBRARY}
        Qt5::Core
        Qt5::Network
        pthread
        dl
    )
endfunction()

# Create executable
add_executable(${PROJECT_NAME} src/main.cpp ${CLI_CORE_SOURCES})
dv_configure_target(${PROJECT_NAME})

enable_testing()

add_executable(utils_contract
    test/utils_contract.cpp
    src/utils/utils.cpp
)
target_include_directories(utils_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
add_test(NAME utils_contract COMMAND utils_contract)

add_executable(cli_contract_smoke
    test/cli_contract_smoke.cpp
    ${CLI_CORE_SOURCES}
)
dv_configure_target(cli_contract_smoke)
add_test(NAME cli_contract_smoke COMMAND cli_contract_smoke)

# Install target
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin
)

# Output build info
message(STATUS "Building dv CLI tool v${PROJECT_VERSION}")
message(STATUS "Platform: ${CMAKE_SYSTEM_NAME}")
message(STATUS "Compiler: ${CMAKE_CXX_COMPILER_ID}")

add_custom_target(
    format_cpp
    COMMAND ${CMAKE_COMMAND} -E env ${CMAKE_SOURCE_DIR}/tools/format_cpp.sh
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    COMMENT "Format C++ source files under src/"
    VERBATIM
)

add_custom_target(
    lint_cpp
    COMMAND ${CMAKE_COMMAND} -E env BUILD_DIR=${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/tools/lint_cpp.sh
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    COMMENT "Run clang-tidy checks for C++ source files under src/"
    VERBATIM
)
