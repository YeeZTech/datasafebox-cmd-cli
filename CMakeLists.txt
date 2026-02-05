cmake_minimum_required(VERSION 3.14)
project(dv VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Backend API configuration (compile-time)
set(DOMAIN_MGR_SERVICE_URL "http://localhost:8080" CACHE STRING "Domain manager service base URL")
set(ENABLE_BACKEND_API "1" CACHE STRING "Enable backend API calls (1/0)")
set(ENABLE_SYNC_API "0" CACHE STRING "Enable sync API calls (1/0)")

# OpenBao configuration (compile-time)
# Must be provided explicitly (no default) to avoid accidentally sending plaintext keys.
set(OPENBAO_SERVICE_URL "" CACHE STRING "OpenBao service base URL (e.g. https://bao.example.com or http://127.0.0.1:8200)")
if(NOT OPENBAO_SERVICE_URL)
    message(FATAL_ERROR "OPENBAO_SERVICE_URL not set. Please provide -DOPENBAO_SERVICE_URL=... when configuring.")
endif()

# Platform detection
if(WIN32)
    add_definitions(-DPLATFORM_WINDOWS)
elseif(UNIX AND NOT APPLE)
    add_definitions(-DPLATFORM_LINUX)
elseif(APPLE)
    add_definitions(-DPLATFORM_MACOS)
endif()

# Find SQLite3
find_package(SQLite3 QUIET)
if(NOT SQLite3_FOUND)
    # Try pkg-config as fallback
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SQLITE3 sqlite3)
    endif()
endif()

# Require SQLite3
if(NOT SQLite3_FOUND AND NOT SQLITE3_FOUND)
    message(FATAL_ERROR "SQLite3 not found. Please install it and set SQLite3_DIR (or use the vcpkg toolchain).")
endif()

# ycrypto library configuration
# Must be set via environment variable YCRYPTO_ROOT_DIR or CMake variable
if(NOT DEFINED YCRYPTO_ROOT_DIR)
    set(YCRYPTO_ROOT_DIR $ENV{YCRYPTO_ROOT_DIR})
endif()

if(YCRYPTO_ROOT_DIR)
    message(STATUS "YCrypto root dir: ${YCRYPTO_ROOT_DIR}")
    set(YCRYPTO_INCLUDE_DIRS ${YCRYPTO_ROOT_DIR}/include)
    set(YCRYPTO_LIBRARY_DIRS ${YCRYPTO_ROOT_DIR}/lib)
    set(YCRYPTO_FOUND TRUE)
else()
    message(FATAL_ERROR "YCRYPTO_ROOT_DIR not set. Please provide -DYCRYPTO_ROOT_DIR=... when configuring.")
endif()

# OpenSSL configuration
if(NOT DEFINED OPENSSL_ROOT_DIR)
    set(OPENSSL_ROOT_DIR $ENV{OPENSSL_ROOT_DIR})
endif()

if(OPENSSL_ROOT_DIR)
    message(STATUS "OpenSSL root dir: ${OPENSSL_ROOT_DIR}")
    set(OPENSSL_INCLUDE_DIRS ${OPENSSL_ROOT_DIR}/include)
    set(OPENSSL_LIBRARY_DIRS ${OPENSSL_ROOT_DIR}/lib)
else()
    message(FATAL_ERROR "OPENSSL_ROOT_DIR not set. Please provide -DOPENSSL_ROOT_DIR=... when configuring.")
endif()

# secp256k1 configuration
if(NOT DEFINED SECP256K1_ROOT_DIR)
    set(SECP256K1_ROOT_DIR $ENV{SECP256K1_ROOT_DIR})
endif()

if(SECP256K1_ROOT_DIR)
    message(STATUS "Secp256k1 root dir: ${SECP256K1_ROOT_DIR}")
    set(SECP256K1_INCLUDE_DIRS ${SECP256K1_ROOT_DIR}/include)
    set(SECP256K1_LIBRARY_DIRS ${SECP256K1_ROOT_DIR}/lib)
else()
    message(FATAL_ERROR "SECP256K1_ROOT_DIR not set. Please provide -DSECP256K1_ROOT_DIR=... when configuring.")
endif()

# Source files
set(SOURCES
    src/main.cpp
    src/db/Database.cpp
    src/db/DatabasePath.cpp
    src/cli/CommandParser.cpp
    src/cli/AuthCommands.cpp
    src/cli/DomainCommands.cpp
    src/cli/InstanceCommands.cpp
    src/cli/AuditCommands.cpp
    src/cli/MessageCommands.cpp
    src/cli/DbCommands.cpp
    src/net/ApiClient.cpp
    src/net/SyncManager.cpp
    src/utils/TablePrinter.cpp
    src/utils/Utils.cpp
    src/utils/JsonHelper.cpp
    src/crypto/EncryptUtils.cpp
)

set(HEADERS
    src/db/Database.h
    src/db/DatabasePath.h
    src/cli/CommandParser.h
    src/cli/AuthCommands.h
    src/cli/DomainCommands.h
    src/cli/InstanceCommands.h
    src/cli/AuditCommands.h
    src/cli/MessageCommands.h
    src/cli/DbCommands.h
    src/net/ApiClient.h
    src/net/SyncManager.h
    src/utils/TablePrinter.h
    src/utils/Utils.h
    src/utils/JsonHelper.h
    src/crypto/EncryptUtils.h
)

# Create executable
add_executable(${PROJECT_NAME} ${SOURCES} ${HEADERS})

# Backend API compile-time definitions
target_compile_definitions(${PROJECT_NAME} PRIVATE
    DOMAIN_MGR_SERVICE_URL="${DOMAIN_MGR_SERVICE_URL}"
    OPENBAO_SERVICE_URL="${OPENBAO_SERVICE_URL}"
    ENABLE_BACKEND_API=${ENABLE_BACKEND_API}
    ENABLE_SYNC_API=${ENABLE_SYNC_API}
)

# Include directories
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${SQLite3_INCLUDE_DIRS}
    ${SQLITE3_INCLUDE_DIRS}
)

# Add ycrypto include directories and libraries if available
if(YCRYPTO_FOUND)
    target_include_directories(${PROJECT_NAME} PRIVATE ${YCRYPTO_INCLUDE_DIRS})
    target_link_directories(${PROJECT_NAME} PRIVATE ${YCRYPTO_LIBRARY_DIRS})
    target_link_libraries(${PROJECT_NAME} PRIVATE ycrypto_toolkit ycrypto_core ycrypto_stdeth)
    
    if(OPENSSL_ROOT_DIR)
        target_include_directories(${PROJECT_NAME} PRIVATE ${OPENSSL_INCLUDE_DIRS})
        target_link_directories(${PROJECT_NAME} PRIVATE ${OPENSSL_LIBRARY_DIRS})
        target_link_libraries(${PROJECT_NAME} PRIVATE libcrypto libssl)
    endif()
    
    if(SECP256K1_ROOT_DIR)
        target_include_directories(${PROJECT_NAME} PRIVATE ${SECP256K1_INCLUDE_DIRS})
        target_link_directories(${PROJECT_NAME} PRIVATE ${SECP256K1_LIBRARY_DIRS})
        target_link_libraries(${PROJECT_NAME} PRIVATE libsecp256k1)
    endif()
endif()

# Link libraries
if(SQLite3_FOUND)
    target_link_libraries(${PROJECT_NAME} PRIVATE SQLite::SQLite3)
else()
    target_link_libraries(${PROJECT_NAME} PRIVATE ${SQLITE3_LIBRARIES})
endif()

# libcurl for backend API calls
find_package(CURL REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE CURL::libcurl)

# Platform-specific settings
if(WIN32)
    # Windows-specific settings
    target_compile_options(${PROJECT_NAME} PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
    )
    # Link Windows shell API for SHGetFolderPath
    target_link_libraries(${PROJECT_NAME} PRIVATE shell32 shlwapi)
elseif(UNIX)
    # Linux/macOS specific settings
    target_link_libraries(${PROJECT_NAME} PRIVATE pthread)
    if(NOT APPLE)
        target_link_libraries(${PROJECT_NAME} PRIVATE dl)
    endif()
endif()

# Install target
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin
)

# Output build info
message(STATUS "Building dv CLI tool v${PROJECT_VERSION}")
message(STATUS "Platform: ${CMAKE_SYSTEM_NAME}")
message(STATUS "Compiler: ${CMAKE_CXX_COMPILER_ID}")
