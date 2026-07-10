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

## 1. 命令结构

```bash
dv <子命令组> <操作> [参数] [选项]
```

子命令组：

- `auth`：用户认证（`login` / `logout` / `whoami`）
- `domain`：安全域管理（`create` / `list` / `show` / `update` / `close` / `delete` /
  `archive` / `unarchive` / `add-user` / `remove-user` / `encrypt`）
- `instance`：安全域实例管理（`create` / `list` / `show` / `start` / `delete` /
  `add-whitelist` / `remove-whitelist` / `import` / `resolve` / `export` / `monitor`）
- `audit`：审核管理（`list` / `instance` / `instance-detail` / `whitelist` /
  `whitelist-detail` / `export` / `export-detail`）
- `message`：消息中心（`list` / `show` / `read` / `read-all` / `delete`）
- `events`：实时内核拦截事件流（订阅守护进程转发的内核 LSM 拦截事件）
- `config`：环境配置（`show` / `use`）—— 单个 `dv` 内置 test/prod 两套环境，运行时切换

## 2. 全局选项

- `-h, --help`：显示帮助信息
- `-v, --version`：显示版本信息
- `--env <test|prod>`：本次命令使用的环境（覆盖默认；另可用 `DV_ENV` 环境变量）
- `--format <table|json>`：输出格式，默认 `table`
- `--no-color`：禁用彩色输出
- `-q, --quiet`：静默模式
- `--debug`：调试模式
- `--force`：跳过确认提示（close/delete 等危险操作）

## 3. 典型流程

```bash
# 登录（输出三方登录链接，浏览器完成后粘贴授权码）
dv auth login

# 安全域（create 之外的操作均按“安全域编号”DOM_xxx 定位；编号见 dv domain list。
#           名称可能重复，故不再支持按名称/公钥定位。）
dv domain create -n "研发数据域" --payer 创建者 --desc "研发敏感数据" --users alice,bob
dv domain list
dv domain list --archived
dv domain show DOM_xxx
dv domain update DOM_xxx --desc "新的描述"
dv domain archive DOM_xxx
dv domain encrypt DOM_xxx -f /path/to/file.docx -o /tmp/out

# 安全域实例（实例数据存放于 LUKS 加密盘；解锁/挂载等特权操作由 root 守护进程执行。
#             create 之外的操作均按“实例编号”INS_xxx 定位；编号见 dv instance list。）
dv instance create -d DOM_xxx -n "开发实例1" --disk /dev/sdb1 --whitelist /usr/bin/ls
dv instance list
dv instance show INS_xxx
dv instance start INS_xxx            # 解锁并挂载加密盘到 /mnt/<实例编号>
dv instance add-whitelist INS_xxx -p /usr/bin/python3 --reason "数据处理"
dv instance import INS_xxx -f /data/report.pdf.sealed   # .sealed 自动解密
dv instance resolve /mnt/INS_xxx --format json  # 路径→实例/安全域解析（供典枢客户端等
                                                #   做导入前校验；普通路径无需登录）
dv instance export INS_xxx -f "/mnt/INS_xxx/result.csv" --reason "结果汇报"
dv instance monitor INS_xxx          # 实时打印实例运行态与最近一次内核事件 (Ctrl-C 退出)
dv instance delete INS_xxx

# 实时内核拦截事件（订阅守护进程转发的 LSM 拦截事件，Ctrl-C 退出）
dv events                    # 全部事件
dv events --domain DOM_xxx   # 仅某安全域

# 审核
dv audit list
dv audit instance INS_xxx --action approve
dv audit whitelist APPLY_xxx --action reject --reason "不符合规范"
dv audit export APPLY_xxx --file-code FILE_xxx --action approve

# 消息
dv message list --filter unread
dv message read-all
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
`reason` 取值：`ok` / `not_instance_path`（退出码 5，普通路径，无需登录）/
`unknown_instance_mount`（退出码 5，形似实例挂载点但本地无记录）/
`instance_not_running`（退出码 7）/ `not_dianshu_domain`（退出码 8）。
`domain list` 与 `instance list` 的 `--format json` 额外附带机器消费字段
（`域类型`、`所属安全域编号`、`状态码`、`挂载点`），表格输出不变。

## 5. 本地数据

运行期数据位于 `$DV_DATA_DIR`（未设置时为 `~/.local/share/dv`），并**按环境隔离**：
共享的 `config.ini` 保存持久化默认环境，其余数据落在 `<env>/` 子目录下（`<env>` 为
`test` / `prod`）。其中 `<env>/session.json` 保存该环境的登录会话（属主读写），业务数据
缓存在 DSCC-SDK 管理的 `<env>/users/<sha256(uid)>/domain.db` 加密库中，凭证经 OpenBao
解析。两环境互不干扰，可同时保持登录。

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
