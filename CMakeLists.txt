cmake_minimum_required(VERSION 3.14)
project(dv VERSION 1.0.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/lib/)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/bin/)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/lib/)

# Backend API configuration (compile-time)
set(DOMAIN_MGR_SERVICE_URL "" CACHE STRING "Domain manager service base URL")
set(DIANSHU_SSO_SERVICE_URL "" CACHE STRING "Casdoor SSO service base URL")
set(CASDOOR_CLIENT_ID "$ENV{CASDOOR_CLIENT_ID}" CACHE STRING
    "Casdoor client ID for direct user lookup" FORCE)
set(CASDOOR_CLIENT_SECRET "$ENV{CASDOOR_CLIENT_SECRET}" CACHE STRING
    "Casdoor client secret for direct user lookup" FORCE)
set(CASDOOR_ORGANIZATION_NAME "$ENV{CASDOOR_ORGANIZATION_NAME}" CACHE STRING
    "Casdoor organization name for direct user lookup" FORCE)
set(CASDOOR_REDIRECT_URI "" CACHE STRING "Casdoor OAuth redirect URI for CLI login")
set(CASDOOR_STATE_URL "" CACHE STRING "Casdoor OAuth state URL for CLI login")
set(ENABLE_BACKEND_API "1" CACHE STRING "Enable backend API calls (1/0)")
set(ENABLE_SYNC_API "0" CACHE STRING "Enable sync API calls (1/0)")
set(SENTRY_DSN "" CACHE STRING "Sentry DSN for error reporting")
set(MAINTENANCE_TOKEN_HASH "" CACHE STRING "SHA-256 hex of internal maintenance token")
option(DEBUG_LOG "Enable network debug logging" OFF)

function(validate_binary_flag flag_name)
    if(NOT "${${flag_name}}" MATCHES "^[01]$")
        message(FATAL_ERROR "${flag_name} must be 0 or 1, got '${${flag_name}}'")
    endif()
endfunction()

validate_binary_flag(ENABLE_BACKEND_API)
validate_binary_flag(ENABLE_SYNC_API)

set(DEBUG_LOG_VALUE 0)
if(DEBUG_LOG)
    set(DEBUG_LOG_VALUE 1)
endif()

# OpenBao configuration (compile-time)
# Must be provided explicitly (no default) to avoid accidentally sending plaintext keys.
set(OPENBAO_SERVICE_URL "" CACHE STRING "OpenBao service base URL (e.g. https://bao.example.com or http://127.0.0.1:8200)")
if(NOT OPENBAO_SERVICE_URL)
    message(FATAL_ERROR "OPENBAO_SERVICE_URL not set. Please provide -DOPENBAO_SERVICE_URL=... when configuring.")
endif()

# Linux-only build
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "This project supports Linux only.")
endif()

# Required dependencies
find_package(CURL REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(sentry CONFIG REQUIRED)
find_package(WCDB REQUIRED)
find_package(YCrypto REQUIRED)
find_package(secp256k1 REQUIRED)
find_package(libcryptsetup REQUIRED)

# Source files
set(SOURCES
    src/main.cpp
    src/db/database.cpp
    src/db/database_audit.cpp
    src/db/database_domain.cpp
    src/db/database_instance.cpp
    src/db/database_message.cpp
    src/db/database_user.cpp
    src/db/database_path.cpp
    src/cli/app_context.cpp
    src/cli/command.cpp
    src/cli/command_support.cpp
    src/cli/command_parser.cpp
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
    src/cli/instance_whitelist_utils.cpp
    src/cli/audit_commands.cpp
    src/cli/commands/audit/common.cpp
    src/cli/commands/audit/list_command.cpp
    src/cli/commands/audit/instance_detail_command.cpp
    src/cli/commands/audit/instance_command.cpp
    src/cli/commands/audit/whitelist_detail_command.cpp
    src/cli/commands/audit/whitelist_command.cpp
    src/cli/commands/audit/export_detail_command.cpp
    src/cli/commands/audit/export_command.cpp
    src/cli/message_commands.cpp
    src/cli/commands/message/common.cpp
    src/cli/commands/message/list_command.cpp
    src/cli/commands/message/show_command.cpp
    src/cli/commands/message/read_command.cpp
    src/cli/commands/message/read_all_command.cpp
    src/cli/commands/message/delete_command.cpp
    src/cli/db_commands.cpp
    src/cli/commands/db/common.cpp
    src/cli/commands/db/show_command.cpp
    src/cli/commands/db/list_tables_command.cpp
    src/kernel/trammel_client.cpp
    src/services/audit_file_items.cpp
    src/services/auto_submit_service.cpp
    src/services/backend_labels.cpp
    src/services/domain_key_service.cpp
    src/services/instance_extra.cpp
    src/services/instance_sync.cpp
    src/storage/disk_provisioner.cpp
    src/storage/luks_volume.cpp
    src/net/api_client.cpp
    src/net/api_client_domain.cpp
    src/net/api_client_instance.cpp
    src/net/api_client_user.cpp
    src/net/http_client_internal.cpp
    src/net/sentry_client.cpp
    src/utils/table_printer.cpp
    src/utils/utils.cpp
    src/utils/json_helper.cpp
    src/crypto/encrypt_utils.cpp
)

set(HEADERS
    src/db/database.h
    src/db/database_internal.h
    src/db/database_path.h
    src/cli/command_parser.h
    src/cli/app_context.h
    src/cli/command.h
    src/cli/command_support.h
    src/cli/auth_commands.h
    src/cli/domain_commands.h
    src/cli/instance_commands.h
    src/cli/instance_whitelist_utils.h
    src/cli/audit_commands.h
    src/cli/message_commands.h
    src/cli/db_commands.h
    src/kernel/trammel_client.h
    src/kernel/trammel_dev.h
    src/services/audit_file_items.h
    src/services/auto_submit_service.h
    src/services/backend_labels.h
    src/services/domain_key_service.h
    src/services/instance_extra.h
    src/services/instance_sync.h
    src/storage/disk_provisioner.h
    src/storage/luks_volume.h
    src/net/api_client.h
    src/net/api_client_domain.h
    src/net/api_client_instance.h
    src/net/api_client_user.h
    src/net/api_client_internal.h
    src/net/http_client_internal.h
    src/net/sentry_client.h
    src/utils/table_printer.h
    src/utils/utils.h
    src/utils/json_helper.h
    src/crypto/encrypt_utils.h
)

set(CLI_CORE_SOURCES ${SOURCES})
list(REMOVE_ITEM CLI_CORE_SOURCES src/main.cpp)

set(BACKEND_COMPILE_DEFINITIONS
    DV_VERSION="${PROJECT_VERSION}"
    DOMAIN_MGR_SERVICE_URL="${DOMAIN_MGR_SERVICE_URL}"
    DIANSHU_SSO_SERVICE_URL="${DIANSHU_SSO_SERVICE_URL}"
    CASDOOR_CLIENT_ID="${CASDOOR_CLIENT_ID}"
    CASDOOR_CLIENT_SECRET="${CASDOOR_CLIENT_SECRET}"
    CASDOOR_ORGANIZATION_NAME="${CASDOOR_ORGANIZATION_NAME}"
    CASDOOR_REDIRECT_URI="${CASDOOR_REDIRECT_URI}"
    CASDOOR_STATE_URL="${CASDOOR_STATE_URL}"
    OPENBAO_SERVICE_URL="${OPENBAO_SERVICE_URL}"
    SENTRY_DSN="${SENTRY_DSN}"
    MAINTENANCE_TOKEN_HASH="${MAINTENANCE_TOKEN_HASH}"
    ENABLE_BACKEND_API=${ENABLE_BACKEND_API}
    ENABLE_SYNC_API=${ENABLE_SYNC_API}
    DEBUG_LOG=${DEBUG_LOG_VALUE}
)

# Create executable
add_executable(${PROJECT_NAME} ${SOURCES} ${HEADERS})

# Backend API compile-time definitions
target_compile_definitions(${PROJECT_NAME} PRIVATE ${BACKEND_COMPILE_DEFINITIONS})

# Include directories
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# Link libraries
target_link_libraries(${PROJECT_NAME} PRIVATE
    WCDB::WCDB
    CURL::libcurl
    OpenSSL::Crypto
    OpenSSL::SSL
    sentry::sentry
    YCrypto::toolkit
    YCrypto::core
    YCrypto::stdeth
    secp256k1::secp256k1
    libcryptsetup::libcryptsetup
)

# Linux-specific settings
target_link_libraries(${PROJECT_NAME} PRIVATE pthread dl)

enable_testing()

add_executable(database_smoke
    test/database_smoke.cpp
    src/db/database.cpp
    src/db/database_audit.cpp
    src/db/database_domain.cpp
    src/db/database_instance.cpp
    src/db/database_message.cpp
    src/db/database_user.cpp
    src/db/database_path.cpp
    src/utils/json_helper.cpp
    src/utils/utils.cpp
)
target_include_directories(database_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(database_smoke PRIVATE
    WCDB::WCDB
    OpenSSL::Crypto
    pthread
    dl
)
add_test(NAME database_smoke COMMAND database_smoke)

add_executable(cli_contract_smoke
    test/cli_contract_smoke.cpp
    ${CLI_CORE_SOURCES}
)
target_compile_definitions(cli_contract_smoke PRIVATE ${BACKEND_COMPILE_DEFINITIONS})
target_include_directories(cli_contract_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(cli_contract_smoke PRIVATE
    WCDB::WCDB
    CURL::libcurl
    OpenSSL::Crypto
    OpenSSL::SSL
    sentry::sentry
    YCrypto::toolkit
    YCrypto::core
    YCrypto::stdeth
    secp256k1::secp256k1
    libcryptsetup::libcryptsetup
    pthread
    dl
)
add_test(NAME cli_contract_smoke COMMAND cli_contract_smoke)

add_executable(utils_contract
    test/utils_contract.cpp
    src/utils/json_helper.cpp
    src/utils/utils.cpp
)
target_include_directories(utils_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(utils_contract PRIVATE
    OpenSSL::Crypto
    pthread
    dl
)
add_test(NAME utils_contract COMMAND utils_contract)

add_executable(http_internal_smoke
    test/http_internal_smoke.cpp
    src/net/http_client_internal.cpp
)
target_include_directories(http_internal_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(http_internal_smoke PRIVATE
    CURL::libcurl
    pthread
)
add_test(NAME http_internal_smoke COMMAND http_internal_smoke)

add_executable(api_client_header_smoke
    test/api_client_header_smoke.cpp
)
target_include_directories(api_client_header_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
add_test(NAME api_client_header_smoke COMMAND api_client_header_smoke)

add_executable(instance_whitelist_utils_smoke
    test/instance_whitelist_utils_smoke.cpp
    src/cli/instance_whitelist_utils.cpp
    src/utils/utils.cpp
)
target_include_directories(instance_whitelist_utils_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(instance_whitelist_utils_smoke PRIVATE
    OpenSSL::Crypto
    pthread
    dl
)
add_test(NAME instance_whitelist_utils_smoke COMMAND instance_whitelist_utils_smoke)

add_executable(message_list_smoke
    test/message_list_smoke.cpp
    ${CLI_CORE_SOURCES}
)
target_compile_definitions(message_list_smoke PRIVATE ${BACKEND_COMPILE_DEFINITIONS})
target_include_directories(message_list_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(message_list_smoke PRIVATE
    WCDB::WCDB
    CURL::libcurl
    OpenSSL::Crypto
    OpenSSL::SSL
    sentry::sentry
    YCrypto::toolkit
    YCrypto::core
    YCrypto::stdeth
    secp256k1::secp256k1
    libcryptsetup::libcryptsetup
    pthread
    dl
)
add_test(NAME message_list_smoke COMMAND message_list_smoke)

add_executable(message_auto_submit_smoke
    test/message_auto_submit_smoke.cpp
    ${CLI_CORE_SOURCES}
)
target_compile_definitions(message_auto_submit_smoke PRIVATE ${BACKEND_COMPILE_DEFINITIONS})
target_include_directories(message_auto_submit_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(message_auto_submit_smoke PRIVATE
    WCDB::WCDB
    CURL::libcurl
    OpenSSL::Crypto
    OpenSSL::SSL
    sentry::sentry
    YCrypto::toolkit
    YCrypto::core
    YCrypto::stdeth
    secp256k1::secp256k1
    libcryptsetup::libcryptsetup
    pthread
    dl
)
add_test(NAME message_auto_submit_smoke COMMAND message_auto_submit_smoke)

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
