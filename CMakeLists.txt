cmake_minimum_required(VERSION 3.14)
project(dv VERSION 1.1.6 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/lib/)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/bin/)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/lib/)

set(TRAMMEL_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/trammel_lkm" CACHE PATH
    "Path to trammel_lkm checkout or its include/uapi directory containing trammel_genl.h")
if(EXISTS "${TRAMMEL_INCLUDE_DIR}/include/uapi/trammel_genl.h")
    set(TRAMMEL_RESOLVED_INCLUDE_DIR "${TRAMMEL_INCLUDE_DIR}/include/uapi")
elseif(EXISTS "${TRAMMEL_INCLUDE_DIR}/trammel_genl.h")
    set(TRAMMEL_RESOLVED_INCLUDE_DIR "${TRAMMEL_INCLUDE_DIR}")
else()
    message(FATAL_ERROR "TRAMMEL_INCLUDE_DIR must contain include/uapi/trammel_genl.h or trammel_genl.h: ${TRAMMEL_INCLUDE_DIR}")
endif()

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

set(TRANSFER_SIGNAL_URL "" CACHE STRING "Legacy single-env file transfer signaling base URL (fallback)")
set(SOKETI_WS_URL "" CACHE STRING "Legacy single-env Soketi WebSocket base URL (fallback)")
set(SOKETI_APP_KEY "" CACHE STRING "Legacy single-env Soketi app key (fallback)")

# 崩溃/错误上报的 Sentry DSN。留空即完全关闭上报（telemetry::Init 变成 no-op），
# 因此开发构建无需提供。test/prod 通常填同一个 DSN——Sentry 侧是同一个 project，
# 靠 environment 区分（与桌面客户端一致）。
set(SENTRY_DSN "" CACHE STRING "Legacy single-env Sentry DSN (fallback)")

set(DV_ENV_KEYS
    DOMAIN_MGR_SERVICE_URL
    DIANSHU_SSO_SERVICE_URL
    OPENBAO_SERVICE_URL
    CASDOOR_CLIENT_ID
    CASDOOR_REDIRECT_URI
    CASDOOR_STATE_URL
    TRANSFER_SIGNAL_URL
    SOKETI_WS_URL
    SOKETI_APP_KEY
    SENTRY_DSN)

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

# Resolve SDK libraries again when a cached build switches prefixes.
foreach(_dscc_library DSCC_CORE_LIBRARY DSCC_COMMON_LIBRARY DSCC_TRANSFER_LIBRARY)
    unset(${_dscc_library} CACHE)
    unset(${_dscc_library})
endforeach()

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

# libdscc_transfer：加密文件的 WebRTC 点对点传输（`dv transfer recv`）。
# 只有瘦客户端 dv 链接它——取件在 dv 进程内完成，文件因此属于调用用户而不是
# 以 root 运行的 dvagentd。libdatachannel 及其 usrsctp/juice 已静态链进该 .so，
# 这里不需要再找它们。
find_library(DSCC_TRANSFER_LIBRARY dscc_transfer
    HINTS "${DSCC_DIR}/build_debug/lib" "${DSCC_DIR}/build/lib" "${DSCC_DIR}/lib"
    NO_DEFAULT_PATH)
if(NOT DSCC_TRANSFER_LIBRARY)
    message(FATAL_ERROR "DSCC SDK library libdscc_transfer not found under '${DSCC_DIR}'. "
                        "Build the SDK with -DDSCC_ENABLE_TRANSFER=ON first.")
endif()
get_filename_component(DSCC_TRANSFER_LIBRARY_DIR "${DSCC_TRANSFER_LIBRARY}" DIRECTORY)
message(STATUS "DSCC transfer library: ${DSCC_TRANSFER_LIBRARY}")

# 运行期通过 RPATH 找到 SDK 动态库。core 与 transfer 可能分处不同构建目录，
# 两个目录都要进 RPATH，否则 dv 起不来。
set(DSCC_RPATH_DIRS "${DSCC_LIBRARY_DIR}" "${DSCC_TRANSFER_LIBRARY_DIR}")
list(REMOVE_DUPLICATES DSCC_RPATH_DIRS)
set(CMAKE_BUILD_RPATH "${DSCC_RPATH_DIRS}")
set(CMAKE_INSTALL_RPATH "${DSCC_RPATH_DIRS}")

# WCDB：仅 dvagentd 需要。`dv db` 的表 dump 直接复用 CoreLib 已解密的活动域库
# 句柄 (dscc::db::DomainDb::Database() -> WCDB::Database*)，而 libdscc_core 不
# 再导出 WCDB 符号，因此 dvagentd 显式链接 libWCDB 并加入其头文件目录。瘦客户端
# dv 不涉及，照旧不接触 WCDB。
# The SDK headers include WCDB as <WCDBCpp.h> (no WCDB/ prefix), so the directory
# that directly contains WCDBCpp.h must be on the include path. (Do not use
# PATH_SUFFIXES here: find_path strips the suffix from the result.)
find_path(WCDB_INCLUDE_DIR NAMES WCDBCpp.h
    HINTS
        "${DSCC_DIR}/deps/wcdb/include"
        "${DSCC_DIR}/include/WCDB"
        /usr/local/include/WCDB
        /opt/datasafebox-cmd-cli/include/WCDB)
find_library(WCDB_LIBRARY NAMES WCDB
    HINTS
        "${DSCC_DIR}/deps/wcdb/lib"
        "${DSCC_LIBRARY_DIR}"
        /usr/local/lib
        /opt/datasafebox-cmd-cli/lib)
if(NOT WCDB_INCLUDE_DIR OR NOT WCDB_LIBRARY)
    message(FATAL_ERROR "WCDB (WCDBCpp.h / libWCDB) not found; required by dvagentd for the `dv db` dump. Provide -DWCDB_INCLUDE_DIR=/path -DWCDB_LIBRARY=/path/libWCDB.so.")
endif()
message(STATUS "WCDB include: ${WCDB_INCLUDE_DIR}")
message(STATUS "WCDB library: ${WCDB_LIBRARY}")

find_package(Qt5 5.12 REQUIRED COMPONENTS Core Network)
include("${CMAKE_CURRENT_SOURCE_DIR}/tools/check_dscc_sdk.cmake")
check_dscc_sdk_abi8()

# ---- sentry-native (崩溃与错误上报) ----
# 版本对齐桌面客户端（其上报事件里的 SDK 为 sentry.native 0.16.0），保证两端的
# 事件形状、结构化 Logs API 行为一致。
#
# 静态库 + inproc 后端：静态避免了往 /opt/datasafebox-cmd-cli/lib 里再塞一个 .so，
# inproc 则免去投递并定位 crashpad_handler 可执行文件——对三个二进制、两种包格式
# 来说这是明显更省事的组合。代价是崩溃时在崩溃进程内收集栈，极端情况下不如
# crashpad 可靠；本项目没有 GUI 主循环，可接受。
#
# transport 用 curl：Linux 上 sentry-native 的默认选择。它给三个二进制引入
# libcurl 依赖，其闭包会被 pkg_stage.sh 自动打进包内——与接入 Sentry 之前的
# 历史版本行为一致。
include(FetchContent)
set(SENTRY_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(SENTRY_BACKEND "inproc" CACHE STRING "" FORCE)
set(SENTRY_TRANSPORT "curl" CACHE STRING "" FORCE)
set(SENTRY_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SENTRY_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(sentry
    GIT_REPOSITORY https://github.com/getsentry/sentry-native.git
    GIT_TAG        0.16.0
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(sentry)

# ---- gRPC / protobuf (dv <-> dvagentd IPC) ----
# Discovered via pkg-config; the daemon (dvagentd) and the thin client (dv) both
# link the generated stub. protoc + grpc_cpp_plugin generate the C++ sources at
# build time into ${PROTO_GEN_DIR}.
find_package(PkgConfig REQUIRED)
pkg_check_modules(PROTOBUF REQUIRED IMPORTED_TARGET protobuf)
pkg_check_modules(GRPCPP REQUIRED IMPORTED_TARGET grpc++)
# libnl: the daemon's KernelChannel joins the trammel netlink "events" group.
pkg_check_modules(LIBNL_GENL REQUIRED IMPORTED_TARGET libnl-genl-3.0)
find_program(PROTOC_EXECUTABLE protoc REQUIRED)
find_program(GRPC_CPP_PLUGIN_EXECUTABLE grpc_cpp_plugin REQUIRED)

set(PROTO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/proto)
set(PROTO_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/proto_gen)
file(MAKE_DIRECTORY ${PROTO_GEN_DIR})
set(DVAGENT_PROTO ${PROTO_DIR}/dvagent.proto)
set(PROTO_SRCS ${PROTO_GEN_DIR}/dvagent.pb.cc ${PROTO_GEN_DIR}/dvagent.grpc.pb.cc)
set(PROTO_HDRS ${PROTO_GEN_DIR}/dvagent.pb.h ${PROTO_GEN_DIR}/dvagent.grpc.pb.h)
add_custom_command(
    OUTPUT ${PROTO_SRCS} ${PROTO_HDRS}
    COMMAND ${PROTOC_EXECUTABLE}
        -I ${PROTO_DIR}
        --cpp_out=${PROTO_GEN_DIR}
        --grpc_out=${PROTO_GEN_DIR}
        --plugin=protoc-gen-grpc=${GRPC_CPP_PLUGIN_EXECUTABLE}
        ${DVAGENT_PROTO}
    DEPENDS ${DVAGENT_PROTO}
    COMMENT "Generating dvagent gRPC/protobuf C++ sources"
    VERBATIM)
add_custom_target(dvagent_proto DEPENDS ${PROTO_SRCS} ${PROTO_HDRS})

# Source files
# 与终端无关的共享层：gRPC 客户端桩、认证侧 HTTP 客户端、会话/路径/环境配置。
# 瘦客户端 dv 与可视化网关 dvwebd 共用这一层（复用边界见设计文档「可视化命令行
# 客户端」一章）。这些文件不依赖 utils/table_printer 或命令层，可被无终端的进程链接。
set(DV_SHARED_SOURCES
    src/config/cli_config.cpp
    src/bridge/app_paths.cpp
    src/bridge/session_store.cpp
    src/bridge/session_proto.cpp
    src/bridge/jwt_claims.cpp
    src/bridge/backend_client.cpp
    src/bridge/casdoor_client.cpp
    src/cli/sdk_facade.cpp
    src/cli/app_context.cpp
    # Casdoor 授权 URL 的拼接helper。放进共享层是为了让 dv 与 dvwebd 生成
    # 逐字节一致的登录链接——URL 编码规则一旦分叉，Casdoor 会直接拒绝授权。
    src/cli/commands/auth/common.cpp
    # 授权截止日期的解析/展示。共享层而非命令层：dv 与 dvwebd 必须对"2026-07-30
    # 覆盖到当天几点"给出同一个答案，否则两个入口申请出来的期限会不一致。
    src/utils/expire_date.cpp
    # 输入校验（安全域名字符集、描述长度）。同理放进共享层：`dv domain create`
    # 会拒绝的名字，`POST /api/domains` 也必须拒绝。权威规则在 CoreLib 的
    # ops::ValidateDomainName 并由 OpTask 强制执行，这里只是瘦客户端的前置副本。
    src/utils/utils.cpp
    # 细粒度应用白名单的命令行解析与校验。同样放进共享层：`dv instance
    # add-whitelist -- ...` 与 `POST /api/instances/:code/whitelist` 必须对
    # "哪个参数算文件""什么样的命令行算合法"给出同一个答案。权威规则在 CoreLib
    # 的 dscc::ValidateArgvWhitelistSpec 并由 dvagentd 强制执行，这里是前置副本。
    src/bridge/argv_whitelist_input.cpp
    # Sentry 上报门面与启动上下文采集。放进共享层是因为 dv / dvwebd / dvagentd
    # 三个进程都要上报，且必须给出同一套 tag/context 形状——否则同一次故障在
    # Sentry 上会分裂成互相对不上的三种事件。
    src/telemetry/sentry_client.cpp
    src/telemetry/sentry_context.cpp
    ${PROTO_SRCS}
)

# dv 专属的命令解析与终端渲染层（dvwebd 不使用：Web 端直接以 JSON 承载数据）。
set(CLI_CORE_SOURCES
    ${DV_SHARED_SOURCES}
    src/cli/command.cpp
    src/cli/command_support.cpp
    src/cli/command_parser.cpp
    src/cli/config_commands.cpp
    src/cli/commands/config/show_command.cpp
    src/cli/commands/config/use_command.cpp
    src/cli/db_commands.cpp
    src/cli/commands/db/show_command.cpp
    src/cli/commands/db/list_tables_command.cpp
    src/cli/auth_commands.cpp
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
    src/cli/commands/instance/resolve_command.cpp
    src/cli/commands/instance/export_command.cpp
    src/cli/commands/instance/monitor_command.cpp
    src/cli/transfer_commands.cpp
    src/cli/commands/transfer/recv_command.cpp
    src/cli/events_commands.cpp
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
)

set(BACKEND_COMPILE_DEFINITIONS DV_VERSION="${PROJECT_VERSION}")
foreach(env PROD TEST)
    foreach(key ${DV_ENV_KEYS})
        list(APPEND BACKEND_COMPILE_DEFINITIONS ${env}_${key}="${${env}_${key}}")
    endforeach()
endforeach()

# The thin `dv` client links the generated gRPC stub instead of CoreLib; it
# talks to dvagentd over the Unix domain socket.
function(dv_configure_target target)
    add_dependencies(${target} dvagent_proto)
    target_compile_definitions(${target} PRIVATE ${BACKEND_COMPILE_DEFINITIONS})
    target_include_directories(${target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${PROTO_GEN_DIR}
    )
    target_link_libraries(${target} PRIVATE
        Qt5::Core
        Qt5::Network
        PkgConfig::GRPCPP
        PkgConfig::PROTOBUF
        sentry::sentry
        pthread
        dl
    )
endfunction()

# Create executable
add_executable(${PROJECT_NAME} src/main.cpp ${CLI_CORE_SOURCES})
dv_configure_target(${PROJECT_NAME})
# `dv transfer recv` 直接在瘦客户端进程内跑 WebRTC 传输（落盘文件因此属于调用用户
# 而非 root），故 dv 需要 SDK 的 transfer 模块。发送端在 dvagentd（见其 link 行）；
# dvwebd 只做网关，不链接 transfer。
target_include_directories(${PROJECT_NAME} PRIVATE ${DSCC_INCLUDE_DIR})
target_link_libraries(${PROJECT_NAME} PRIVATE ${DSCC_TRANSFER_LIBRARY})

# ---- dvwebd (可视化命令行客户端的本机网关) ----
# 与 dv 同属瘦客户端层：复用 DV_SHARED_SOURCES（gRPC 桩 + 认证侧 HTTP 客户端 +
# 会话/配置），把浏览器的 HTTP/SSE 请求翻译为对 dvagentd 的一次 gRPC 调用。
# 同样不链接 CoreLib/WCDB——业务与内核交互全部由守护进程完成；本进程以非 root 运行。
pkg_check_modules(OPENSSL REQUIRED IMPORTED_TARGET openssl)

set(WEB_SOURCES
    src/web/api_routes.cpp
    src/web/stream_routes.cpp
    src/web/stream_gate.cpp
    src/web/job_registry.cpp
    src/web/auth_routes.cpp
    src/web/web_server.cpp
    src/web/web_session.cpp
    src/web/runtime_guard.cpp
    src/web/json_mapper.cpp
)
add_executable(dvwebd src/web/dvwebd_main.cpp ${WEB_SOURCES} ${DV_SHARED_SOURCES})
dv_configure_target(dvwebd)
# cpp-httplib 为单文件头，vendor 在 third_party/ 以免新增系统包依赖。
target_include_directories(dvwebd PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
# OpenSSL 同时用于 TLS 监听与会话 cookie 的 HMAC 签名。
# CPPHTTPLIB_LISTEN_BACKLOG：默认只有 5，而前端冷加载一次就会并发打出十几个请求，
# 半连接队列一满内核就直接丢 SYN，浏览器侧表现为随机的连接超时。
target_compile_definitions(dvwebd PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT
                                          CPPHTTPLIB_LISTEN_BACKLOG=128)
target_link_libraries(dvwebd PRIVATE PkgConfig::OPENSSL)
install(TARGETS dvwebd RUNTIME DESTINATION bin)

# ---- dvagentd (resident daemon hosting CoreLib) ----
# Reuses the CoreLib-linking Bridge/session/backend/config layer and exposes it
# over gRPC on a Unix domain socket. The thin `dv` client cutover happens in a
# later phase; for now `dv` remains the fat client and builds unchanged.
set(DAEMON_SOURCES
    src/config/cli_config.cpp
    src/utils/utils.cpp
    src/bridge/app_paths.cpp
    src/bridge/argv_whitelist_input.cpp
    src/bridge/session_store.cpp
    src/bridge/session_proto.cpp
    src/bridge/jwt_claims.cpp
    src/bridge/backend_client.cpp
    src/bridge/dscc_bridge.cpp
    src/daemon/dvagent_daemon.cpp
    src/daemon/dvagent_service.cpp
    src/daemon/fs_browser.cpp
    src/daemon/transfer_manager.cpp
    src/daemon/kernel_channel.cpp
    src/daemon/instance_monitor.cpp
    src/daemon/event_dispatcher.cpp
    src/telemetry/sentry_client.cpp
    src/telemetry/sentry_context.cpp
    # CoreLib 日志 -> Sentry 的桥接，以及它用的错误码分级表。只有 dvagentd 链接
    # libdscc_core（logger.cpp 属于该库），所以这两个文件也只在守护进程里编译。
    src/telemetry/dscc_log_sink.cpp
    src/telemetry/dscc_error_policy.cpp
    ${PROTO_SRCS}
)
add_executable(dvagentd src/daemon/dvagentd_main.cpp ${DAEMON_SOURCES})
add_dependencies(dvagentd dvagent_proto)
target_compile_definitions(dvagentd PRIVATE ${BACKEND_COMPILE_DEFINITIONS} DVAGENT_DAEMON_BUILD)
target_include_directories(dvagentd PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${TRAMMEL_RESOLVED_INCLUDE_DIR}    # shared trammel generic-netlink protocol header
    ${DSCC_INCLUDE_DIR}
    ${WCDB_INCLUDE_DIR}               # for the `dv db` dump (DomainDb -> WCDB::Database)
    ${PROTO_GEN_DIR}
)
target_link_libraries(dvagentd PRIVATE
    ${DSCC_CORE_LIBRARY}
    ${DSCC_COMMON_LIBRARY}
    # SendFile（Web 端的"发送到命令行客户端"）在守护进程里跑：待发的 .sealed 常位于
    # /root 或用户家目录，而 dvwebd 以 dvweb 用户 + ProtectSystem=strict 运行读不到。
    ${DSCC_TRANSFER_LIBRARY}
    ${WCDB_LIBRARY}
    Qt5::Core
    Qt5::Network
    PkgConfig::GRPCPP
    PkgConfig::PROTOBUF
    PkgConfig::LIBNL_GENL
    sentry::sentry
    pthread
    dl
)
install(TARGETS dvagentd RUNTIME DESTINATION bin)

enable_testing()

add_executable(utils_contract
    test/utils_contract.cpp
    src/utils/utils.cpp
)
target_include_directories(utils_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
add_test(NAME utils_contract COMMAND utils_contract)

# Sentry 上报分级表。只依赖 DSCC 头文件与 Qt5Core，不链接 libdscc_core，所以
# 可以像其它契约测试一样在无守护进程、无网络的环境下跑。
# 守着两件容易出错的事：哪些通知码算内部故障，以及通知码不能被同名 params 顶掉。
add_executable(telemetry_policy_contract
    test/telemetry_policy_test.cpp
    src/telemetry/dscc_error_policy.cpp
)
target_include_directories(telemetry_policy_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${DSCC_INCLUDE_DIR}
)
target_link_libraries(telemetry_policy_contract PRIVATE Qt5::Core)
add_test(NAME telemetry_policy_contract COMMAND telemetry_policy_contract)

# 细粒度白名单的输入契约。守的是"这条命令行会变成什么样的授权"：哪个参数被按
# 内容锁定、相对路径会不会被悄悄放过、渲染给审核人的那行会不会丢掉引号。
# 只依赖 bridge 层的自由函数与 Qt5Core，不需要守护进程或会话。
add_executable(argv_whitelist_contract
    test/argv_whitelist_contract.cpp
    src/bridge/argv_whitelist_input.cpp
    src/utils/utils.cpp
)
target_include_directories(argv_whitelist_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(argv_whitelist_contract PRIVATE Qt5::Core)
add_test(NAME argv_whitelist_contract COMMAND argv_whitelist_contract)

add_executable(cli_contract_smoke
    test/cli_contract_smoke.cpp
    ${CLI_CORE_SOURCES}
)
dv_configure_target(cli_contract_smoke)
target_include_directories(cli_contract_smoke PRIVATE ${DSCC_INCLUDE_DIR})
target_link_libraries(cli_contract_smoke PRIVATE ${DSCC_TRANSFER_LIBRARY})
add_test(NAME cli_contract_smoke COMMAND cli_contract_smoke)

add_executable(message_command_contract
    test/message_command_contract.cpp
    ${DV_SHARED_SOURCES}
    src/cli/command_support.cpp
    src/cli/commands/message/common.cpp
    src/cli/commands/message/show_command.cpp
    src/utils/table_printer.cpp
)
dv_configure_target(message_command_contract)
add_test(NAME message_command_contract COMMAND message_command_contract)

# Directory-mode thin-client/HTTP contract. No DSCC libraries or real daemon.
add_executable(directory_mode_client_contract
    test/directory_mode_client_contract.cpp
    ${DV_SHARED_SOURCES}
    src/cli/command_support.cpp
    src/cli/commands/instance/common.cpp
    src/cli/commands/instance/create_command.cpp
    src/cli/commands/instance/start_command.cpp
    src/cli/commands/instance/resolve_command.cpp
    src/cli/commands/instance/show_command.cpp
    src/cli/commands/instance/list_command.cpp
    src/cli/commands/instance/delete_command.cpp
    src/utils/table_printer.cpp
    src/web/api_routes.cpp
    src/web/json_mapper.cpp
    src/web/job_registry.cpp
    src/web/runtime_guard.cpp
    src/web/web_session.cpp
)
dv_configure_target(directory_mode_client_contract)
target_include_directories(directory_mode_client_contract PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(directory_mode_client_contract PRIVATE PkgConfig::OPENSSL)
add_test(NAME directory_mode_client_contract COMMAND directory_mode_client_contract)

add_executable(whitelist_regression_contract
    test/whitelist_regression_contract.cpp
    ${DV_SHARED_SOURCES}
    src/cli/command_support.cpp
    src/cli/commands/instance/common.cpp
    src/cli/commands/instance/remove_whitelist_command.cpp
    src/utils/table_printer.cpp
    src/web/api_routes.cpp
    src/web/json_mapper.cpp
    src/web/job_registry.cpp
    src/web/runtime_guard.cpp
    src/web/web_session.cpp
)
dv_configure_target(whitelist_regression_contract)
target_include_directories(whitelist_regression_contract PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(whitelist_regression_contract PRIVATE PkgConfig::OPENSSL)
add_test(NAME whitelist_regression_contract COMMAND whitelist_regression_contract)

add_executable(audit_detail_regression_contract
    test/audit_detail_regression_contract.cpp
    ${DV_SHARED_SOURCES}
    src/cli/command_support.cpp
    src/cli/commands/audit/common.cpp
    src/cli/commands/audit/export_detail_command.cpp
    src/cli/commands/audit/whitelist_detail_command.cpp
    src/cli/commands/domain/common.cpp
    src/cli/commands/domain/create_command.cpp
    src/cli/commands/instance/common.cpp
    src/cli/commands/instance/export_command.cpp
    src/utils/table_printer.cpp
    src/web/api_routes.cpp
    src/web/json_mapper.cpp
    src/web/job_registry.cpp
    src/web/runtime_guard.cpp
    src/web/web_session.cpp
)
dv_configure_target(audit_detail_regression_contract)
target_include_directories(audit_detail_regression_contract PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(audit_detail_regression_contract PRIVATE PkgConfig::OPENSSL)
add_test(NAME audit_detail_regression_contract COMMAND audit_detail_regression_contract)

# Core-model/DTO namespaces deliberately live in separate test translation units.
add_executable(directory_mode_daemon_contract
    test/directory_mode_daemon_contract.cpp
    ${PROTO_GEN_DIR}/dvagent.pb.cc
)
add_dependencies(directory_mode_daemon_contract dvagent_proto)
target_include_directories(directory_mode_daemon_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${DSCC_INCLUDE_DIR} ${PROTO_GEN_DIR})
target_link_libraries(directory_mode_daemon_contract PRIVATE
    ${DSCC_CORE_LIBRARY} ${DSCC_COMMON_LIBRARY} Qt5::Core PkgConfig::PROTOBUF)
add_test(NAME directory_mode_daemon_contract COMMAND directory_mode_daemon_contract)

# 传输发送端。--selftest 常驻 ctest（校验与 file-transfer-go 前端互通的协议
# 常量与 CRC-32）；不带参数时作为发送端，用于 CLI <-> CLI 的端到端联调。
# 刻意不 install：生产环境的发送端是数据安全柜。
add_executable(transfer_e2e test/transfer_e2e.cpp)
target_include_directories(transfer_e2e PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${DSCC_INCLUDE_DIR}
)
target_link_libraries(transfer_e2e PRIVATE
    ${DSCC_TRANSFER_LIBRARY}
    Qt5::Core
    Qt5::Network
    pthread
)
add_test(NAME transfer_contract COMMAND transfer_e2e --selftest)

# 网关会话 cookie 的签名/校验契约（认证边界，需覆盖伪造与篡改路径）。
add_executable(web_session_contract
    test/web_session_contract.cpp
    src/web/web_session.cpp
    src/bridge/app_paths.cpp
    src/config/cli_config.cpp
)
add_dependencies(web_session_contract dvagent_proto)
target_compile_definitions(web_session_contract PRIVATE ${BACKEND_COMPILE_DEFINITIONS})
target_include_directories(web_session_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
    ${PROTO_GEN_DIR}
)
target_link_libraries(web_session_contract PRIVATE
    Qt5::Core
    Qt5::Network
    PkgConfig::OPENSSL
    pthread
)
add_test(NAME web_session_contract COMMAND web_session_contract)

# 登录态判定与会话字段往返的契约（whoami/业务命令必须对"已登录"给出同一个答案；
# Session 的字段必须能完整穿过 CLI -> 守护进程的 gRPC 边界）。
# 只用消息类型(dvagent.pb.cc)，不需要 gRPC 桩：这条测试不起服务、不发 RPC。
add_executable(session_contract
    test/session_contract.cpp
    src/bridge/jwt_claims.cpp
    src/bridge/session_store.cpp
    src/bridge/session_proto.cpp
    src/bridge/app_paths.cpp
    src/config/cli_config.cpp
    ${PROTO_GEN_DIR}/dvagent.pb.cc
)
add_dependencies(session_contract dvagent_proto)
target_compile_definitions(session_contract PRIVATE ${BACKEND_COMPILE_DEFINITIONS})
target_include_directories(session_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${PROTO_GEN_DIR}
)
target_link_libraries(session_contract PRIVATE
    Qt5::Core
    Qt5::Network
    PkgConfig::PROTOBUF
    pthread
)
add_test(NAME session_contract COMMAND session_contract)

# 服务端文件浏览的安全契约（拒绝清单是一道真实边界：能列出 session.json 就能把
# 守护进程自己的 token 加密导出）。只依赖自由函数，不需要守护进程或会话。
add_executable(fs_browser_contract
    test/fs_browser_contract.cpp
    src/daemon/fs_browser.cpp
    src/bridge/app_paths.cpp
    src/config/cli_config.cpp
)
target_compile_definitions(fs_browser_contract PRIVATE ${BACKEND_COMPILE_DEFINITIONS})
target_include_directories(fs_browser_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(fs_browser_contract PRIVATE
    Qt5::Core
    Qt5::Network
    pthread
)
add_test(NAME fs_browser_contract COMMAND fs_browser_contract)

# 守护进程启动期契约：过期会话跳过自动恢复、非 root 误启与重复实例锁冲突分级。
add_executable(daemon_startup_contract
    test/daemon_startup_contract.cpp
    ${DAEMON_SOURCES}
)
add_dependencies(daemon_startup_contract dvagent_proto)
target_compile_definitions(daemon_startup_contract PRIVATE ${BACKEND_COMPILE_DEFINITIONS} DVAGENT_DAEMON_BUILD)
target_include_directories(daemon_startup_contract PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${TRAMMEL_RESOLVED_INCLUDE_DIR}
    ${DSCC_INCLUDE_DIR}
    ${WCDB_INCLUDE_DIR}
    ${PROTO_GEN_DIR}
)
target_link_libraries(daemon_startup_contract PRIVATE
    ${DSCC_CORE_LIBRARY}
    ${DSCC_COMMON_LIBRARY}
    ${DSCC_TRANSFER_LIBRARY}
    ${WCDB_LIBRARY}
    Qt5::Core
    Qt5::Network
    PkgConfig::GRPCPP
    PkgConfig::PROTOBUF
    PkgConfig::LIBNL_GENL
    sentry::sentry
    pthread
    dl
)
add_test(NAME daemon_startup_contract COMMAND daemon_startup_contract)

# 本地操作流水的契约测试已随 record_store 一并迁入 CoreLib
# （data-safebox-core/test/core/db/gtest_record_ops.cpp）：流水现在是 domain.db
# 的两张表，读写语义归 CoreLib，客户端这侧只剩转调。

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
