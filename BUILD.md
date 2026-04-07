# 数据安全柜命令行工具（dv）Linux 编译说明

本文档以当前 `CMakeLists.txt`、`cmake/Find*.cmake` 和 `tools/build_deb.sh` 为准，描述当前仓库可用的构建方式。

## 1. 系统要求

- Linux
- CMake 3.14 或更高
- C++17 兼容编译器
  - GCC 7+
  - Clang 5+

当前工程是 Linux only：

- `CMakeLists.txt` 会在非 Linux 平台直接报错
- 默认可执行文件输出到 `bin/`
- 默认共享库和静态库输出到 `lib/`

## 2. 依赖概览

当前构建所需依赖：

- `CURL`
- `OpenSSL`
- `WCDB`
- `YCrypto`
- `secp256k1`
- `sentry-native`

说明：

- 本地存储访问层已经切换到 `WCDB`，不再直接依赖 `SQLite3` 的 CMake 包。
- 当前通过 `find_package(sentry CONFIG REQUIRED)` 查找 `sentry-native`；构建机上需要能被 CMake 发现 `sentry.h` 与 `sentryConfig.cmake`
- `OPENBAO_SERVICE_URL` 是必填的编译期变量；未提供时，配置阶段会直接失败。

## 3. 常见系统包

Ubuntu / Debian 上，建议先安装基础工具链和常见系统库：

```bash
sudo apt-get update
sudo apt-get install -y cmake build-essential pkg-config libcurl4-openssl-dev libssl-dev
```

其余依赖说明：

- `WCDB`、`YCrypto`、`secp256k1` 可以来自系统目录、`/usr/local`，或你自己的自定义安装目录
- `sentry-native` 也可以来自系统目录或 `/usr/local`；若不在默认前缀，可通过 `CMAKE_PREFIX_PATH` 或 `sentry_DIR` 指定
- 如果 CMake 自动搜索不到这些依赖，请使用下一节的显式覆盖变量

## 4. CMake 配置输入

### 4.1 必填变量

| 变量名 | 说明 |
| --- | --- |
| `OPENBAO_SERVICE_URL` | OpenBao 服务地址；当前配置阶段必须显式传入 |

### 4.2 常用编译期变量

| 变量名 | 说明 |
| --- | --- |
| `DOMAIN_MGR_SERVICE_URL` | 域管理后端地址 |
| `DIANSHU_SSO_SERVICE_URL` | Casdoor SSO 地址 |
| `CASDOOR_REDIRECT_URI` | CLI 登录回调地址 |
| `CASDOOR_STATE_URL` | CLI 登录 state 地址 |
| `SENTRY_DSN` | Sentry DSN；`tools/build_deb.sh` 要求非空，直接执行 `cmake` 时默认可留空 |
| `ENABLE_BACKEND_API` | 是否启用后端接口，`1/0` |
| `ENABLE_SYNC_API` | 是否启用同步接口，`1/0` |
| `DEBUG_LOG` | 是否启用网络调试日志，`ON/OFF` 或 `1/0` |

### 4.3 从环境变量读取的 Casdoor 配置

以下变量在配置阶段从环境变量读取，并写入 CMake cache：

- `CASDOOR_CLIENT_ID`
- `CASDOOR_CLIENT_SECRET`
- `CASDOOR_ORGANIZATION_NAME`

推荐在执行 `cmake -S . -B build ...` 之前先导出：

```bash
export CASDOOR_CLIENT_ID="your-client-id"
export CASDOOR_CLIENT_SECRET="your-client-secret"
export CASDOOR_ORGANIZATION_NAME="your-org"
```

## 5. 依赖路径覆盖变量

当前仓库里的 `cmake/Find*.cmake` 使用 `find_path()` 和 `find_library()` 搜索依赖。若依赖不在标准搜索路径中，可显式传入以下变量：

### 5.1 WCDB

| 变量名 | 说明 |
| --- | --- |
| `WCDB_INCLUDE_DIR` | 包含 `WCDB/WCDBCpp.h` 的目录 |
| `WCDB_LIBRARY` | `libWCDB.so` 或等价库文件路径 |

### 5.2 YCrypto

| 变量名 | 说明 |
| --- | --- |
| `YCrypto_INCLUDE_DIR` | 包含 `core/byte.h`、`crypto/stdeth.h`、`toolkit/terminus.h` 的目录 |
| `YCrypto_CORE_LIBRARY` | `libycrypto_core` 路径 |
| `YCrypto_STDETH_LIBRARY` | `libycrypto_stdeth` 路径 |
| `YCrypto_TOOLKIT_LIBRARY` | `libycrypto_toolkit` 路径 |

### 5.3 secp256k1

| 变量名 | 说明 |
| --- | --- |
| `secp256k1_INCLUDE_DIR` | 包含 `secp256k1.h` 的目录 |
| `secp256k1_LIBRARY` | `libsecp256k1` 路径 |

## 6. 配置与编译

推荐从仓库根目录执行：

```bash
cd datasafebox-cmd-cli
```

### 6.1 最小配置示例

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DOPENBAO_SERVICE_URL="https://kms.example.com:8200"
```

### 6.2 带后端配置的常用示例

```bash
export CASDOOR_CLIENT_ID="your-client-id"
export CASDOOR_CLIENT_SECRET="your-client-secret"
export CASDOOR_ORGANIZATION_NAME="your-org"

cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DOPENBAO_SERVICE_URL="https://kms.example.com:8200" \
  -DDOMAIN_MGR_SERVICE_URL="https://dsbox.example.com" \
  -DDIANSHU_SSO_SERVICE_URL="https://sso.example.com" \
  -DCASDOOR_REDIRECT_URI="https://account.example.com/callback/" \
  -DCASDOOR_STATE_URL="https://example.com/cliCallback" \
  -DENABLE_BACKEND_API=1 \
  -DENABLE_SYNC_API=0 \
  -DDEBUG_LOG=OFF
```

### 6.3 依赖不在默认路径时的示例

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DOPENBAO_SERVICE_URL="https://kms.example.com:8200" \
  -DWCDB_INCLUDE_DIR=/opt/wcdb/include \
  -DWCDB_LIBRARY=/opt/wcdb/lib/libWCDB.so \
  -DYCrypto_INCLUDE_DIR=/opt/ycrypto/include \
  -DYCrypto_CORE_LIBRARY=/opt/ycrypto/lib/libycrypto_core.so \
  -DYCrypto_STDETH_LIBRARY=/opt/ycrypto/lib/libycrypto_stdeth.so \
  -DYCrypto_TOOLKIT_LIBRARY=/opt/ycrypto/lib/libycrypto_toolkit.so \
  -Dsecp256k1_INCLUDE_DIR=/opt/secp256k1/include \
  -Dsecp256k1_LIBRARY=/opt/secp256k1/lib/libsecp256k1.so
```

### 6.4 编译

```bash
cmake --build build -j"$(nproc)"
```

编译输出：

- 可执行文件：`bin/dv`
- 运行时库/归档库：`lib/`

## 7. 测试、格式化与检查

### 7.1 运行测试

```bash
ctest --test-dir build --output-on-failure
```

当前 CMake 注册了以下测试目标：

- `database_smoke`
- `cli_contract_smoke`
- `utils_contract`
- `http_internal_smoke`
- `api_client_header_smoke`
- `instance_whitelist_utils_smoke`
- `message_list_smoke`
- `message_auto_submit_smoke`

### 7.2 代码格式化

```bash
tools/format_cpp.sh
cmake --build build --target format_cpp
```

当前格式化脚本会处理 `src/` 和 `test/` 下的 `*.cpp`、`*.h`、`*.hpp` 文件。

### 7.3 静态检查

```bash
tools/lint_cpp.sh
cmake --build build --target lint_cpp
```

当前 lint 脚本会逐个对 `src/` 下的 `*.cpp` 运行 `clang-tidy`，并使用 `build/compile_commands.json` 解析编译参数。

## 8. 运行与验证

编译完成后可直接运行：

```bash
./bin/dv --version
./bin/dv --help
```

若需要快速做一次交互验证：

```bash
./bin/dv auth login
./bin/dv domain list
```

## 9. 本地数据库路径

当前 CLI 的本地数据库按用户作用域分目录存储：

| 作用域 | 路径 |
| --- | --- |
| 未登录匿名作用域 | `~/.local/share/yeeztech/datasafebox-client/anonymous/QML/OfflineStorage/Databases/` |
| 已登录用户作用域 | `~/.local/share/yeeztech/datasafebox-client/users/<md5(auth_user_id)>/QML/OfflineStorage/Databases/` |

补充说明：

- 当前 session 文件：`~/.dv/session`
- 当前配置文件：`~/.dv/config.yaml`
- session 中保存的是 `auth_user_id`
- 旧共享数据库不会自动迁移到新目录结构

更详细的 schema 和多用户隔离说明见 [`SQLITE.md`](SQLITE.md)。

## 10. 打包 DEB（含 `dv` 与 `trammel.ko`）

当前仓库提供一键打包脚本：`tools/build_deb.sh`。

脚本当前行为：

- 用当前 CMake 配置构建 `dv`
- 将打包入 deb 的真实 `dv` ELF 复制到 staging 目录后计算 SHA-256
- 使用该 SHA-256 通过 `DVAGENT_HASH_OVERRIDE` 构建 `trammel_lkm/trammel.ko`
- 校验 `trammel.ko` 中已写入目标哈希
- 打包 `bin/`、`lib/`、`include/` 和运行时依赖
- 将模块私有打包到 `/opt/datasafebox-cmd-cli/share/trammel/<KERNEL_RELEASE>/trammel.ko`
- 生成 `templates/preinst/postinst/prerm/postrm`
- 输出安装包到 `dist/datasafebox-cmd-cli_<env>.deb`

### 10.1 打包前准备

打包时必须显式指定环境：

```bash
./tools/build_deb.sh --env test
./tools/build_deb.sh --env prod
```

脚本会先加载对应 profile 文件：

- `tools/build_env/test.env`
- `tools/build_env/prod.env`

仓库提交的模板文件：

- `tools/build_env/test.env.example`
- `tools/build_env/prod.env.example`

推荐先复制模板：

```bash
cp tools/build_env/test.env.example tools/build_env/test.env
cp tools/build_env/prod.env.example tools/build_env/prod.env
```

构建前还需要在构建机/打包机上预装 `sentry-native` 共享库开发包，并确保以下文件可被 CMake 发现：

- `sentry.h`
- `sentryConfig.cmake` 或等效 `sentry` package config

若安装在非标准前缀，可通过 `CMAKE_PREFIX_PATH` 或 `sentry_DIR` 指定安装位置。

profile 文件和可选覆盖环境变量都使用以下键：

- `CASDOOR_CLIENT_ID`
- `CASDOOR_CLIENT_SECRET`
- `CASDOOR_ORGANIZATION_NAME`
- `OPENBAO_SERVICE_URL`
- `DOMAIN_MGR_SERVICE_URL`
- `DIANSHU_SSO_SERVICE_URL`
- `CASDOOR_REDIRECT_URI`
- `CASDOOR_STATE_URL`
- `SENTRY_DSN`
- `ENABLE_BACKEND_API`
- `ENABLE_SYNC_API`
- `DEBUG_LOG`

其中：

- `tools/build_env/*.env` 为本地真实配置文件，已加入 `.gitignore`
- `CASDOOR_CLIENT_ID`、`CASDOOR_CLIENT_SECRET`、`CASDOOR_ORGANIZATION_NAME` 在 profile 或当前 shell 环境中必须提供
- `SENTRY_DSN` 在 profile 或当前 shell 环境中必须提供，不能为空
- `ENABLE_BACKEND_API`、`ENABLE_SYNC_API`、`DEBUG_LOG` 只接受 `0/1`
- 当前 shell 中已导出的同名环境变量优先级高于 profile 文件，可用于临时覆盖单个值
- `KERNEL_RELEASE` 不在 profile 文件中维护；若不显式传入，默认取当前机器 `uname -r`

### 10.2 打包示例

```bash
cp tools/build_env/test.env.example tools/build_env/test.env
# 编辑 tools/build_env/test.env，填入真实 test 环境配置

KERNEL_RELEASE="$(uname -r)" \
./tools/build_deb.sh --env test
```

使用 shell 环境变量覆盖 profile 示例：

```bash
DEBUG_LOG=1 ENABLE_SYNC_API=0 ./tools/build_deb.sh --env test
```

### 10.3 安装与语义

```bash
sudo dpkg -i dist/datasafebox-cmd-cli_test.deb
```

当前包的安装语义：

- 包内 `trammel.ko` 绑定构建时的 `KERNEL_RELEASE`
- 安装时会先比较目标机 `uname -r` 和包内 `KERNEL_RELEASE`
- 若内核匹配：`postinst` 会把模块部署到 `/lib/modules/<KERNEL_RELEASE>/extra/trammel.ko`，写入 `/etc/modules-load.d/datasafebox-cmd-cli-trammel.conf`，执行 `depmod` 并加载 `trammel`
- 若内核不匹配且当前安装可交互：`preinst` 会通过 debconf 明确提示当前内核和目标内核，并询问是否改为只安装 CLI
- 若选择 CLI-only：安装继续完成，但不会向 `/lib/modules` 和 `/etc/modules-load.d` 写入 `trammel` 相关文件；依赖 `/dev/trammel` 的命令仍会沿用现有报错
- 若内核不匹配且当前安装不可交互：默认失败；可显式设置 `DATASAFEBOX_CMD_CLI_ONLY_INSTALL=1` 直接执行 CLI-only 安装
- 执行 `apt remove datasafebox-cmd-cli` 或 `dpkg -r datasafebox-cmd-cli` 时：
  - 若系统已部署并加载 `trammel`：`prerm` 会先卸载模块，`postrm` 会删除 `/lib/modules/<KERNEL_RELEASE>/extra/trammel.ko` 和 `/etc/modules-load.d/datasafebox-cmd-cli-trammel.conf`，然后执行 `depmod`
  - 若当前是 CLI-only 安装，或系统上没有模块产物：只移除 CLI 文件，不会因模块不存在报错
  - 若模块已加载但无法卸载：卸载会直接失败，避免出现“CLI 已删但内核残留”的假成功
- 执行 `apt purge` 时，会在上述 remove 清理基础上额外清理 debconf 状态

无交互 CLI-only 安装示例：

```bash
DATASAFEBOX_CMD_CLI_ONLY_INSTALL=1 sudo dpkg -i dist/datasafebox-cmd-cli_test.deb
```

安装后可验证：

```bash
# 完整安装（内核匹配）
lsmod | grep '^trammel'
test -e /dev/trammel && echo ok

# CLI-only 安装
test ! -f /etc/modules-load.d/datasafebox-cmd-cli-trammel.conf && echo no-autoload
dv --version
```

卸载后可验证：

```bash
test ! -x /opt/datasafebox-cmd-cli/bin/dv && echo cli-removed
lsmod | grep '^trammel' || echo module-removed
test ! -f /etc/modules-load.d/datasafebox-cmd-cli-trammel.conf && echo no-autoload
test ! -f /lib/modules/"$(uname -r)"/extra/trammel.ko && echo no-module-file
```

## 11. 常见问题

### 11.1 `OPENBAO_SERVICE_URL` 未设置

配置阶段会直接失败。请显式传入：

```bash
cmake -S . -B build -DOPENBAO_SERVICE_URL="https://kms.example.com:8200"
```

### 11.2 CMake 找不到 WCDB / YCrypto / secp256k1

优先检查依赖是否安装到系统默认搜索路径或 `/usr/local`。若仍无法找到，请显式传入本文件第 5 节中的覆盖变量。

### 11.3 运行时找不到动态库

如果依赖库位于自定义目录，请确保运行时动态库搜索路径可见，例如：

```bash
export LD_LIBRARY_PATH=/opt/wcdb/lib:/opt/ycrypto/lib:/opt/secp256k1/lib:$LD_LIBRARY_PATH
```

### 11.4 打包时找不到内核头文件

`tools/build_deb.sh` 会检查 `/lib/modules/<KERNEL_RELEASE>/build`。请先安装与目标内核匹配的头文件后再打包。
