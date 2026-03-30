# 数据安全柜命令行工具 (dv) Linux 编译说明

## 系统要求

- CMake 3.14 或更高
- C++17 兼容编译器
  - Linux: GCC 7+ 或 Clang 5+
- SQLite3 开发库
- libcurl 开发库
- YCrypto 加密库（必须）
- OpenSSL 开发库（必须）
- secp256k1 库（必须）

## 依赖安装

### Linux (Ubuntu/Debian)

    sudo apt-get update
    sudo apt-get install cmake build-essential libsqlite3-dev libcurl4-openssl-dev

### Linux (CentOS/RHEL/Fedora)

    sudo yum install cmake gcc-c++ sqlite-devel libcurl-devel
    # 或较新版本
    sudo dnf install cmake gcc-c++ sqlite-devel libcurl-devel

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
| `DIANSHU_SSO_SERVICE_URL` | Casdoor SSO 服务地址 |
| `CASDOOR_CLIENT_ID` | Casdoor client ID，用于 CLI 直连查询用户 |
| `CASDOOR_CLIENT_SECRET` | Casdoor client secret，用于 CLI 直连查询用户 |
| `CASDOOR_ORGANIZATION_NAME` | Casdoor organization name，用于拼接用户 ID |
| `CASDOOR_REDIRECT_URI` | Casdoor OAuth redirect URI，用于 CLI 登录 |
| `CASDOOR_STATE_URL` | Casdoor OAuth state URL，用于 CLI 登录 |
| `ENABLE_BACKEND_API` | 是否启用后端 API |
| `DEBUG_LOG` | 是否启用网络调试日志，默认关闭 |

Linux 示例：

    cmake .. \
        -DYCRYPTO_ROOT_DIR=/path/to/ycrypto \
        -DOPENSSL_ROOT_DIR=/path/to/openssl \
        -DSECP256K1_ROOT_DIR=/path/to/secp256k1 \
        -DOPENBAO_SERVICE_URL="https://kms.dianshudata.com:8200" \
        -DDOMAIN_MGR_SERVICE_URL="https://test-dsbox.dianshudata.com" \
        -DDIANSHU_SSO_SERVICE_URL="https://test-sso.dianshudata.com" \
        -DCASDOOR_REDIRECT_URI="https://test-account.dianshudata.com/callback/" \
        -DCASDOOR_STATE_URL="https://test.dianshudata.com/cliCallback" \
        -DENABLE_BACKEND_API=1 \
        -DDEBUG_LOG=ON

    export CASDOOR_CLIENT_ID="your-client-id"
    export CASDOOR_CLIENT_SECRET="your-client-secret"
    export CASDOOR_ORGANIZATION_NAME="your-org"

> 说明：上述后端/Casdoor 配置均为编译期宏，修改后需要重新执行 `cmake ..` 重新生成。
> `DEBUG_LOG` 接受 CMake BOOL 值（如 `ON/OFF`、`1/0`），默认关闭。

### 3. 编译

    cmake --build . --config Release

## 编译输出

- Linux: `build/dv`

## 验证

    ./dv --version
    ./dv --help

## 数据库路径

命令行工具的本地数据库按当前用户作用域分目录保存：

| 作用域 | 路径 |
|------|------|
| 未登录匿名作用域 | `~/.local/share/yeeztech/datasafebox-client/anonymous/QML/OfflineStorage/Databases/` |
| 已登录用户作用域 | `~/.local/share/yeeztech/datasafebox-client/users/<md5(auth_user_id)>/QML/OfflineStorage/Databases/` |

说明：

- 会话文件保持全局：`~/.dv/session`
- 配置文件保持全局：`~/.dv/config.yaml`
- 旧共享数据库不会自动迁移到新目录结构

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

### 3. 运行时找不到动态库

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
- 对打包入 deb 的真实 `dv` ELF 计算 SHA-256
- 使用该哈希编译 `trammel_lkm/trammel.ko`
- 打包 `bin/`、`lib/`、`include/` 内容
- 打包运行时依赖共享库（包含 `/usr/local/lib` 下关键依赖和 `ldd` 递归依赖）
- 将 `trammel.ko` 安装到 `/lib/modules/<KERNEL_RELEASE>/extra/trammel.ko`
- 写入 `/etc/modules-load.d/datasafebox-cmd-cli-trammel.conf`，用于重启后自动加载模块
- 生成 `preinst/postinst/prerm/postrm`，在 `dpkg -i` 时校验内核版本并自动加载 `trammel`
- 生成可安装包：`dist/datasafebox-cmd-cli.deb`

注意：

- 该 deb 绑定打包时使用的 `KERNEL_RELEASE`，目标机 `uname -r` 必须完全一致，否则安装会在 `preinst` 阶段失败。
- `trammel.ko` 中写入的是包内真实 `dv` ELF 的哈希，不是 `/usr/bin/dv` wrapper 的哈希。

使用方法：

    cd datasafebox-cmd-cli
    chmod +x tools/build_deb.sh
    OPENBAO_SERVICE_URL="https://kms.dianshudata.com:8200" \
    DOMAIN_MGR_SERVICE_URL="http://10.100.100.240:8001/" \
    KERNEL_RELEASE="$(uname -r)" \
    DEBUG_LOG=1 \
    ./tools/build_deb.sh

安装：

    sudo dpkg -i dist/datasafebox-cmd-cli.deb

安装后将自动加载 `trammel`，并在重启后自动重新加载。可执行：

    lsmod | grep '^trammel'
    test -e /dev/trammel && echo ok

安装后也可直接运行：

    dv --version
