cmake_minimum_required(VERSION 3.14)
project(dv VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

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

# If still not found, use bundled or system sqlite
if(NOT SQLite3_FOUND AND NOT SQLITE3_FOUND)
    message(STATUS "SQLite3 not found via find_package or pkg-config, trying direct linking")
    set(SQLITE3_LIBRARIES sqlite3)
    set(SQLITE3_INCLUDE_DIRS "")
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
    src/utils/TablePrinter.cpp
    src/utils/Utils.cpp
    src/utils/JsonHelper.cpp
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
    src/utils/TablePrinter.h
    src/utils/Utils.h
    src/utils/JsonHelper.h
)

# Create executable
add_executable(${PROJECT_NAME} ${SOURCES} ${HEADERS})

# Include directories
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${SQLite3_INCLUDE_DIRS}
    ${SQLITE3_INCLUDE_DIRS}
)

# Link libraries
if(SQLite3_FOUND)
    target_link_libraries(${PROJECT_NAME} PRIVATE SQLite::SQLite3)
else()
    target_link_libraries(${PROJECT_NAME} PRIVATE ${SQLITE3_LIBRARIES})
endif()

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
