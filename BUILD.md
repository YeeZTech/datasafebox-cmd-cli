# 数据安全柜命令行工具（dv）Linux 编译说明

本文档以当前 `CMakeLists.txt` 为准，描述当前仓库可用的构建方式。

## 1. 架构说明

本项目已拆分为 **瘦客户端 + 常驻守护进程 + 内核模块** 三部分：

- **`dv`（瘦 gRPC 客户端）**：仅负责命令解析与 TUI 输出。它**不再链接 CoreLib**，而是通过
  Unix 域套接字（默认 `/run/dvagent/dvagent.sock`，可用 `DV_AGENT_SOCKET` 覆盖）以 gRPC
  调用守护进程。客户端侧的 gRPC 适配层在 `src/cli/sdk_facade.cpp`，对命令层暴露与旧
  `dscc_bridge` 完全一致的同步接口。
- **`dvagentd`（常驻守护进程，承载 CoreLib）**：以 root 身份常驻运行，内部链接
  **DSCC-SDK**（`data-safebox-core`，动态库 `libdscc_core` / `libdscc_common`）处理安全域/
  实例/审核/消息等全部核心业务逻辑，并复用 Bridge/会话/后端/配置层
  （`src/bridge/`、`src/config/`）。它将这些能力通过 `proto/dvagent.proto`（服务
  `DvAgent`）以 gRPC 暴露给 `dv`；同时通过 `KernelChannel`（libnl-genl-3.0）加入 trammel
  内核模块的 netlink「events」组，承载实例运行态监控与内核拦截事件转发。守护进程的运行与
  systemd 单元 `dvagent.service` 见 §7、§8。
- **trammel 内核模块**（`trammel_lkm/`）：LSM 式访问拦截，以 DKMS 源码随包分发，打包时由
  `tools/obfuscate_trammel.py` 难混淆并扁平化为单个 `trammel.c`。其 generic-netlink 事件面
  （`trammel_genl.c`）将拦截事件多播给守护进程。

登录回调、用户搜索、欠费检查等认证侧接口由 `src/bridge/backend_client.cpp` 直连后端（与
桌面客户端 CasdoorHelper 职责对应），现运行在守护进程内。旧版的本地数据库（WCDB）、HTTP
（libcurl）、密钥（YCrypto/secp256k1）等代码已移除；磁盘（LUKS）与内核模块交互等特权操作
统一由 root 守护进程执行。

## 2. 系统要求与依赖

- Linux（`CMakeLists.txt` 在非 Linux 平台直接报错）
- CMake 3.14+，C++17 编译器（GCC 7+ / Clang 5+）
- Qt 5.12+（Core、Network）
- gRPC / protobuf：`grpc++`、`protobuf`（pkg-config 发现）以及 `protoc`、`grpc_cpp_plugin`
  可执行文件——`dv` 与 `dvagentd` 在构建时由它们生成并链接 `proto/dvagent.proto` 的桩代码
- libnl-genl-3.0（`dvagentd` 的 `KernelChannel` 订阅 trammel netlink「events」组）
- 已编译的 DSCC-SDK（`data-safebox-core` 检出目录，先在其中完成构建；仅 `dvagentd` 链接它）
- 仅打包（`tools/build_deb.sh` / `tools/build_rpm.sh`）时另需：`dkms` 与目标内核头文件，
  用于在安装机上构建 trammel 内核模块。trammel 支持 4.19–6.11（x86_64 / ARM64，6.12 起
  编译即拒绝），DKMS 范围取自 `trammel_lkm/dkms.conf.in`。trammel 新增 `.c` 文件时须同步
  `tools/lib/pkg_stage.sh` 的 `TRAMMEL_BUNDLE_SOURCES`，否则混淆步骤会报错中止打包

Ubuntu / Debian：

```bash
sudo apt-get update
sudo apt-get install -y \
  cmake build-essential pkg-config qtbase5-dev \
  protobuf-compiler protobuf-compiler-grpc \
  libprotobuf-dev libgrpc++-dev libnl-genl-3-dev
# 打包时另需：
sudo apt-get install -y dkms linux-headers-$(uname -r)
```

CentOS Stream 9 / Rocky Linux 9 / RHEL9 / AlmaLinux 9（仅 EL9，见 §8.2）：

```bash
sudo dnf install -y epel-release
sudo dnf config-manager --set-enabled crb   # RHEL 上是 --enable rhel-CRB
sudo dnf install -y \
  cmake gcc-c++ make pkgconf-pkg-config qt5-qtbase-devel \
  protobuf-compiler protobuf-devel grpc-devel grpc-plugins \
  libnl3-devel cryptsetup-devel openssl-devel
# 打包时另需：
sudo dnf install -y dkms kernel-devel rpm-build
```

## 3. CMake 配置输入

### 3.1 必填变量

| 变量名 | 说明 |
| --- | --- |
| `DSCC_DIR` | DSCC-SDK 路径：`data-safebox-core` 检出目录（含 `dscc/` 头文件与 `build_debug/lib` 等构建产物），或打包目录（`include/` + `lib/` 布局）。也可用环境变量 `DSCC_DIR` 提供 |

### 3.2 双环境编译期变量

单个 `dv` 二进制内置 **test/prod 两套**端点配置，运行时由用户选择（见 §6 的
`dv config`）。每套端点用 `PROD_<KEY>` / `TEST_<KEY>` 注入。未显式提供 `PROD_*`/
`TEST_*` 时，回退到同名旧变量（两环境取同值），保证旧的单环境构建命令仍可编译。

| 变量名（`<ENV>` ∈ `PROD` / `TEST`） | 说明 |
| --- | --- |
| `<ENV>_DOMAIN_MGR_SERVICE_URL` | 后端 API 基地址（同时作 DSCC domain manager / server_url） |
| `<ENV>_DIANSHU_SSO_SERVICE_URL` | Casdoor SSO 基地址（同时作 DSCC 用户查询服务） |
| `<ENV>_OPENBAO_SERVICE_URL` | OpenBao KMS 地址 |
| `<ENV>_CASDOOR_CLIENT_ID` | Casdoor 客户端 ID |
| `<ENV>_CASDOOR_REDIRECT_URI` | CLI 登录的 OAuth 回调地址 |
| `<ENV>_CASDOOR_STATE_URL` | CLI 登录的 OAuth state 地址 |
| `<ENV>_TRANSFER_SIGNAL_URL` | 加密文件传输的信令服务地址（`file-transfer-go`），供 `dv transfer recv`。留空则该环境下 `dv transfer recv` 不可用 |
| `<ENV>_SENTRY_DSN` | 崩溃/错误上报的 Sentry DSN。留空即该环境完全不上报。两套通常填**同一个** DSN——Sentry 侧是同一个 project（`datasafebox-cmd-cli`），靠 `environment`（`production`/`test`）区分，与桌面客户端一致 |

> 说明：所有端点均无默认值，缺省即注入空串。空端点仍可编译（便于纯编译验证），
> 但运行期相关命令会因端点为空而失败。正式包由 `tools/build_deb.sh` 从
> `tools/build_env/{prod,test}.env` 注入两套真值。

### 3.1 Sentry 上报

`dv` / `dvagentd` / `dvwebd` 三个二进制都接入了 Sentry（sentry-native 0.16.0，由
CMake `FetchContent` 静态链入，`SENTRY_BACKEND=inproc`）。因此构建机需要
**libcurl 开发包**（`libcurl4-openssl-dev` / `libcurl-devel`）与可访问 GitHub 的网络；
除此之外无需预装 sentry-native，也不产生新的 `.so` 打包项。

运行期开关（按优先级）：

| 变量 | 作用 |
| --- | --- |
| `DV_SENTRY_DSN` | 覆盖编译期 DSN。**导出空串即彻底关闭上报** |
| `DV_TEST_SENTRY_DSN` | 同上，供 `test/test_all_commands_linux.sh` 在覆盖测试期间抑制上报 |
| `DV_SENTRY_DEBUG` | 打开 sentry-native 自身的诊断输出（走 stderr，不污染 stdout） |

打包时 `tools/lib/pkg_stage.sh` 用 `RelWithDebInfo` 构建，随后把调试信息拆到
`dist/debug/*.debug` 并 strip 发行二进制（包体不受影响），CI 再用 `sentry-cli
debug-files upload` 上传符号——没有这一步，Sentry 上的 native 栈只有函数名、
没有文件行号。

## 4. 构建步骤

目录模式变更扩展了 SDK 的公开 C++ 模型与接口，必须使用**同一次构建**的 DSCC 头文件及
全部三个库（`libdscc_core`、`libdscc_common`、`libdscc_transfer`），不能把新头文件与
旧版已安装动态库混用。使用全新构建目录，避免 `find_library` 缓存选中旧 SDK。
在用机器上验证时，不执行 install、ldconfig、服务重启或模块重载；手动暂存 SDK 后配置：

```bash
cmake -S . -B build_directory_mode \
  -DDSCC_DIR=/path/to/matching-staged-sdk \
  -DWCDB_INCLUDE_DIR=/path/to/third-party/include/WCDB \
  -DWCDB_LIBRARY=/path/to/third-party/lib/libWCDB.so
export LD_LIBRARY_PATH=
cmake --build build_directory_mode -j8
(cd build_directory_mode && ctest --output-on-failure)
ldd bin/dvagentd bin/dv bin/dvwebd
```

确认 `ldd` 中所有 DSCC 库来自该 SDK（第三方 WCDB/FFLib/YCrypto 可来自依赖目录）。
`directory_mode_client_contract` 通过 mock gRPC/HTTP 与临时目录验证选择器、协议和 Web
拒绝策略；`directory_mode_daemon_contract` 验证 core 模型转换、本机性、根解析与
清理路径保护。不要使用会重载内核模块、格式化磁盘或修改真实挂载的集成脚本替代它们。
这些测试不代表真实 NFS/CIFS 或已加载模块的执行验证，后者需另设可丢弃的安全环境。

先构建 DSCC-SDK：

```bash
cd /path/to/data-safebox-core
cmake -S . -B build_debug && cmake --build build_debug -j$(nproc)
```

SDK 会产出三个库：`libdscc_common` / `libdscc_core`（`dvagentd` 链接）与
`libdscc_transfer`（`dv transfer recv` 链接，见 `docs/file-transfer.md`）。
`libdscc_transfer` 需要 **libdatachannel**，SDK 默认用 CMake `FetchContent` 从 GitHub
按 tag 拉取并**静态**链进该 `.so`，因此本项目侧不新增任何运行时依赖。构建机无外网时：

```bash
# 事先在有网机器上 clone（务必带 --recurse-submodules），再指过去
cmake -S . -B build_debug -DLIBDATACHANNEL_SOURCE_DIR=/path/to/libdatachannel
# 或者干脆关掉传输模块（此时本项目无法编译，dv transfer 不可用）
cmake -S . -B build_debug -DDSCC_ENABLE_TRANSFER=OFF
```

再构建本项目（开发期可只给 `DSCC_DIR`，端点留空即可编译；需要联调时按环境注入）：

```bash
cd /path/to/datasafebox-cmd-cli
cmake -S . -B build \
  -DDSCC_DIR=/path/to/data-safebox-core \
  -DPROD_DOMAIN_MGR_SERVICE_URL=https://dsbox.example.com \
  -DPROD_DIANSHU_SSO_SERVICE_URL=https://sso.example.com \
  -DPROD_OPENBAO_SERVICE_URL=https://kms.example.com:8200 \
  -DPROD_CASDOOR_REDIRECT_URI=https://account.example.com/callback/ \
  -DPROD_CASDOOR_STATE_URL=https://example.com/cliCallback \
  -DTEST_DOMAIN_MGR_SERVICE_URL=https://test-dsbox.example.com \
  -DTEST_DIANSHU_SSO_SERVICE_URL=https://test-sso.example.com \
  -DTEST_OPENBAO_SERVICE_URL=https://kms.example.com:8100 \
  -DTEST_CASDOOR_REDIRECT_URI=https://test-account.example.com/callback/ \
  -DTEST_CASDOOR_STATE_URL=https://test.example.com/cliCallback
cmake --build build -j$(nproc)
```

构建产出两个可执行文件：瘦客户端 `bin/dv` 与守护进程 `bin/dvagentd`。`dvagentd` 运行期通过
RPATH 定位 `DSCC_DIR` 下的 `libdscc_core.so`；`dv` 不链接 SDK，仅链接 gRPC 桩，运行时需要
`dvagentd` 已在监听（见 §7）。`proto/dvagent.proto` 的 C++ 桩在构建时由 `protoc` 自动生成到
`build/proto_gen/`，无需手工维护。

## 5. 测试

```bash
cd build && ctest --output-on-failure
```

- `utils_contract`：字符串/校验工具契约
- `cli_contract_smoke`：命令解析、帮助/版本、未登录拦截（如 `instance list` 未登录退出码 3）等
  CLI 契约

## 6. 环境选择与本地数据目录

单个 `dv` 内置 test/prod 两套配置，运行时按以下优先级选择当前环境：

```
--env <test|prod>  >  DV_ENV 环境变量  >  config use 持久化默认  >  内置默认(prod)
```

```bash
dv config show          # 查看当前环境与端点
dv config use test      # 设置持久化默认环境
dv --env prod domain list   # 仅本次命令使用 prod
```

运行期数据位于 `$DV_DATA_DIR`（未设置时为 `~/.local/share/dv`），**按环境隔离**：

```
config.ini                          共享:持久化的默认环境
<env>/meta.db                       DSCC AppAssets 元数据库
<env>/session.json                  CLI 登录会话（0600）
<env>/users/<sha256(uid)>/domain.db 各用户的 DSCC 域数据库
<env>/logs/dscc-core.log            DSCC 核心日志
```

其中 `<env>` 为 `test` / `prod`。两环境数据互不干扰，可同时保持登录、随时互切。
旧的扁平布局（无环境段）在首次运行时会自动迁移到当前环境目录下。

## 7. 守护进程与运行前置

`dv` 是瘦客户端，任何业务命令都需 `dvagentd` 已在监听套接字：

```bash
systemctl status dvagent          # 由 deb 安装并 enable
# 开发期手动起守护进程（前台，需能访问 DSCC_DIR 下的 SDK 动态库）：
DV_AGENT_SOCKET=/tmp/dvagent.sock LD_LIBRARY_PATH=/path/to/data-safebox-core/build_debug/lib \
  ./bin/dvagentd
DV_AGENT_SOCKET=/tmp/dvagent.sock ./bin/dv whoami
```

- `dvagentd` 默认监听 `/run/dvagent/dvagent.sock`，`dv` 与 `dvagentd` 都读取 `DV_AGENT_SOCKET`
  覆盖；二者共享同一套会话/数据目录（见 §6），故守护进程持有登录态，`dv` 仅转发请求。
- 守护进程以 root 运行：LUKS 解锁/挂载、trammel 控制 ioctl（`/dev/trammel`）等特权操作都在
  其内执行，因此普通用户跑 `dv instance start` 等命令无需自身具备 root。
- 连接失败时 `dv` 返回一般错误并提示 `systemctl status dvagent`。

## 8. 打包（deb / rpm）

`tools/build_deb.sh`（Debian 系）与 `tools/build_rpm.sh`（EL9 系）都产出**单包双环境**
包（同时从 `tools/build_env/{prod,test}.env` 注入两套端点，产物不带环境后缀；`--env`
参数保留但忽略）。两者共用 `tools/lib/pkg_stage.sh`（cmake 构建、二进制/依赖库收集、
trammel DKMS 混淆拼装等发行版无关逻辑），只有打包元数据/维护脚本这一层各自实现。
包内容：

- `/opt/datasafebox-cmd-cli/bin/{dv,dvagentd}` 与捆绑的 SDK / 依赖动态库（`.../lib`）；
  `/usr/bin/dv` 为薄包装器。
- systemd 单元 `dvagent.service`（deb 装在 `/lib/systemd/system/`，rpm 装在
  EL 惯例的 `/usr/lib/systemd/system/`）：安装后 `enable` 并启动。
- trammel DKMS 源码（难混淆后的单文件 `trammel.c`）置于 `/usr/src/trammel-<version>/`，由
  安装后脚本经 DKMS 构建安装；`tools/lib/pkg_stage.sh` 的 `TRAMMEL_BUNDLE_SOURCES` /
  `TRAMMEL_FLATTEN_HEADERS` 是源码白名单（deb/rpm 共用同一份），**新增 trammel
  `.c`/`.h` 需同步登记**，否则打包在收集步骤报「unexpected .c files not listed for
  bundling」。

### 8.1 deb

```bash
./tools/build_deb.sh           # 产出 dist/datasafebox-cmd-cli_<version>_<arch>.deb
sudo dpkg -i ./dist/datasafebox-cmd-cli_*.deb || sudo apt-get install -f -y
```

### 8.2 rpm（仅 EL9：CentOS Stream 9 / Rocky Linux 9 / RHEL9 / AlmaLinux 9）

不支持 EL8：EL8 官方仓库与 EPEL8 都没有完整的 `grpc-devel`/`grpc-plugins`，本项目需要的
gRPC 开发包只有 EPEL9 才提供。

```bash
./tools/build_rpm.sh           # 产出 dist/datasafebox-cmd-cli-<version>-<release>.<arch>.rpm
sudo dnf install ./dist/datasafebox-cmd-cli-*.rpm
```

目标机需要先启用 EPEL（`sudo dnf install epel-release`）才能满足 `dkms` 运行期依赖，
EL9 默认仓库不带 `dkms`。构建机除 EPEL 外还需启用 CRB（CodeReady Builder，Rocky/Alma
上是 `dnf config-manager --set-enabled crb`）才能装到 `protobuf-devel`/`protobuf-compiler`
/`cryptsetup-devel`。

## 9. web 端增量部署（改完就看效果，不打包）

前提：本机已经装过包并跑着 `dvweb.service`（首次安装仍走 §8）。之后只改 `webui/` 或
`src/web/` 的话，不需要重新打包、重装或重启机器：

```bash
sudo ./tools/deploy_web.sh              # 前端 + 网关；网关二进制没变就不重启
sudo ./tools/deploy_web.sh --webui      # 只改了 webui/，只同步静态产物
sudo ./tools/deploy_web.sh --gateway    # 只改了 src/web/，只重编替换网关
sudo ./tools/deploy_web.sh --dry-run    # 先看它打算做什么
```

部署的是**当前工作区**（含未提交的改动），不碰 git。它做两件事：

- `npm run build` 后把 `webui/dist/` 同步到单元里 `--static-root` 指向的目录。静态文件由
  httplib 按请求读盘，换完立刻生效，**不需要重启网关**；浏览器侧硬刷新一次即可
  （`index.html` 不带内容哈希）。
- `cmake --build --target dvwebd` 后与线上二进制比对，**变了才**替换并重启，重启后探
  `/api/healthz`，起不来自动回滚上一版。

改到 `src/bridge`、`src/cli`、内核模块或 `dvagentd` 时本脚本不适用——那些同时编进
`dv`/`dvagentd`，只换 `dvwebd` 会造成版本分叉，请走 `tools/reinstall_dv.sh` 或重新装包。

另有 `tools/dvweb_autodeploy.sh`：给 systemd timer 用的无人值守版本，轮询
`origin/feature/dvweb` 并 `git reset --hard` 后部署，供产品经理提交即见效的场景使用。
开发期在本地反复验证请用 `deploy_web.sh`，别用它——它会覆盖工作区。
