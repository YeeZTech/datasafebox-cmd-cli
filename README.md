# 数据安全柜命令行工具（dv）使用说明

本文档基于当前代码实现整理（`src/cli/*`）。

## C++ 代码规范

`src/` 下的 C++ 代码以 Google C++ Style Guide 为基准，具体规则和本地执行方法见
[`STYLE.md`](STYLE.md)。

本地格式化与静态检查入口：

```bash
tools/format_cpp.sh
cmake --build build --target format_cpp

cmake -S . -B build -DOPENBAO_SERVICE_URL=http://127.0.0.1:8200
tools/lint_cpp.sh
cmake --build build --target lint_cpp
```

## 1. 命令结构

```bash
dv <子命令组> <操作> [参数] [选项]
```

### 子命令组

- `auth`：用户认证
- `domain`：安全域管理
- `instance`：安全域实例管理
- `audit`：审核管理
- `message`：消息中心

## 2. 全局选项

- `-h, --help`：显示帮助
- `-v, --version`：显示版本
- `--format <table|json>`：输出格式（默认 `table`）
- `--no-color`：禁用彩色输出
- `-q, --quiet`：静默模式
- `--debug`：调试模式
- `--force`：强制模式（对支持该选项的命令生效）

## 3. 通用行为

- 除 `dv auth ...` 外，其余命令都要求先登录。
- 当前登录方式为 OAuth 授权码登录：`dv auth login` 会输出登录链接并提示输入授权码。
- 已登录时再次执行 `dv auth login` 会提示已登录并直接返回。
- 调用后端接口时：若 HTTP/业务返回码（`resultCode`）异常，命令会中止并返回错误。

## 4. 命令总览

### auth

- `dv auth login`
- `dv auth logout`
- `dv auth whoami`

### domain

- `dv domain create -n <name> --payer <创建者|使用者> [--desc <desc>] [--users <u1,u2>]`
- `dv domain list [--status <running|closed>] [--format <table|json>]`
- `dv domain show <name_or_pubkey> [--section <info|users|instances|exports|all>]`
- `dv domain close <name_or_pubkey> [--force]`
- `dv domain add-user <name_or_pubkey> -u <user>`
- `dv domain remove-user <name_or_pubkey> -u <user>`
- `dv domain encrypt <name_or_pubkey> -f <file> [-o <output>]`

### instance

- `dv instance create -d <domain> -n <name> --duration <month> --disk <path> [--whitelist <p1,p2>]`
- `dv instance list [-d <domain>] [--status <pending|authorized|running|expired|closed|rejected>] [--format <table|json>]`
- `dv instance show <name_or_id> [--section <info|whitelist|exports|all>]`
- `dv instance start <name_or_id> [--force]`
- `dv instance delete <name_or_id> [--force]`
- `dv instance add-whitelist <name_or_id> -p <path> [--reason <reason>]`
- `dv instance remove-whitelist <name_or_id> -p <path_or_name>`
- `dv instance import <name_or_id> -f <file>`
- `dv instance export <name_or_id> -f <file1,file2> [--reason <reason>]`

### audit

- `dv audit list [--type <instance|export|all>] [--domain <domain>]`
- `dv audit instance-detail <instance_id>`
- `dv audit instance <instance_id> --action <approve|reject>`
- `dv audit export-detail <export_id>`
- `dv audit export <export_id> --action <approve|reject>`

### message

- `dv message list [--filter <all|unread>] [--page <n>] [--size <n>] [--format <table|json>]`
- `dv message show <message_id>`
- `dv message read <message_id>`
- `dv message read-all`
- `dv message delete <message_id> [--force]`

## 5. 关键约束与状态

### 安全域状态

- `运行中`
- `已关闭`

### 安全域实例状态

- `待审核`
- `已授权`
- `已拒绝`
- `运行中`
- `已结束`
- `已关闭`

### 关键约束

- `domain create`：`--payer` 必须是 `创建者` 或 `使用者`。
- `instance create`：
  - 所属安全域必须为 `运行中`。
  - `--disk` 会解析到底层设备 UUID（`volumnId`）。
  - 若该设备 UUID 已被其他实例占用，会拒绝创建。
- `instance start`：仅 `已授权` 状态可启动，且会调用后端 `/instance/run`。
- `instance add-whitelist/remove-whitelist`：仅 `运行中` 实例可执行。
- `instance import`：仅 `运行中` 实例可导入；支持普通文件和 `.sealed` 文件。
- `instance export`：仅 `运行中` 实例可申请导出。

## 6. 典型示例

### 登录

```bash
dv auth login
dv auth whoami
```

### 创建安全域并加密文件

```bash
dv domain create -n "研发数据域" --payer 创建者 --desc "研发数据" --users "alice,bob"
dv domain encrypt "研发数据域" -f /path/to/data.xlsx
```

### 创建并启动实例

```bash
dv instance create -d "研发数据域" -n "研发实例1" --duration 3 --disk /mnt/sdb1
dv audit instance "研发实例1" --action approve
# 实例创建者执行
dv instance start "研发实例1" --force
```

### 白名单、导入、导出

```bash
dv instance add-whitelist "研发实例1" -p /usr/bin/python3 --reason "业务需要"
dv instance import "研发实例1" -f /tmp/input.txt
dv instance import "研发实例1" -f /tmp/input.txt.sealed
dv instance export "研发实例1" -f /tmp/output.csv --reason "报表导出"
```

### 审核导出

```bash
dv audit list --type export
dv audit export-detail E1770xxxx
dv audit export E1770xxxx --action approve
```

### 消息列表

```bash
dv message list --filter unread --page 1 --size 10
```

`message list` 表格列：`#`、`id`、`状态`、`内容`、`时间`。

## 7. 常见返回码（CLI）

- `0`：成功
- `1`：一般错误
- `2`：参数错误
- `3`：未登录/认证错误
- `4`：权限不足
- `5`：资源不存在
- `6`：资源冲突/已存在
- `7`：状态不允许当前操作
- `9`：文件相关错误
