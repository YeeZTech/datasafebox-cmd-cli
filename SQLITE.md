# 数据安全柜命令行客户端 SQLite 说明

`datasafebox-cmd-cli` 在本地使用 SQLite 保存登录态与缓存数据。当前版本只支持现行 schema，不提供旧库迁移、探测或自动清洗。

相关实现文件：

- `src/db/database.cpp`
- `src/db/database.h`
- `src/db/database_path.cpp`
- `src/db/database_path.h`

## 数据库文件位置

数据库目录与 Qt LocalStorage 保持一致：

| 系统 | 路径 |
|---|---|
| Windows | `%APPDATA%\\yeeztech\\datasafebox-client\\QML\\OfflineStorage\\Databases\\` |
| Linux | `~/.local/share/yeeztech/datasafebox-client/QML/OfflineStorage/Databases/` |
| macOS | `~/Library/Application Support/yeeztech/datasafebox-client/QML/OfflineStorage/Databases/` |

数据库名固定为 `SecurityDomainsDB`，文件名按 Qt LocalStorage 规则生成：

- SQLite 文件：`ac4b375ce02b9fa17cceb5ecd7c082f6.sqlite`
- 元数据文件：`ac4b375ce02b9fa17cceb5ecd7c082f6.ini`

启动时会自动补齐 `.ini` 文件，并在数据库中确保当前表结构存在。

## 初始化规则

- `Database::Open()` 打开 SQLite 文件后会调用 `Database::InitTables()`
- `InitTables()` 只执行当前 schema 的 `CREATE TABLE IF NOT EXISTS`
- 当前受支持的表只有 6 张：`domain`、`visible_user`、`instance`、`user`、`audit`、`message`
- 不做 schema 版本判断
- 不做旧表探测
- 不做旧库迁移
- 如果本地 SQLite 文件结构与当前版本不匹配，处理方式是手动删除 `.sqlite` 文件后重新启动

## 当前表结构

以下结构与 `src/db/database.cpp` 中 `Database::InitTables()` 保持一致。

### `domain`

用途：保存安全域主数据。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `domain_code` | TEXT | `NOT NULL UNIQUE` | 安全域编码 |
| `name` | TEXT | `NOT NULL` | 安全域名称 |
| `creator` | TEXT | `NOT NULL` | 创建者账号 |
| `status` | TEXT | `NOT NULL` | 状态 |
| `payer` | TEXT | `NOT NULL` | 费用承担方 |
| `description` | TEXT |  | 描述 |
| `public_key` | TEXT | `NOT NULL UNIQUE` | 安全域公钥 |
| `private_key` | TEXT |  | 安全域私钥 |
| `created_at` | TEXT | `NOT NULL` | 创建时间 |
| `updated_at` | TEXT | `NOT NULL` | 更新时间 |

### `visible_user`

用途：保存安全域可见用户。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `domain_code` | TEXT | `NOT NULL` | 所属安全域编码 |
| `account` | TEXT | `NOT NULL` | 账号 |
| `auth_user_id` | TEXT | `NOT NULL` | 认证系统用户 ID |
| `auth_user_name` | TEXT | `NOT NULL` | 认证系统用户名 |

唯一约束：

- `UNIQUE(domain_code, account)`

### `instance`

用途：保存实例主数据、授权文件、白名单与扩展信息。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `instance_code` | TEXT | `NOT NULL UNIQUE` | 实例编码 |
| `domain_code` | TEXT | `NOT NULL` | 所属安全域编码 |
| `status` | TEXT | `NOT NULL` | 实例状态 |
| `name` | TEXT | `NOT NULL` | 实例名称 |
| `creator` | TEXT | `NOT NULL` | 创建者 |
| `disk_partition` | TEXT |  | 磁盘分区路径 |
| `created_at` | TEXT |  | 创建时间 |
| `volumn_id` | TEXT |  | 卷 ID |
| `volumn_size` | INTEGER |  | 卷大小 |
| `auth_file` | TEXT |  | 授权文件 |
| `acl` | TEXT |  | 白名单 JSON |
| `extra` | TEXT |  | 扩展字段 JSON |

说明：

- SQLite 列名保持为 `volumn_id` 和 `volumn_size`
- C++ 结构字段使用 `volume_id` 和 `volume_size`

### `user`

用途：保存本地登录用户与 token。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `username` | TEXT | `NOT NULL` | 用户名 |
| `password` | TEXT | `NOT NULL` | 本地保存的密码或占位值 |
| `created_at` | TEXT | `DEFAULT CURRENT_TIMESTAMP` | 创建时间 |
| `token` | TEXT |  | access token |
| `refresh_token` | TEXT |  | refresh token |
| `auth_user_id` | TEXT | `UNIQUE` | 认证系统用户 ID |
| `auth_user_name` | TEXT |  | 认证系统用户名 |
| `phone` | TEXT |  | 手机号 |
| `email` | TEXT |  | 邮箱 |
| `avatar` | TEXT |  | 头像 |
| `last_login_time` | TEXT |  | 最后登录时间 |
| `is_set_password` | INTEGER | `DEFAULT 0` | 是否已设置密码 |
| `updated_at` | TEXT |  | 更新时间 |

### `audit`

用途：保存实例相关的审核申请，包括白名单申请和文件导出申请。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `apply_code` | TEXT | `NOT NULL UNIQUE` | 申请编码 |
| `apply_type` | INTEGER | `NOT NULL` | 申请类型 |
| `instance_code` | TEXT | `NOT NULL` | 实例编码 |
| `domain_code` | TEXT | `NOT NULL` | 安全域编码 |
| `applicant` | TEXT | `NOT NULL` | 申请方 |
| `file_count` | INTEGER | `NOT NULL` | 文件数量 |
| `total_file_size` | INTEGER | `NOT NULL` | 总文件大小 |
| `status` | TEXT | `NOT NULL` | 申请状态 |
| `apply_time` | TEXT | `NOT NULL` | 申请时间 |
| `reason` | TEXT |  | 申请原因 |
| `file_paths` | TEXT | `NOT NULL` | `ExportFileItem[]` 的 JSON 数组 |

### `message`

用途：保存本地消息中心数据。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `recipient` | TEXT | `NOT NULL` | 接收者账号 |
| `message_code` | TEXT | `NOT NULL UNIQUE` | 消息编码 |
| `content` | TEXT | `NOT NULL` | 消息内容 |
| `read` | INTEGER | `NOT NULL DEFAULT 0` | 已读标记，0/1 |
| `created_at` | TEXT | `NOT NULL` | 消息时间 |
| `extra_info` | TEXT |  | 扩展信息 JSON |

## C++ 结构映射

当前主要结构定义在 `src/db/database.h`：

- `Domain`
  - 聚合 `visible_users`
  - 聚合 `instances`
  - 聚合 `audits`
- `DomainInstance`
  - 聚合 `audits`
  - 从 `acl` 派生 `whitelist`
- `ExportAudit`
  - `file_items` 由 `file_paths` JSON 反序列化
- `Message`
  - 对应 `message` 表的本地消息记录

## 调试命令

本地调试仍可使用：

- `dv db list-tables`
- `dv db show domain`
- `dv db show user`
- `dv db show instance`
- `dv db show audit`
- `dv db show message`

这些命令只读取当前 SQLite 文件中的实际表与数据，不包含任何 schema 兼容处理。
