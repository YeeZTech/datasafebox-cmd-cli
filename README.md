# 数据安全柜命令行工具（dv）使用说明

本文档只描述当前仓库中的实际实现。

- CLI 真值来源：`src/cli/*.cpp` 与当前帮助输出
- Bridge 真值来源：`src/bridge/*.cpp`（DSCC-SDK 适配层）
- 构建真值来源：`CMakeLists.txt`
- C++ 代码风格真值来源：`.clang-format`、`.clang-tidy`、`tools/format_cpp.sh`、`tools/lint_cpp.sh`

相关文档：

- 构建见 [`BUILD.md`](BUILD.md)
- C++ 风格与本地检查见 [`STYLE.md`](STYLE.md)

## 0. 架构

本项目是数据安全柜的命令行客户端，与桌面客户端（DataSafeboxClientQT）同构：

```
┌─────────────────────────────┐
│ UI 层  src/cli/             │  命令解析、表格/详情输出、交互确认
├─────────────────────────────┤
│ Bridge 层  src/bridge/      │  dscc_bridge: 同步等待 SDK 异步信号
│                             │  backend_client: 登录/用户搜索/欠费检查
│                             │  session_store: 本地登录会话
├─────────────────────────────┤
│ DSCC-SDK  (data-safebox-core)│ 安全域/审核/消息核心逻辑、本地缓存库、
│ libdscc_core / libdscc_common│ 数据同步、OpenBao 密钥、文件加密
└─────────────────────────────┘
```

每次 `dv` 命令执行时：加载会话 → 初始化 SDK 用户资产 → 主动触发一轮数据同步
（`UserAssets::SyncData`，超时则使用本地缓存并提示）→ 读取/提交操作 → 等待结果。

## 1. 命令结构

```bash
dv <子命令组> <操作> [参数] [选项]
```

子命令组：

- `auth`：用户认证（`login` / `logout` / `whoami`）
- `domain`：安全域管理（`create` / `list` / `show` / `update` / `close` / `delete` /
  `archive` / `unarchive` / `add-user` / `remove-user` / `encrypt`）
- `instance`：安全域实例管理（`create` / `list` / `show` / `start` / `delete` /
  `add-whitelist` / `remove-whitelist` / `import` / `export`）
- `audit`：审核管理（`list` / `instance` / `instance-detail` / `whitelist` /
  `whitelist-detail` / `export` / `export-detail`）
- `message`：消息中心（`list` / `show` / `read` / `read-all` / `delete`）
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

# 安全域
dv domain create -n "研发数据域" --payer 创建者 --desc "研发敏感数据" --users alice,bob
dv domain list
dv domain list --archived
dv domain show "研发数据域"
dv domain update "研发数据域" --desc "新的描述"
dv domain archive "研发数据域"
dv domain encrypt "研发数据域" -f /path/to/file.docx -o /tmp/out

# 安全域实例（实例数据存放于 LUKS 加密盘，需 root 权限）
dv instance create -d "研发数据域" -n "开发实例1" --disk /dev/sdb1 --whitelist /usr/bin/ls
dv instance list
dv instance show "开发实例1"
dv instance start "开发实例1"            # 解锁并挂载加密盘到 /mnt/<实例编号>
dv instance add-whitelist "开发实例1" -p /usr/bin/python3 --reason "数据处理"
dv instance import "开发实例1" -f /data/report.pdf.sealed   # .sealed 自动解密
dv instance export "开发实例1" -f "/mnt/INS_xxx/result.csv" --reason "结果汇报"
dv instance delete "开发实例1"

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
- `7` 状态不允许（已关闭/已审核等）

## 5. 本地数据

运行期数据位于 `$DV_DATA_DIR`（未设置时为 `~/.local/share/dv`），并**按环境隔离**：
共享的 `config.ini` 保存持久化默认环境，其余数据落在 `<env>/` 子目录下（`<env>` 为
`test` / `prod`）。其中 `<env>/session.json` 保存该环境的登录会话（属主读写），业务数据
缓存在 DSCC-SDK 管理的 `<env>/users/<sha256(uid)>/domain.db` 加密库中，凭证经 OpenBao
解析。两环境互不干扰，可同时保持登录。

环境选择优先级：`--env` > `DV_ENV` > `dv config use` 持久化默认 > 内置默认（prod）。
