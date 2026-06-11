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
- `libcryptsetup`（LUKS 加密盘的格式化 / 解锁 / 关闭走库接口，不再调用 `cryptsetup` 命令行）

说明：

- 本地存储访问层已经切换到 `WCDB`，不再直接依赖 `SQLite3` 的 CMake 包。
- 当前通过 `find_package(sentry CONFIG REQUIRED)` 查找 `sentry-native`；构建机上需要能被 CMake 发现 `sentry.h` 与 `sentryConfig.cmake`
- `OPENBAO_SERVICE_URL` 是必填的编译期变量；未提供时，配置阶段会直接失败。

## 3. 常见系统包

Ubuntu / Debian 上，建议先安装基础工具链和常见系统库：

```bash
sudo apt-get update
sudo apt-get install -y cmake build-essential pkg-config libcurl4-openssl-dev libssl-dev libcryptsetup-dev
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

### 5.4 libcryptsetup

| 变量名 | 说明 |
| --- | --- |
| `libcryptsetup_INCLUDE_DIR` | 包含 `libcryptsetup.h` 的目录 |
| `libcryptsetup_LIBRARY` | `libcryptsetup` 路径 |

Ubuntu / Debian 上安装 `libcryptsetup-dev` 后通常无需手动指定。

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

## 10. 打包 DEB（单包 + DKMS）

当前仓库提供一键打包脚本：`tools/build_deb.sh`。

脚本当前行为：

- 用当前 CMake 配置构建 `dv`
- 生成一个 `datasafebox-cmd-cli` deb
- 不再在打包机上构建 `trammel.ko`
- 不再依赖 `KERNEL_RELEASE` 或打包机上的内核头文件
- 在同一个 deb 内打包：
  - `/opt/datasafebox-cmd-cli/bin|lib|include`
  - `/usr/bin/dv`
  - `/usr/src/trammel-<VERSION>/`
  - `/usr/lib/datasafebox-cmd-cli/manage.sh`
- 默认会对包内 `/usr/src/trammel-<VERSION>/` 的 DKMS 源码副本做轻量混淆，并把本地头文件展开后收敛为唯一的 `trammel.c`；仓库里的 `trammel_lkm/` 明文源码保持不变
- 默认混淆还会把项目自定义宏、项目类型名、结构体字段名和函数/局部形参名重命名为稳定哈希样式名称，把所有系统 `#include <...>` 收拢到 `trammel.c` 顶部，对敏感字符串做拆片，并为选定内核 API / 常量生成别名层
- 为单包生成 `postinst/prerm/postrm` 和共用安装脚本
- 构建完成后仅输出一个正式安装文件：`dist/datasafebox-cmd-cli_<VERSION>_<ENV>_<ARCH>.deb`
- 若启用默认混淆，还会额外生成一个不打进 deb 的映射文件：`dist/trammel-obfuscation_<VERSION>_<ENV>_<ARCH>.json`，其中包含 `global`、`local`、`macro_mapping`、`field_mapping`、`api_aliases` 和 `const_aliases`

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
- 打包脚本不再依赖目标内核版本；无需传 `KERNEL_RELEASE`

### 10.2 打包示例

```bash
cp tools/build_env/test.env.example tools/build_env/test.env
# 编辑 tools/build_env/test.env，填入真实 test 环境配置

./tools/build_deb.sh --env test
```

使用 shell 环境变量覆盖 profile 示例：

```bash
DEBUG_LOG=1 ENABLE_SYNC_API=0 ./tools/build_deb.sh --env test
```

仅供内部排障的明文打包开关：

```bash
TRAMMEL_OBFUSCATE=0 ./tools/build_deb.sh --env test
```

说明：

- 默认 `TRAMMEL_OBFUSCATE=1` 时，deb 中的 `trammel` DKMS 源码形态为唯一的 `trammel.c`，不再保留任何项目本地 `.h`
- 默认 `TRAMMEL_OBFUSCATE=1` 时，`trammel.c` 开头会集中放置所有系统 `#include <...>`；项目宏、项目类型名、项目结构体字段名和函数/局部形参会被改名；敏感字符串会被拆片；选定内核 API / 常量会通过顶部别名层收敛；预处理指令仍保持一行一个
- `TRAMMEL_OBFUSCATE=0` 时，包内恢复当前明文多文件源码布局，且不会生成映射文件

### 10.3 安装与语义

官方安装入口是单个本地 deb。为避免旧版 Ubuntu `apt` 在“直接安装本地 deb 文件”时打印
`has no Size information` 和 `_apt ... Permission denied` 之类的噪音，默认安装方式改为：

```bash
sudo dpkg -i ./dist/datasafebox-cmd-cli_1.0.1_test_amd64.deb || sudo apt-get install -f -y
```

说明：

- `dpkg -i ./xxx.deb` 会直接安装本地文件，不会触发 `apt install ./xxx.deb` 在旧版 APT 上的本地文件 warning
- 若系统缺少 `dkms`、`kmod` 或其他依赖，`dpkg -i` 会先把包解开，再由 `sudo apt-get install -f -y` 自动补齐依赖并完成配置
- 若依赖已经齐全，通常只执行 `dpkg -i` 就会直接安装成功
- 包内会把 `trammel` 源码安装到 `/usr/src/trammel-<VERSION>/`
- 默认安装包里的 `trammel` DKMS 源码会收敛为 `/usr/src/trammel-<VERSION>/trammel.c`，目录下不再保留任何项目本地 `.h`
- 默认收敛后的 `trammel.c` 会把所有系统 `#include <...>` 放在文件顶部，项目自定义宏名、项目类型名、项目结构体字段名和函数/局部形参名改成难读的稳定映射名；敏感字符串会被拆片；选定内核 API / 常量会通过别名层改写；普通代码按“稳定优先”策略尽量减少换行
- `postinst` 会按目标机当前 `uname -r` 触发 DKMS 构建、安装并尝试加载 `trammel`
- 若 DKMS 构建成功并完成加载：
  - 会写入 `/etc/modules-load.d/datasafebox-trammel.conf`
  - `/dev/trammel` 应可用
- 若当前内核缺少匹配 headers，或 DKMS 编译 / `modprobe` 失败：
  - 安装整体不会回滚
  - `dv` 仍可正常使用
  - 安装脚本会输出修复提示和 `make.log` 路径
- Secure Boot 不在当前包内自动处理范围；若因签名问题导致 `modprobe` 失败，会给出提示，但不会自动执行 MOK 流程

若仍坚持使用 `apt install ./xxx.deb`：

- 包本身仍可安装，但在 Ubuntu 20.04 一类较旧的 APT 版本上，可能出现 `has no Size information`
  和 `_apt ... Permission denied` 提示
- 尤其当 deb 位于 `/root/...` 目录下时，`_apt` 用户无法穿过 `/root`，APT 会退回 root 继续安装并打印告警
- 这类提示不代表 deb 已损坏；若想完全避开，优先使用上面的 `dpkg -i ... || apt-get install -f -y`

补装 headers 后重试 DKMS 安装：

```bash
sudo apt install linux-headers-$(uname -r)
sudo dpkg-reconfigure datasafebox-cmd-cli
```

安装后可验证：

```bash
dv --version
dkms status | grep '^trammel, '
lsmod | grep '^trammel' || true
test -e /dev/trammel && echo ok
```

卸载后可验证：

```bash
test ! -x /opt/datasafebox-cmd-cli/bin/dv && echo cli-removed
lsmod | grep '^trammel' || echo module-removed
test ! -f /etc/modules-load.d/datasafebox-trammel.conf && echo no-autoload
dkms status | grep '^trammel, ' || echo dkms-removed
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

### 11.4 目标机安装时缺少内核头文件

当前打包流程不再要求打包机预装内核头文件。若目标机安装 `datasafebox-cmd-cli` 时缺少与当前运行内核匹配的 headers，DKMS 构建会失败，但 CLI 仍会安装成功。

修复方式：

```bash
sudo apt install linux-headers-$(uname -r)
sudo dpkg-reconfigure datasafebox-cmd-cli
```

若仍失败，请检查：

- `/var/lib/dkms/trammel/<VERSION>/build/make.log`
- 当前运行内核是否在支持范围 `4.15.x` 到 `6.x`
