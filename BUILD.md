# 数据安全柜命令行工具 (dv) 编译说明

## 系统要求

- CMake 3.14 或更高版本
- C++17 兼容的编译器
  - Windows: Visual Studio 2017+ 或 MinGW-w64
  - Linux: GCC 7+ 或 Clang 5+
  - macOS: Xcode 10+ 或 Clang 5+
- SQLite3 开发库

## 依赖安装

### Windows

方法1: 使用 vcpkg

    git clone https://github.com/Microsoft/vcpkg.git
    cd vcpkg
    .\bootstrap-vcpkg.bat
    .\vcpkg integrate install
    .\vcpkg install sqlite3:x64-windows

方法2: 手动安装
1. 从 https://www.sqlite.org/download.html 下载 SQLite3 预编译二进制文件
2. 将 sqlite3.dll 和 sqlite3.lib 放置到系统路径或项目目录

### Linux (Ubuntu/Debian)

    sudo apt-get update
    sudo apt-get install cmake build-essential libsqlite3-dev

### Linux (CentOS/RHEL/Fedora)

    sudo yum install cmake gcc-c++ sqlite-devel
    # 或者对于较新版本
    sudo dnf install cmake gcc-c++ sqlite-devel

### macOS

    brew install cmake sqlite3

## 编译步骤

### 1. 创建构建目录

    cd datasafebox-cmd-cli
    mkdir build
    cd build

### 2. 配置项目

Linux/macOS:

    cmake ..

Windows (Visual Studio):

    cmake .. -G "Visual Studio 16 2019" -A x64

Windows (MinGW):

    cmake .. -G "MinGW Makefiles"

使用 vcpkg (Windows):

    cmake .. -DCMAKE_TOOLCHAIN_FILE=[vcpkg root]/scripts/buildsystems/vcpkg.cmake

### 3. 编译

Linux/macOS/MinGW:

    cmake --build . --config Release
    # 或者直接使用 make
    make -j4

Windows (Visual Studio):

    cmake --build . --config Release

### 4. 安装 (可选)

    sudo cmake --install .
    # 或者指定安装路径
    cmake --install . --prefix /usr/local

## 编译输出

编译成功后，可执行文件 dv (Windows 上为 dv.exe) 将位于：
- Linux/macOS: build/dv
- Windows: build/Release/dv.exe 或 build/Debug/dv.exe

## 验证安装

    ./dv --version
    ./dv --help

## 数据库路径

命令行工具与 Qt 客户端共享同一个 SQLite 数据库，路径如下：

| 操作系统 | 数据库路径 |
|---------|-----------|
| Windows | %LOCALAPPDATA%\yeeztech\datasafebox-client\QML\OfflineStorage\Databases\ |
| Linux | ~/.local/share/yeeztech/datasafebox-client/QML/OfflineStorage/Databases/ |
| macOS | ~/Library/Application Support/yeeztech/datasafebox-client/QML/OfflineStorage/Databases/ |

## 常见问题

### 1. CMake 找不到 SQLite3

如果 CMake 无法自动找到 SQLite3，可以手动指定路径：

    cmake .. -DSQLite3_INCLUDE_DIR=/path/to/sqlite3/include \
             -DSQLite3_LIBRARY=/path/to/sqlite3/lib/libsqlite3.so

### 2. Windows 编译时缺少 sqlite3.lib

确保已正确安装 SQLite3 开发库，或者使用 vcpkg 安装：

    vcpkg install sqlite3:x64-windows

### 3. Linux 编译时找不到 pthread

确保链接了 pthread 库，CMakeLists.txt 已包含此配置。如果仍有问题：

    cmake .. -DCMAKE_CXX_FLAGS="-pthread"

### 4. 运行时找不到动态库

Windows: 确保 sqlite3.dll 在系统 PATH 或与 dv.exe 同一目录

Linux:

    export LD_LIBRARY_PATH=/path/to/sqlite3/lib:$LD_LIBRARY_PATH

## 开发模式编译

启用调试信息：

    cmake .. -DCMAKE_BUILD_TYPE=Debug
    make

## 清理构建

    rm -rf build
    # 或者在 build 目录中
    make clean

## 快速开始示例

    # 编译
    mkdir build && cd build
    cmake ..
    make -j4

    # 运行
    ./dv auth register -u admin -p password123 --confirm password123
    ./dv auth login -u admin -p password123
    ./dv domain create -n "测试安全域" --payer creator
    ./dv domain list
