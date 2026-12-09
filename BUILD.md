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
  （`src/control/trammel_genl.c`，可选：内核既无原生受保护多播又无已审计过滤回退时自动关闭，不影响 LSM 拦截）将拦截事件多播给守护进程。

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
  用于在安装机上构建 trammel 内核模块，另需在构建机安装 `patchelf`（将暂存 ELF 的
  RPATH/RUNPATH 改写为 `$ORIGIN:$ORIGIN/../lib`）。4.18–6.11 只是版本入口范围
  （x86_64 / ARM64，6.12 起编译即拒绝），不代表该范围内所有 vendor 内核受支持；仍须通过
  真实头文件的必需能力探测。DKMS 范围取自 `trammel_lkm/dkms.conf.in`。注意上游默认开启
  `FT_REQUIRE_PIPE_GUARD=1`，若目标内核缺少 `splice`/`vmsplice`/`tee`/`mq_notify` 的
  ftrace 保护前置（返回 `-EOPNOTSUPP` / `-ENOENT`），模块会拒绝加载并导致装包失败（除非
  显式以 `FT_REQUIRE_PIPE_GUARD=0` 重编降级）。trammel 新增 `.c`/`.h` 文件时须同步登记
  分层相对路径至 `tools/lib/pkg_stage.sh` 的 `TRAMMEL_BUNDLE_SOURCES` /
  `TRAMMEL_FLATTEN_HEADERS`，否则混淆步骤会报错中止打包

Ubuntu / Debian：

```bash
sudo apt-get update
sudo apt-get install -y \
  cmake build-essential pkg-config qtbase5-dev \
  protobuf-compiler protobuf-compiler-grpc \
  libprotobuf-dev libgrpc++-dev libnl-genl-3-dev
# 打包时另需：
sudo apt-get install -y patchelf dkms linux-headers-$(uname -r)
```

EL8 原生 RPM 构建（AlmaLinux 8.10 / GCC8 / glibc 2.28，见 §8.2）：

```bash
sudo dnf install -y epel-release dnf-plugins-core
sudo dnf config-manager --set-enabled powertools
sudo dnf install -y \
  gcc gcc-c++ make pkgconf-pkg-config qt5-qtbase-devel \
  libnl3-devel cryptsetup-devel openssl-devel libcurl-devel zlib-devel \
  python39 python39-pip rpm-build binutils patchelf cpio git
python3.9 -m pip install 'cmake==3.28.4'
# 不安装系统 protobuf/grpc 开发包；固定源码构建至独立 prefix。
export PYTHON=/usr/bin/python3.9
bash tools/build_grpc_el8.sh
source .cache/grpc-el8/env.sh
# 打包目标机另需 EPEL 中的 dkms，以及实际受支持内核的匹配头文件。
```

Debian/Ubuntu 仍使用上面的系统 gRPC/protobuf 和原 Focal SDK，未切换到 EL8 资产。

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

NFS 单挂载保护需配套的 `data-safebox-core` SDK 与支持受保护 NFS 单挂载基线
（`TRAMMEL_ABI_NFS_SINGLE_MOUNT`，ABI 8）的 trammel，同时具备状态位
`TRAMMEL_STATUS_NFS_SINGLE_MOUNT`（bit 7）和 `TRAMMEL_STATUS_NFS_MOUNT_QUERY`（bit 8）；
未导出的历史 WIP ABI 7 不足以用于 NFS，普通本地目录仍兼容目录访问控制基线
（`TRAMMEL_ABI_DIRECTORY_ACCESS`，ABI 6；CoreLib 保持 fail-closed，查询同样要求同时具备
`TRAMMEL_STATUS_DIRECTORY_ACCESS` 与 `TRAMMEL_STATUS_DIRECTORY_QUERY`）。构建 CLI 时 SDK
头文件和实际链接的 core 库均须定义 `TRAMMEL_ABI_NFS_SINGLE_MOUNT`（8）并导出
`CheckDirectoryMounts`；这是 SDK 构建下限，而非本地内核下限。
不需要后端或协议 schema 变更，
也不要在守护进程重复实现 SDK 的创建/激活前置检查。SDK 使用固定的目录 fd 调用
`TRAMMEL_IOCTL_CHECK_DIRECTORY_MOUNTS`（命令 16，`_IOW('t', 16, ...) = 0x40207410`），
32 字节请求为 `s32 directory_fd; u32 flags; u32 reserved[6];`，flags/reserved 必须为零。
此预检按内核实际 NFS 端点和完整 FSID 检查别名，不使用 `statfs.f_fsid` 近似值，不注册
保护，实际注册仍须重新验证。NFS 生命周期拦截当前仅开放已审计的 x86_64 Linux 5.4，
并非整个 DKMS 内核版本范围都支持 NFS；其他内核须拒绝该能力，普通目录仍独立工作。
DKMS 拼装必须包含 `src/guards/nfs_mount.c` / `include/guards/nfs_mount.h`，并与模块
Makefile 保持实际头文件能力探测一致。缺少 NFS 头文件或必要跟踪支持时可以不提供该
能力，但 NFS 目录实例必须拒绝创建/激活，不可降级。`tools/test_pkg_stage.py` 验证源码
白名单、混淆保留的外部宏及探测一致性；实际挂载/bind/命名空间拒绝验收需在可丢弃环境
执行。该策略只约束受保护的 NFS 存储，不是整机 NFS 全局去重；已有重复挂载应先由
管理员移除多余别名后重试，同挂载下非重叠目录仍可共存。NFS 保护准备中或生效期间，
独立 LSM 检查拒绝写入 `/proc/sys/kernel/ftrace_enabled`，包括预打开 fd 及特权/白名单
调用者，避免运行期间关闭跟踪使单挂载保护失效。模块加载前必须启用 `ftrace_enabled=1`，
并确认模块已由可信启动流程在不可信拓扑或跟踪操作之前成功加载；安装时即时加载或较晚的
ensure_loaded 不能证明早期条件，仅重启也不足以证明。加载前已获准的操作不在此机制保证范围内。
加载时未启用跟踪、观察到跟踪关闭，或者无准备中/活动 NFS 保护时对该 sysctl 的任何获准写入
（包括写入 1），都会永久关闭本次模块生命周期的 NFS 就绪。保护期间被拒绝的写入不会触发该状态；
失去就绪后需要重启并确认可信早期加载成功，普通本地目录不受影响。构建验证需覆盖实际生成的混淆模块：
完整能力、NFS API 禁用和 ftrace API 禁用三种配置；源码编译不代表运行时就绪。
正确部署配套 SDK、守护进程和 DKMS 模块后，安装新包仍不会替换驻留的自保护模块，
必须重启后再验收控制 ABI 基线（`TRAMMEL_ABI_NFS_SINGLE_MOUNT`，ABI 8）与两项 NFS 状态位，不能以打包或编译成功当作当前内核保护已生效。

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
# 开发期手动起守护进程（前台；依赖构建期嵌入的 RPATH 定位 SDK 动态库，
# 请勿传入 LD_LIBRARY_PATH / LD_PRELOAD / QT_PLUGIN_PATH / OPENSSL_* 等变量，
# 否则新版 trammel 会在 execve 阶段拒绝授予 dvagentd 控制权限）：
DV_AGENT_SOCKET=/tmp/dvagent.sock ./bin/dvagentd
DV_AGENT_SOCKET=/tmp/dvagent.sock ./bin/dv whoami
```

- `dvagentd` 默认监听 `/run/dvagent/dvagent.sock`，`dv` 与 `dvagentd` 都读取 `DV_AGENT_SOCKET`
  覆盖；二者共享同一套会话/数据目录（见 §6），故守护进程持有登录态，`dv` 仅转发请求。
- 守护进程以 root 运行：LUKS 解锁/挂载、trammel 控制 ioctl（`/dev/trammel`）等特权操作都在
  其内执行，因此普通用户跑 `dv instance start` 等命令无需自身具备 root。
- 连接失败时 `dv` 返回一般错误并提示 `systemctl status dvagent`。

## 8. 打包（deb / rpm）

`tools/build_deb.sh`（Debian 系）与 `tools/build_rpm.sh`（EL8 构建、面向 EL8/EL9 用户态）都产出**单包双环境**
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
  `TRAMMEL_FLATTEN_HEADERS` 是分层相对路径白名单（如 `src/core/setup.c`、
  `include/uapi/trammel_dev.h`，deb/rpm 共用同一份；`ci/` 与 `test/` 不参与打包），
  **新增 trammel `.c`/`.h` 需同步登记**，否则打包在收集步骤报「unexpected .c files not
  listed for bundling」。

### 8.1 deb

```bash
./tools/build_deb.sh           # 产出 dist/datasafebox-cmd-cli_<version>_<arch>.deb
sudo dpkg -i ./dist/datasafebox-cmd-cli_*.deb || sudo apt-get install -f -y
```

### 8.2 rpm（EL8 原生基线，同一 `.el8` 产物用于 EL8/EL9 用户态）

先由 core 的新增 EL8 SDK job 从源码构建依赖并生成
`dscc-sdk-[version-]linux-el8-{x64,arm64}.zip`。RPM workflow 只下载
`dscc-sdk-linux-el8-${ARCH}.zip`，缺少资产直接失败，绝不使用 Focal 的 `linux-*` zip。
因此上线顺序是 **core 先产出 EL8 SDK，CLI 再消费**；原 Focal/DEB 发布契约不变。

`tools/grpc_el8.lock.json` 固定 gRPC v1.51.3 和 protobuf 3.21.6 的完整 commit/gitlink。
`tools/build_grpc_el8.sh` 在原生 GCC8/glibc 2.28 下构建同源的共享库、`protoc` 与
`grpc_cpp_plugin`。RPM 验收须在与产物架构一致的 AlmaLinux 8.10 原生 x86_64/aarch64 环境，
使用 GCC8/G++8（非交叉编译）、CMake 3.28.4 和 Python 3.9；workflow 固定 PyYAML 6.0.2，
并安装到隔离模式可见的 `/usr` 前缀后显式导入验证，用于不可跳过的 YAML 契约测试。模块依赖使用锁定子模块，OpenSSL 使用 EL8 1.1 provider；构建选项含
PIC、模块安装和统一 `lib`。缓存按架构、工具链/原生包版本、源码 lock、脚本/审计器及选项
隔离，命中仍审计并编译一个实际 pkg-config/find_program 消费样例。失败的半成品不会被
自动删除或当成缓存复用；可选择新的 `GRPC_EL8_CACHE_DIR` 重试。

```bash
export PYTHON=/usr/bin/python3.9       # 必须 >=3.8；EL8 默认 python3 可能太旧
python3.9 -m pip install 'cmake==3.28.4'
python3.9 -m pip install --ignore-installed --prefix=/usr 'PyYAML==6.0.2'
python3.9 -I -c 'import yaml'
bash tools/build_grpc_el8.sh
source .cache/grpc-el8/env.sh         # 或 GRPC_EL8_ENV_FILE 指定的文件
# PATH/PKG_CONFIG_PATH/CMAKE_PREFIX_PATH 指向同一 prefix，禁止混用旧系统 protobuf
python3.9 -I tools/test_elf_abi.py
TRAMMEL_TEST_SOURCE_DIR=/path/to/trammel_lkm python3.9 -I tools/test_pkg_stage.py
./tools/build_rpm.sh --dscc-dir /path/to/el8-sdk --trammel-dir /path/to/trammel_lkm
# dist/datasafebox-cmd-cli-<version>-<release>.el8.<arch>.rpm
```

`build_rpm.sh` 在构建后、拆分调试符号和暂存之前，会对它新建的临时 `${BUILD_DIR}` 执行
`ctest --output-on-failure --no-tests=error`；失败测试或零个已发现测试都会中止打包，构建退出时再清理该目录。

打包前与 RPM 解包后均用 `tools/check_elf_abi.py` 扫描完整 ELF 树（包括 `dv`、
`dvagentd`、`dvwebd` 和所有私有库），上限是 GLIBC 2.28、GLIBCXX 3.4.25、CXXABI 1.3.11、
GCC 7.0.0。检查 UND **和 VERNEED**（不将版本定义误判为需求），允许精确的
`CXXABI_FLOAT128`/`CXXABI_TM_1`，拒绝 RELR、错误 ELF 头/架构、空 dynsym、readelf
失败、逃逸 symlink/RPATH 及装载不可达/缺失的传递依赖。deb 与 rpm 均在暂存副本上通过 `patchelf`（`rewrite_staged_elf_rpaths`）将构建树绝对
RPATH/RUNPATH 改写为 `$ORIGIN:$ORIGIN/../lib`（覆盖二进制与全部捆绑 `.so`），区分
RPATH 继承与 RUNPATH 不继承。`dvagent.service` 不再设置 `LD_LIBRARY_PATH`（避免触发
`trammel_lkm` 对 DVAgent 的 `execve` 环境变量黑名单拒绝），`dv` 包装器与 `dvweb.service`
仍保留原有设置；收集依赖与包内自检均使用 `env -u LD_LIBRARY_PATH ldd`。

glibc/libstdc++/libgcc 不随包捆绑。`AutoReqProv: no` 只避免把私有 SONAME 误写成系统依赖；
审计器另外生成实际基础运行库及版本符号的 RPM Requires，并验证最终 RPM 没有丢失这些
约束。发布代码校验 checksum 后将**同一 `.el8` 文件**复制到 el8/el9 两棵仓库并分别生成
索引；这不是在 EL9 重新构建另一个包。

目标机需要 EPEL 中的 `dkms` 和匹配的、具备必需能力的内核头文件。用户态 EL8 基线
**不意味着默认 EL8 4.18 或原始 Anolis `5.10.134-18.an8` 内核受支持**；缺组播权限或
compat ioctl 等能力继续安全拒绝，vendor backport 按真实头文件编译探测。

本轮 Windows 仅用于源码阅读、修改与同步；所有编译、Python/Bash 检查及 workflow 契约测试
均在远端 Linux 环境执行，真实 cc/make/readelf 用例实际运行而非跳过。原生 EL8 x86_64
（GCC 8.5 / glibc 2.28）构建的 10 项 CTest 通过，最终 RPM 的 118 个 ELF ABI/loader audit
通过；同一 RPM 在隔离 EL8（glibc 2.28）与 EL9（glibc 2.34）rootfs 解包后，`dv`、
`dvagentd`、`dvwebd` 的 `ldd` 均无缺失，`dv --help` 直接及 `/usr/bin/dv` 入口均通过。
此项验收未安装 RPM 或执行 scriptlets；ARM64、Anolis 目标机的内核模块加载及安全域
端到端运行仍未验收，不能由用户态加载验证替代。打包后的内核源码另已在 Ubuntu 5.4
头文件上通过 Kbuild/modpost，但这不等于在 Anolis 目标内核上完成安装和模块运行验收。

```bash
python3.9 -I tools/test_elf_abi.py
TRAMMEL_TEST_SOURCE_DIR=/path/to/trammel_lkm python3.9 -I tools/test_pkg_stage.py
```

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
