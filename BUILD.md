# 数据安全柜命令行工具 (dv) 编译说明

## 系统要求

- CMake 3.14 或更高
- C++17 兼容编译器
  - Windows: Visual Studio 2017+
  - Linux: GCC 7+ 或 Clang 5+
  - macOS: Xcode 10+ 或 Clang 5+
- SQLite3 开发库
- libcurl 开发库
- YCrypto 加密库（必须）
- OpenSSL 开发库（必须）
- secp256k1 库（必须）

## 依赖安装

### Windows

方法 1：使用 vcpkg（推荐）

    git clone https://github.com/Microsoft/vcpkg.git
    cd vcpkg
    .\bootstrap-vcpkg.bat
    .\vcpkg integrate install
    .\vcpkg install sqlite3:x64-windows curl:x64-windows

方法 2：手动安装

1. 从 https://www.sqlite.org/download.html 下载 SQLite3 预编译文件
2. 将 sqlite3.dll 和 sqlite3.lib 放入系统 PATH 或项目可见位置
3. 安装 libcurl（建议仍使用 vcpkg）

### Linux (Ubuntu/Debian)

    sudo apt-get update
    sudo apt-get install cmake build-essential libsqlite3-dev libcurl4-openssl-dev

### Linux (CentOS/RHEL/Fedora)

    sudo yum install cmake gcc-c++ sqlite-devel libcurl-devel
    # 或较新版本
    sudo dnf install cmake gcc-c++ sqlite-devel libcurl-devel

### macOS

    brew install cmake sqlite3 curl

## 编译步骤

### 1. 创建构建目录

    cd datasafebox-cmd-cli
    mkdir build
    cd build

### 2. 配置项目

**必须配置以下变量（环境变量或 CMake 变量皆可）：**

| 变量名 | 说明 |
|-------|------|
| `YCRYPTO_ROOT_DIR` | YCrypto 根目录 |
| `OPENSSL_ROOT_DIR` | OpenSSL 根目录 |
| `SECP256K1_ROOT_DIR` | secp256k1 根目录 |
| `OPENBAO_SERVICE_URL` | OpenBao 服务地址（用于加密安全域私钥） |

**后端 API 编译期配置（通过 -D 传入）：**

| 变量名 | 说明 | 
|-------|------|
| `DOMAIN_MGR_SERVICE_URL` | 后端服务地址 | 
| `ENABLE_BACKEND_API` | 是否启用后端 API |

Linux/macOS 示例：

    cmake .. \
        -DYCRYPTO_ROOT_DIR=/path/to/ycrypto \
        -DOPENSSL_ROOT_DIR=/path/to/openssl \
        -DSECP256K1_ROOT_DIR=/path/to/secp256k1 \
        -DOPENBAO_SERVICE_URL="http://127.0.0.1:8200" \
        -DDOMAIN_MGR_SERVICE_URL="http://localhost:6888" \
        -DENABLE_BACKEND_API=1

Windows (Visual Studio 2022) 示例：

    cmake .. -G "Visual Studio 17 2022" -A x64 ^
        -DCMAKE_TOOLCHAIN_FILE=C:/path/to/vcpkg/scripts/buildsystems/vcpkg.cmake ^
        -DVCPKG_TARGET_TRIPLET=x64-windows ^
        -DYCRYPTO_ROOT_DIR=C:/path/to/ycrypto ^
        -DOPENSSL_ROOT_DIR=C:/path/to/openssl ^
        -DSECP256K1_ROOT_DIR=C:/path/to/secp256k1 ^
        -DOPENBAO_SERVICE_URL="http://127.0.0.1:8200" ^
        -DDOMAIN_MGR_SERVICE_URL="http://localhost:6888" ^
        -DENABLE_BACKEND_API=1

> 说明：`DOMAIN_MGR_SERVICE_URL` 与 `ENABLE_BACKEND_API` 为编译期宏，修改后需要重新执行 `cmake ..` 重新生成。

### 3. 编译

    cmake --build . --config Release

## 编译输出

- Windows: `build/Release/dv.exe`
- Linux/macOS: `build/dv`

## 验证

    ./dv --version
    ./dv --help

## 数据库路径

命令行工具与 Qt 客户端共用同一个 SQLite 数据库：

| 系统 | 路径 |
|------|------|
| Windows | `%LOCALAPPDATA%\yeeztech\datasafebox-client\QML\OfflineStorage\Databases\` |
| Linux | `~/.local/share/yeeztech/datasafebox-client/QML/OfflineStorage/Databases/` |
| macOS | `~/Library/Application Support/yeeztech/datasafebox-client/QML/OfflineStorage/Databases/` |

## 常见问题

### 1. 缺少 YCRYPTO_ROOT_DIR / OPENSSL_ROOT_DIR / SECP256K1_ROOT_DIR

请确保这些路径包含 `include` 和 `lib` 子目录，并在 cmake 命令中正确传入：

    cmake .. -DYCRYPTO_ROOT_DIR=/path/to/ycrypto \
             -DOPENSSL_ROOT_DIR=/path/to/openssl \
             -DSECP256K1_ROOT_DIR=/path/to/secp256k1 \
             -DOPENBAO_SERVICE_URL="http://127.0.0.1:8200"

### 2. CMake 找不到 SQLite3

    cmake .. -DSQLite3_INCLUDE_DIR=/path/to/sqlite3/include \
             -DSQLite3_LIBRARY=/path/to/sqlite3/lib/libsqlite3.so

### 3. Windows 缺少 sqlite3.lib / curl

使用 vcpkg 安装：

    vcpkg install sqlite3:x64-windows curl:x64-windows

### 4. 运行时找不到动态库

Windows：确保 sqlite3.dll 和 libcurl.dll 在 PATH 或与 `dv.exe` 同目录。

Linux：

    export LD_LIBRARY_PATH=/path/to/sqlite3/lib:/path/to/curl/lib:$LD_LIBRARY_PATH

## 开发模式

    cmake .. -DCMAKE_BUILD_TYPE=Debug
    cmake --build . --config Debug

## 清理构建

    rm -rf build

## 快速开始

    # 编译
    mkdir build && cd build
    cmake .. -DYCRYPTO_ROOT_DIR=/path/to/ycrypto \
             -DOPENSSL_ROOT_DIR=/path/to/openssl \
             -DSECP256K1_ROOT_DIR=/path/to/secp256k1
    cmake --build . --config Release

    # 运行
    ./dv auth login
    ./dv domain create -n "测试安全域" --payer admin
    ./dv domain list

## 打包 DEB（含 bin/lib/include 与依赖库）

已提供一键脚本：`tools/build_deb.sh`。脚本会：

- 编译项目
- 打包 `bin/`、`lib/`、`include/` 内容
- 打包运行时依赖共享库（包含 `/usr/local/lib` 下关键依赖和 `ldd` 递归依赖）
- 生成可安装包：`dist/datasafebox-cmd-cli.deb`

使用方法：

    cd datasafebox-cmd-cli
    chmod +x tools/build_deb.sh
    OPENBAO_SERVICE_URL="https://kms.dianshudata.com:8200" \
    DOMAIN_MGR_SERVICE_URL="http://10.100.100.240:8001/" \
    ./tools/build_deb.sh

安装：

    sudo dpkg -i dist/datasafebox-cmd-cli.deb

安装后可直接运行：

    dv --version
