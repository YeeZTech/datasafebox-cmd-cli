# 数据安全柜命令行工具（dv）使用说明

本文档只描述当前仓库中的实际实现。

- CLI 真值来源：`src/cli/*.cpp` 与当前帮助输出（`src/cli/sdk_facade.*` 为 gRPC 客户端适配层）
- 守护进程真值来源：`src/daemon/*.cpp`、`src/bridge/*.cpp`（DSCC-SDK 适配层）
- IPC 契约真值来源：`proto/dvagent.proto`（`dv` ↔ `dvagentd` gRPC 服务）
- 构建真值来源：`CMakeLists.txt`
- C++ 代码风格真值来源：`.clang-format`、`.clang-tidy`、`tools/format_cpp.sh`、`tools/lint_cpp.sh`

相关文档：

- 构建见 [`BUILD.md`](BUILD.md)
- C++ 风格与本地检查见 [`STYLE.md`](STYLE.md)

## 0. 架构

本项目是数据安全柜的命令行客户端，拆分为**瘦客户端 `dv` + 常驻守护进程 `dvagentd` + trammel
内核模块**三部分：

```
┌─────────────────────────────┐
│ dv  (瘦客户端) src/cli/      │  命令解析、表格/详情输出、交互确认
│  └ sdk_facade               │  gRPC 客户端（不链接 CoreLib）
└──────────────┬──────────────┘
        gRPC（Unix 套接字 /run/dvagent/dvagent.sock）
┌──────────────┴──────────────┐
│ dvagentd (常驻 root 守护进程) │  src/daemon/ + src/bridge/
│  ├ DvAgent gRPC 服务         │  proto/dvagent.proto
│  ├ dscc_bridge: 同步等待 SDK │  backend_client: 登录/用户搜索/欠费
│  ├ DSCC-SDK (CoreLib)        │  安全域/审核/消息核心逻辑、本地缓存库、
│  │  libdscc_core/common      │  数据同步、OpenBao 密钥、文件加密、LUKS
│  └ KernelChannel (libnl)     │  订阅 trammel netlink「events」组
└──────────────┬──────────────┘
        generic-netlink（events 多播组）
┌──────────────┴──────────────┐
│ trammel 内核模块 trammel_lkm/ │  LSM 式访问拦截 + 事件上报
└─────────────────────────────┘
```

`dv` 仅把命令翻译成 gRPC 请求发给 `dvagentd`，自身不持有业务逻辑，**运行前需 `dvagentd`
已在监听**（`systemctl status dvagent`；连接失败时 `dv` 报一般错误并给出提示）。守护进程以
root 常驻，LUKS 解锁/挂载、trammel ioctl 等特权操作都在其内执行。

守护进程处理每个业务请求时：加载会话 → 初始化 SDK 用户资产 → 主动触发一轮数据同步
（`UserAssets::SyncData`，超时则使用本地缓存并提示）→ 读取/提交操作 → 返回结果。`dv` 与
`dvagentd` 共享同一会话/数据目录，故守护进程持有登录态。

### 0.1 什么该写在这里，什么该写进核心库

CoreLib 由本项目、数据安全柜（`DataSafeboxClientQT`）、Web 前端三方共用。**新增功能前
先按 CoreLib 仓库的 `docs/ownership.md` 判定归属**：产品行为（校验规则、加密产物命名、日期
语义、磁盘可用性、状态语义）和一切持久状态归核心库；进程形态（gRPC/HTTP 路由、socket、
systemd、cookie）与呈现（表格、JSON、终端交互）归这里。

"放在守护进程里最省事"永远成立——它有 root、有 CoreLib 句柄、有 Qt 事件循环——所以它
不是判据。判据是：换一个客户端要做同一件事时，是复用还是重写。

## 1. 命令结构

```bash
dv <子命令组> <操作> [参数] [选项]
```

`dv` 是瘦客户端，绝大多数命令都会转发给常驻守护进程 `dvagentd` 执行（见「0. 架构」；例外是
`transfer recv`，它在本进程内直连对端）。共 6 个公开子命令组（`auth` / `domain` / `instance` /
`audit` / `message` / `transfer`），外加实时事件流 `events` 与
隐藏的环境配置组 `config`。

> **定位约定**：除 `create`（安全域/实例创建）外，安全域一律按**安全域编号** `DOM_xxx` 定位、
> 实例一律按**实例编号** `INS_xxx` 定位，编号分别见 `dv domain list` / `dv instance list`。名称
> 可能重复，故不再支持按名称或公钥定位。审核申请按**申请编号** `APPLY_xxx`（导出还需**文件编号**
> `FILE_xxx`）定位，消息按**消息编号** `MSG_xxx` 定位。

### 1.1 `dv auth` — 用户认证

`dv auth` 不要求预先登录；其余子命令组执行前都会校验登录态。

| 操作 | 说明 | 参数 |
| --- | --- | --- |
| `login` | 用户登录 | 无。输出三方（Casdoor）登录链接，浏览器完成后在命令行粘贴授权码；已登录则直接返回当前用户 |
| `logout` | 用户登出 | 无。清空当前环境会话，并清除本地缓存的 token / refresh token |
| `whoami` | 查看当前登录用户 | 无。输出认证用户名与认证用户 ID |

### 1.2 `dv domain` — 安全域管理

除 `create` 外均按安全域编号 `DOM_xxx` 定位。标 ✎ 的操作仅安全域创建者可执行。

| 操作 | 说明 | 主要参数 |
| --- | --- | --- |
| `create` | 创建安全域 | `-n, --name`（2~32 字符，中/英/数字/`_`/`-`，必填）、`--payer 创建者\|使用者`（必填）、`--desc`（≤500）、`--users u1,u2` |
| `list` | 查看安全域列表 | `--status running\|closed`、`--archived`（查看已归档）、`--format table\|json`。列出「我创建的」与「共享给我的」安全域 |
| `show` | 查看安全域详情 | `--section info\|users\|instances\|whitelist\|exports\|all`（默认 all）。非创建者被强制限为 `info` 视图 |
| `update` ✎ | 更新安全域描述 | `--desc`/`--description`（必填，≤500）。已关闭的安全域不可更新 |
| `close` ✎ | 关闭安全域 | `--force`（跳过确认）。关闭后实例停止、加密文件无法继续访问 |
| `delete` ✎ | 删除安全域 | `--force`（跳过确认） |
| `archive` | 归档安全域 | 无。不改变状态，仅从默认列表移入归档视图 |
| `unarchive` | 恢复已归档安全域 | 无 |
| `add-user` ✎ | 添加可见用户 | `-u, --user <用户账号>`（必填）。已关闭的安全域不可添加 |
| `remove-user` ✎ | 移除可见用户 | `-u, --user <用户账号>`（必填） |
| `encrypt` | 加密文件至安全域 | `-f, --file`（必填）、`-o, --output`（默认源文件目录，文件名追加 `.sealed`）。安全域需处于运行中 |

### 1.3 `dv instance` — 安全域实例管理

除 `create` 外均按实例编号 `INS_xxx` 定位。创建时必须且只能指定 `--disk` 或 `--path`；
解锁、挂载、内核注册等特权操作由 root 守护进程执行。Web 只支持创建加密磁盘实例。

| 操作 | 说明 | 主要参数 |
| --- | --- | --- |
| `create` | 创建安全域实例 | `-d, --domain <DOM_xxx>`（必填）、`-n, --name`（必填）、`--disk <块设备>`（LUKS，需未挂载/未占用）或 `--path <现有绝对目录>`（无加密，仅本机访问控制），二选一、`--whitelist <主程序路径>`、`--expire-date <日期>`（不填默认 60 天并交互确认）、`--force`（跳过确认）。典枢安全域实例由后端自动授权并自动启动，命令会同步等待至运行中 |
| `list` | 查看实例列表 | `-d, --domain`、`--status pending\|authorized\|rejected\|running`、`--format table\|json`。默认仅展示当前账号创建的实例 |
| `show` | 查看实例详情 | `--section info\|whitelist\|exports\|all`（默认 all）。非 `info` 视图会把已授权申请自动提交到内核 |
| `start` | 启动安全域实例 | `--force`（跳过确认）。仅创建者可启动「已授权」实例或幂等恢复运行中实例；磁盘模式解锁 LUKS 并挂载到 `/mnt/<实例编号>`，目录模式只启用配置根的本机访问控制 |
| `delete` | 删除安全域实例 | `--force`（跳过确认）。磁盘模式运行中实例会卸载并格式化加密盘，数据不可恢复；目录模式仅释放本机访问控制与绑定，保留原目录、挂载及数据（原挂载缺失时仍可删除绑定） |
| `add-whitelist` | 添加应用白名单 | `-p, --path`（自动解析动态依赖）、`--expire-date <日期>`（不填为永久）、`--reason`（≤500）；或用 `-- <程序> [参数...]` 按整条命令行授权，配 `--allow-extra-args` / `--arg-file <下标>` / `--no-arg-file <下标>`。实例需运行中，提交后需审核 |
| `remove-whitelist` | 移除应用白名单 | `-p, --path <路径或名称>`（必填）。同一程序有多条按命令行授权的白名单时，用 `-- <程序> [参数...]` 指明移除哪条。同步移除内核白名单，需实例运行中 |
| `import` | 导入文件到实例 | `-f, --file`（必填）。`.sealed` 文件用安全域私钥自动解密后写入实例根目录；实例需运行中 |
| `resolve` | 解析路径所属实例 | `<路径> [--format json]`。需登录，按当前账号的本机配置根解析（包括目录根）；供典枢客户端做导入前校验，运行中且本机保护已启用才返回成功 |
| `export` | 提交文件导出申请 | `-f, --files <路径,路径...>`（必填，逗号分隔）、`--reason`（≤500）。文件规范化后须位于实例根目录内（拒绝树外软链接），提交后需创建者审核；**导出申请没有期限，审核通过后永久有效**。审核通过后，该文件被登记到内核导出白名单，即可自行用 `cp`/`mv` 导出；申请后不要再改动文件（内容须与申请时一致），导出进行中该文件不能被写入 |
| `monitor` | 实时监控实例运行态 | 无。订阅运行态流，实时打印状态与最近一次内核事件（Ctrl-C 退出） |

**目录模式（`--path`）**：路径必须是守护进程文件系统命名空间内已存在的绝对目录，
允许非空目录、普通目录和已挂载的外置/NFS/CIFS 目录；软链接会规范化为真实根。
不允许 `/`、相对路径、不存在的目录、空值，且即使一项显式为空也不能同时传 `--disk` 与
`--path`。不会自动 mkdir、挂载、格式化或更改目录所有权。未知存储模式及模式/字段不匹配
会被拒绝，不会自动退回磁盘模式或旧路径 ioctl。

目录模式仅提供**本机 trammel 访问控制**，**没有 LUKS/静态加密**，不等同于加密分区。
它不控制 NAS 服务器、其他机器/客户端、启用前已存在的树外硬链接、底层裸设备访问，
也不提供一致性启用快照；非 NFS 存储的既有挂载别名不在下面的 NFS 单挂载检查范围内。
应用白名单、导出审核、期限与本机边界限制仍然生效。
创建前会显示较弱安全性警告并要求确认（`--force` 可显式跳过；非交互时必须给出）。
普通目录需要支持目录访问控制基线（`TRAMMEL_ABI_DIRECTORY_ACCESS`，ABI 6）且同时具备
`TRAMMEL_STATUS_DIRECTORY_ACCESS`（bit 5）与 `TRAMMEL_STATUS_DIRECTORY_QUERY`（bit 6）
能力的 trammel（目录查询同样保持 fail-closed，要求两位同时置位）；仅支持裸设备门禁基线
（`TRAMMEL_ABI_RAW_DM_GATE`，ABI 5）的模块仍可用于磁盘实例，但不能激活目录实例。**NFS
目录额外要求受保护 NFS 单挂载基线（`TRAMMEL_ABI_NFS_SINGLE_MOUNT`，ABI 8），以及
`TRAMMEL_STATUS_NFS_SINGLE_MOUNT`（bit 7）和 `TRAMMEL_STATUS_NFS_MOUNT_QUERY`（bit 8）
两项能力**；历史 WIP ABI 7 不满足该要求。
旧模块或缺少必要 NFS/跟踪支持时，创建/启动会拒绝，不会降级为仅路径保护。
SDK 通过固定的目录 fd 调用内核挂载预检，以实际 NFS 服务端端点及完整 FSID 判断存储身份，
不以用户态 `statfs.f_fsid` 代替；注册时还会再次验证，预检本身不创建保护。
当前 NFS 严格保护仅对已审计的 x86_64 Linux 5.4 接口组合开放；其他内核不承诺支持，
缺少能力时仅拒绝 NFS 目录实例，不影响普通本地目录。

**受保护 NFS 存储单挂载**：只约束正在作为安全域目录实例使用的 NFS 存储，不是整机
所有 NFS 的全局去重策略。同一 NFS 存储只能保留一个挂载点；同一个挂载点下可以配置
多个互不重叠的安全域目录。创建或启动前若已有重复挂载或 bind 别名，会直接失败；
请先由管理员移除多余别名、保留实例使用的挂载点，再重试。保护期间内核拒绝该存储的
第二次挂载、bind 别名及 `nosharecache` 独立超级块绕过。持有活动保护的挂载命名空间
不能克隆出新的挂载命名空间；此限制不扩展到无关命名空间。NFS 保护准备中或生效期间，
独立的 LSM 检查会拒绝写入 `/proc/sys/kernel/ftrace_enabled`（包括预先打开的 fd、
白名单应用和守护进程），防止关闭必要的跟踪；这不是无关 NFS 挂载的全局去重策略。
必须在模块加载之前将 `ftrace_enabled` 设为 1，并在启动早期、不可信的拓扑或跟踪操作
之前确认模块已由可信启动流程成功加载。安装时即时加载或较晚的 ensure_loaded 不能证明
该早期启动条件；仅重启也不能替代确认。模块加载时跟踪未启用，或者无活动/准备中 NFS 保护时对该 sysctl 的任何
获准写入（即使写入 1），都会在本次模块生命周期永久关闭 NFS 就绪；观察到跟踪关闭
也会如此。活动/准备期间被拒绝的写入不会触发该状态。失去就绪后需要重启并确认可信早期加载成功；
普通本地目录不受影响。加载前已获准的拓扑/跟踪操作不在该机制保证范围内。
该规则不控制其他主机，也不要求后端服务修改；需同步更新本机 SDK 与 trammel。
正确部署配套的新 SDK、守护进程和 DKMS 模块后，升级安装仍不会替换驻留的旧模块，
**必须重启机器并重新验收状态能力后，新内核保护才可视为生效**。

目录实例不会成为自有 mapper 挂载：RPC/JSON 的 `mounted` 始终为 false，不能据此判断
访问控制未启用。`access_active`/Web `accessActive` 表示当前启动周期的本机保护，
`directory_available`/`directoryAvailable` 表示本地绑定及原目录/挂载身份有效；`mount_point`
是实际配置根。`show` 显示存储类型与状态；`list --format json` 和 `resolve --format json`
附带 `storage_mode`、`directory_path`、`access_active`、`directory_available`。
Web 可显示目录实例类型、状态和限制，但创建 API 即使同时给出合法磁盘参数，也拒绝
`path`/`directoryPath`/`directory_path`、目录模式和未知模式，不提供目录选择器。

**实例挂载目录里能做什么**：`ls`、`stat`、`find`、`du` 等查看文件名、大小、时间等元数据的
操作照常可用；受保护的是文件**内容**——普通进程读了实例里的文件，就不能再往实例外写（包括
终端），所以 `cat`、`cp`、`mv` 实例文件到外面会被拒。只有审核通过的导出文件可以自行 `cp`/`mv`
出来，或由白名单里的应用处理。

**授权期限（`--expire-date`）**：填一个绝对日期，支持 `2026-07-30` 与 `2026/07/30` 两种写法，
表示该日 **23:59:59（UTC+8）** 前有效；格式不正确或早于今天会直接报错。

> 日期一律按 **UTC+8** 解释与展示，**与本机时区无关**——后端以 GMT+8 存储，若跟随本机时区，
> 同一条命令在 UTC 主机上会把截止时刻整体推后 8 小时（落到次日早上），同一份运维脚本在不同
> 机器上会得到不同的授权期限。展示时会带 `(UTC+8)` 后缀，便于核对。

**细粒度应用白名单（`--` 之后的命令行）**：只按可执行文件路径授权，对解释器来说不成其为身份——
批了 `/usr/bin/python3` 就等于批了它能跑的任何脚本。`--` 之后给出完整命令行即把授权收紧到这一条；
其中凡是绝对路径且确实存在的参数，内容也会一并按哈希锁定，换个脚本就不再命中。
命令行本身会作为一条申请文件交给审核人签名背书，本地改写 argv 不会放宽授权、只会让它拒绝下发。
设计与约束见 [docs/fine-grained-whitelist-design.md](docs/fine-grained-whitelist-design.md)。

- `dv instance add-whitelist`：不填为永久。
- `dv instance create`：不填则默认**当前时间往后 60 天**，并进入交互界面告知期限、要求确认；
  `--force` 可跳过确认直接采用默认值。非交互环境（脚本/管道）下必须显式给出 `--expire-date`
  或 `--force`，否则报错——不会替你默默接受一个没看到的期限。
  该日期**同时**作为实例与随附应用白名单的期限（后端以同一个字段记录两者）。
- `dv instance export`：**没有期限**，审核通过后永久有效；传 `--ttl`/`--expire-date` 会报错。

到期与否由服务端时钟裁决 —— 客户端每次把白名单下发内核前都向后端现取剩余时间，改本机时间
或重启都不会延长；后端不可达时拒绝下发（fail-closed），不会退回永久。`dv instance list` /
`show` 与 `dv audit whitelist-detail` 可查看"授权期限"/"有效期至"。

### 1.4 `dv audit` — 审核管理

均需安全域创建者身份。审核动作统一用 `--action approve|reject`，`reject` 可带 `--reason`。

| 操作 | 说明 | 主要参数 |
| --- | --- | --- |
| `list` | 查看待审核列表 | `--type instance\|whitelist\|export\|all`（默认 all）、`--domain <DOM_xxx>` |
| `instance` | 审核实例化申请 | `<实例编号> --action`。实例需处于「待审核」，已关闭安全域不可再审核 |
| `instance-detail` | 查看实例化申请详情 | `<实例编号>` |
| `whitelist` | 审核应用白名单申请 | `<申请编号 APPLY_xxx> --action` |
| `whitelist-detail` | 查看白名单申请详情 | `<申请编号 APPLY_xxx>` |
| `export` | 审核导出申请 | `<申请编号 APPLY_xxx> --file-code <FILE_xxx> --action`。粒度为单个文件项，approve 时用安全域私钥生成 `approveSign` |
| `export-detail` | 查看导出申请详情 | `<申请编号 APPLY_xxx> --file-code <FILE_xxx>` |

### 1.5 `dv message` — 消息中心

| 操作 | 说明 | 主要参数 |
| --- | --- | --- |
| `list` | 查看消息列表 | `--filter all\|unread`、`--page`（默认 1）、`--size`（默认 10）、`--format`。当前页已授权的白名单/导出消息会自动提交到内核 |
| `show` | 查看消息详情 | `<消息编号 MSG_xxx>`。查看后若原为未读会自动标记为已读 |
| `read` | 标记消息为已读 | `<消息编号 MSG_xxx>` |
| `read-all` | 标记所有消息为已读 | 无 |
| `delete` | 删除消息 | `<消息编号 MSG_xxx> --force`（跳过确认） |

### 1.6 `dv transfer` — 加密文件点对点接收

| 操作 | 说明 | 参数 |
| --- | --- | --- |
| `recv` | 凭取件码接收加密文件 | `<6 位取件码>`、`-o, --output <目录>`（默认当前目录）、`--import <INS_xxx>`（取回后直接导入实例） |

发送端是数据安全柜或 Web 端（安全域详情 →「发送加密文件」），它生成一个 6 位取件码；
取件码 **1 小时内有效且仅可使用一次**。文件内容走 WebRTC DataChannel **点对点直传，不经过
服务器**，服务器只做房间管理与 SDP/ICE 中继（详见 [`docs/file-transfer.md`](docs/file-transfer.md)）。

取件在 `dv` 进程内完成、**不经过 dvagentd** —— 落盘文件因此属于调用用户，而不是以 root 运行的
守护进程；只有 `--import` 那一步才会调 dvagentd。同名文件不会被覆盖，自动追加 `(1)`、`(2)`
后缀；传输失败不会留下半截 `.part`。收尾时会向守护进程回填一条本机传输流水（见「5. 本地数据」），
未登录时该回填被忽略，不影响取件本身。

Web 端「文件传输」页的「凭码接收」是等价入口，不必再开终端。区别只在由谁落盘：那条路由
dvagentd 代收（文件属 root，与 Web 端的加密/导入产物一致），且与发送端共用同一套后台传输
——关页面不中断，中止只能显式取消。详见 [`docs/file-transfer.md`](docs/file-transfer.md)。

双方都处于对称 NAT 之后时，没有 TURN 打不通——这是唯一的硬性网络前提。

### 1.7 `dv events` — 实时内核拦截事件流

```bash
dv events [--domain <域ID>]
```

订阅守护进程转发的内核 LSM 拦截事件（域内读写/数据外泄/网络/IPC/ptrace 被拒等），实时打印
（Ctrl-C 退出）。即使绕过 `dv`、直接用原生命令访问域数据被拦截，也会在此显示。`--domain` 取
**数值型域 ID**（不是 `DOM_xxx` 编号），省略则显示全部域。

### 1.8 `dv config` — 环境配置（隐藏 / 进阶）

单个 `dv` 内置 `test` / `prod` 两套环境，可运行时切换（详见「5. 本地数据」）。该组不在根帮助中展示。

| 操作 | 说明 |
| --- | --- |
| `show` | 查看当前环境与服务端点 |
| `use <test\|prod>` | 设置持久化默认环境 |

## 2. 全局选项

全局选项可出现在子命令组之前或之后，对所有命令生效：

| 选项 | 说明 |
| --- | --- |
| `-h, --help` | 显示帮助信息。`dv --help` → `dv <组> --help` → `dv <组> <操作> --help` 逐级细化 |
| `-v, --version` | 显示版本信息 |
| `--format <table\|json>` | 输出格式，默认 `table`；主要影响 `list` / `show` 等列表与详情输出 |
| `--env <test\|prod>` | 本次命令使用的环境，覆盖持久化默认（亦可用 `DV_ENV` 环境变量）。隐藏选项，不在根帮助中展示 |
| `--force` | 跳过确认提示。非通用选项，仅在危险动作中生效：`domain close`、`domain delete`、`instance start`、`instance delete`、`message delete` |

补充说明：

- 根帮助（`dv --help`）仅展示 `-h`、`-v`、`--format` 三项；`--env` 为隐藏全局选项，`--force`
  归属具体动作。
- `--format json` 除改变展示形式外，`domain list` 与 `instance list` 还会附带机器消费字段
  （`域类型`、`所属安全域编号`、`状态码`、`挂载点`）；`instance resolve --format json` 会在
  stdout 最后一行输出单行 JSON（字段含义见「4. 退出码约定」）。
- 环境选择优先级：`--env` > `DV_ENV` > `dv config use` 持久化默认 > 内置默认（`prod`）。
- `--no-color`、`-q/--quiet`、`--debug` 当前未实现，传入会被忽略（历史遗留，勿依赖）。

## 3. 典型流程

以下是一条从登录到日常运维的端到端流程；`DOM_xxx` / `INS_xxx` / `APPLY_xxx` 等编号均取自
对应的 `list` 输出。

```bash
# ── 登录 ──────────────────────────────────────────────
dv auth login                 # 输出三方登录链接，浏览器完成后粘贴授权码

# ── 安全域：创建者视角 ───────────────────────────────
dv domain create -n "研发数据域" --payer 创建者 --desc "研发敏感数据" --users alice,bob
dv domain list                # 列出「我创建的」+「共享给我的」，取 DOM_xxx 编号
dv domain list --archived     # 查看已归档安全域
dv domain show DOM_xxx --section users        # 查看可见用户
dv domain update DOM_xxx --desc "新的描述"
dv domain add-user DOM_xxx -u carol           # 追加可见用户
dv domain encrypt DOM_xxx -f /data/report.xlsx -o /tmp/out   # 生成 report.xlsx.sealed
dv domain archive DOM_xxx     # 归档（仅移出默认列表，不改变状态）

# ── 安全域实例：创建者视角 ───────────────────────────
# 磁盘模式：--disk 必须是未挂载/未占用的块设备，与 --path 互斥
dv instance create -d DOM_xxx -n "开发实例1" --disk /dev/sdb1 --whitelist /usr/bin/python3 \
    --expire-date 2026-07-30   # 不填 --expire-date 则默认 60 天并要求交互确认
# 目录模式：/srv/existing-data 必须事先存在，可非空；不会创建/挂载/加密
dv instance create -d DOM_xxx -n "现有目录" --path /srv/existing-data --force
dv instance list              # 取 INS_xxx 编号；默认仅当前账号创建的实例
dv instance start INS_xxx     # 仅「已授权」可启动：解锁并挂载加密盘到 /mnt/<实例编号>
dv instance add-whitelist INS_xxx -p /usr/bin/head --expire-date 2026-07-30   # 限期白名单：该日 23:59:59 失效
# 细粒度：只授权这一条命令行，/opt/infer.py 的内容也一并按哈希锁定
dv instance add-whitelist INS_xxx -- /usr/bin/python3 /opt/infer.py --batch 8
dv instance add-whitelist INS_xxx --allow-extra-args -- /usr/bin/python3 /opt/infer.py  # 允许追加运行参数
dv instance add-whitelist INS_xxx -- /usr/bin/java -jar /opt/app.jar         # 与解释器无关，java 同理
dv instance import INS_xxx -f /data/report.xlsx.sealed     # .sealed 自动解密后导入
dv instance export INS_xxx -f "/mnt/INS_xxx/result.csv" --reason "结果汇报"  # 需审核
cp /mnt/INS_xxx/result.csv ~/                 # 审核通过后自行导出（mv 同理）
dv instance show INS_xxx --section exports    # 查看导出申请，并自动提交已授权项到内核
dv instance monitor INS_xxx   # 实时运行态与最近一次内核事件（Ctrl-C 退出）
dv instance delete INS_xxx    # 磁盘模式运行中实例会卸载并格式化加密盘，数据不可恢复；目录模式仅释放本机访问控制与绑定，保留原目录、挂载及数据（原挂载缺失时仍可删除绑定）

# resolve 供典枢客户端等做导入前校验（所有路径均需登录，按配置根解析）
dv instance resolve /mnt/INS_xxx --format json

# ── 审核：安全域创建者视角 ───────────────────────────
dv audit list                                 # 待审核：实例化 / 白名单 / 导出
dv audit instance INS_xxx --action approve
dv audit whitelist APPLY_xxx --action reject --reason "不符合规范"
dv audit export APPLY_xxx --file-code FILE_xxx --action approve   # 单文件粒度

# ── 消息中心：申请人视角 ─────────────────────────────
dv message list --filter unread   # 已授权的白名单/导出消息会自动提交到内核
dv message read-all

# ── 实时内核拦截事件（运维排查，可选） ──────────────
dv events                     # 全部域
dv events --domain <域ID>     # 仅某数值型域 ID

# ── 环境切换（进阶） ─────────────────────────────────
dv config show
dv config use test            # 之后命令默认走 test 环境
```

## 4. 退出码约定

- `0` 成功
- `1` 一般错误（后端/SDK 操作失败、未知命令组）
- `2` 参数错误或未知操作
- `3` 未登录
- `4` 权限不足（非安全域创建者）
- `5` 目标不存在（安全域/实例/申请/消息）
- `6` 名称已被占用（domain create）
- `7` 状态不允许（已关闭/已审核等；`instance resolve` 中表示实例未运行）
- `8` 安全域类型不符（`instance resolve`：路径实例属于用户安全域而非典枢安全域）

`instance resolve <路径> --format json` 的 stdout 最后一行为单行 JSON，
`reason` 取值：`ok` / `not_instance_path`（退出码 5，不属于当前账号的配置根；所有路径均需登录）/
`unknown_instance_mount`（退出码 5，形似实例挂载点但本地无记录）/
`instance_not_running` / `instance_not_mounted` / `instance_access_inactive` /
`instance_not_on_this_machine`（退出码 7）/ `not_dianshu_domain`（退出码 8）。
`domain list` 与 `instance list` 的 `--format json` 额外附带机器消费字段
（`域类型`、`所属安全域编号`、`状态码`、`挂载点`），表格输出不变。

## 5. 本地数据

运行期数据位于 `$DV_DATA_DIR`（未设置时为 `~/.local/share/dv`），并**按环境隔离**：
共享的 `config.ini` 保存持久化默认环境，其余数据落在 `<env>/` 子目录下（`<env>` 为
`test` / `prod`）。其中 `<env>/session.json` 保存该环境的登录会话（属主读写），业务数据
缓存在 DSCC-SDK 管理的 `<env>/users/<sha256(uid)>/domain.db` 加密库中，凭证经 OpenBao
解析。两环境互不干扰，可同时保持登录。

`<env>/records.db` 是守护进程维护的**本地操作流水**（SQLite，属主读写）：加密文件与
文件传输各一张表，按登录用户隔离。它与 `domain.db` 是两回事——后者是服务端同步态，
由 DSCC-SDK 管理 schema 与加密凭据；流水纯属本机记录，不上行、不参与同步，删掉只会
丢失历史列表，不影响任何业务数据。Web 端的「加密记录」「传输记录」读的就是它。

环境选择优先级：`--env` > `DV_ENV` > `dv config use` 持久化默认 > 内置默认（prod）。

> 守护进程 `dvagentd` 由 systemd 以 root 启动，单元里显式设置了 `HOME=/root`，使其与
> 交互式 `dv` 共享同一数据根（`/root/.local/share/dv`）。若该变量丢失，`dvagentd` 会退化
> 到 `/.local/share/dv` 并读不到 `config.ini`、恒按 `prod` 运行，表现为 `dv` 已 `config use
> test` 但 `domain list` 为空。

## 6. 日志与故障排查

- **守护进程日志（启动、内核事件、错误）**：`journalctl -u dvagent`
  —— 注意 systemd 单元名是 **`dvagent`**（不是 `dvagentd`）。启动时会打印一行
  `dvagentd 数据路径: env=… base=… dataRoot=… coreLog=…`，可据此确认其实际使用的环境与目录。
- **CoreLib（DSCC-SDK）日志**：`<env>/logs/dscc-core.log`，root 即
  `/root/.local/share/dv/<env>/logs/dscc-core.log`（如登录/同步/凭证解析失败的细节）。
- `dv config use <env>` 切换环境后，常驻守护进程**实时跟随** `config.ini`，下一条命令即生效，
  无需重启 `dvagent`（数据库/数据根/服务端地址在每次会话初始化时按当前环境解析）。同理，
  若守护进程在 `config.ini` 可读之前就启动（如开机早期暂时落到 `prod`），也会在收到首条
  命令时自愈切到正确环境。仅认证侧直连查询（如 `checkarrears`）仍按守护进程启动时的环境，
  切换后于下次重启生效。
