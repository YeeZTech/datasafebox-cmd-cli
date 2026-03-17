# 数据安全柜命令行客户端 SQLite 数据库说明

命令行客户端 `datasafebox-cmd-cli` 与 Qt 客户端共用同一个 SQLite 数据库，主要用于：

- 本地保存安全域、实例、审核、消息等业务数据
- 保存登录态、同步状态、对象版本和待推送 mutation

相关实现文件：

- 表结构与 CRUD：`src/db/database.cpp`
- 业务数据结构：`src/db/database.h`
- 数据库路径与命名：`src/db/database_path.h`、`src/db/database_path.cpp`

## 1. 数据库文件位置与命名

### 1.1 目录位置

数据库目录与 Qt LocalStorage 保持一致：

| 系统 | 路径 |
|---|---|
| Windows | `%APPDATA%\\yeeztech\\datasafebox-client\\QML\\OfflineStorage\\Databases\\` |
| Linux | `~/.local/share/yeeztech/datasafebox-client/QML/OfflineStorage/Databases/` |
| macOS | `~/Library/Application Support/yeeztech/datasafebox-client/QML/OfflineStorage/Databases/` |

Windows 上优先使用 roaming 的 `%APPDATA%`（对应 `CSIDL_APPDATA`），以对齐 Qt Quick
LocalStorage 的行为。

### 1.2 数据库文件名

数据库名固定为 `SecurityDomainsDB`，数据库文件名采用 Qt LocalStorage 规则：

- `md5(SecurityDomainsDB)`：`ac4b375ce02b9fa17cceb5ecd7c082f6`
- SQLite 文件：`ac4b375ce02b9fa17cceb5ecd7c082f6.sqlite`
- 元数据文件：`ac4b375ce02b9fa17cceb5ecd7c082f6.ini`

命令行启动时会自动补齐 `.ini` 文件，以保持与 Qt 客户端兼容。

## 2. 表结构（Schema）

以下表结构来自 `Database::InitTables()` 中的 `CREATE TABLE IF NOT EXISTS ...`。

### 2.1 `domain`

用途：存储安全域主数据，通过 `public_key` 作为稳定业务标识。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `domain_code` | TEXT |  | 安全域编码 |
| `name` | TEXT |  | 安全域名称 |
| `creator` | TEXT |  | 创建者账号 |
| `status` | TEXT |  | 状态字符串 |
| `payer` | TEXT |  | 费用承担方 |
| `description` | TEXT |  | 描述 |
| `public_key` | TEXT | `NOT NULL UNIQUE` | 安全域公钥 |
| `private_key` | TEXT |  | 安全域私钥 |
| `created_at` | TEXT |  | 创建时间 |
| `updated_at` | TEXT |  | 更新时间 |
| `version` | INTEGER | `DEFAULT 0` | 同步版本号 |

### 2.2 `visible_user`

用途：记录安全域的可见用户列表。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `public_key` | TEXT | `NOT NULL` | 所属安全域公钥 |
| `account` | TEXT | `NOT NULL` | 用户账号 |
| `auth_user_id` | TEXT |  | 认证系统用户 ID |
| `auth_user_name` | TEXT |  | 认证系统用户名 |
| `version` | INTEGER | `DEFAULT 0` | 同步版本号 |

唯一约束：

- `UNIQUE (public_key, account)`

### 2.3 `export_audit`

用途：保存两类申请数据：

- `apply_type = 1`：进程白名单申请
- `apply_type = 2`：文件导出申请

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `apply_code` | TEXT |  | 申请编码 |
| `apply_type` | INTEGER |  | 申请类型 |
| `instance_code` | TEXT | `NOT NULL` | 关联实例编码 |
| `public_key` | TEXT | `NOT NULL` | 所属安全域公钥 |
| `applicant` | TEXT |  | 申请方 |
| `file_count` | INTEGER | `NOT NULL` | 文件数量 |
| `total_file_size` | INTEGER | `NOT NULL` | 总文件大小 |
| `status` | TEXT | `NOT NULL` | 申请状态 |
| `apply_time` | TEXT | `NOT NULL` | 申请时间 |
| `reason` | TEXT |  | 申请原因 |
| `file_paths` | TEXT |  | 文件列表 JSON |
| `version` | INTEGER | `DEFAULT 0` | 同步版本号 |

补充说明：

- `file_paths` 持久化的是 `ExportFileItem[]` 的 JSON 数组。
- `instance_code` 是业务编码，不是本地自增 `id`。

### 2.4 `domain_instance`

用途：存储安全域实例主数据、ACL 和扩展信息。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `instance_code` | TEXT |  | 实例编码 |
| `domain_pub_key` | TEXT |  | 所属安全域公钥 |
| `status` | TEXT |  | 实例状态 |
| `name` | TEXT |  | 实例名称 |
| `creator` | TEXT |  | 实例创建者 |
| `disk_partition` | TEXT |  | 磁盘分区路径 |
| `created_at` | TEXT |  | 创建时间 |
| `duration` | TEXT |  | 时长（月），以字符串存储 |
| `volumn_id` | TEXT |  | 卷 ID |
| `volumn_size` | INTEGER |  | 卷大小 |
| `auth_file` | TEXT |  | 授权文件 |
| `acl` | TEXT |  | ACL JSON |
| `extra` | TEXT |  | 扩展字段 JSON |
| `version` | INTEGER | `DEFAULT 0` | 同步版本号 |

补充说明：

- SQLite 列名仍为 `volumn_id` / `volumn_size`。
- C++ 内部字段名已统一为 `volume_id` / `volume_size`。

### 2.5 `users`

用途：保存本地用户、后端 token 和用户资料。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `username` | TEXT | `NOT NULL` | 用户名 |
| `password` | TEXT | `NOT NULL` | 本地保存的密码占位；OAuth 登录时写入占位值 |
| `created_at` | TEXT | `DEFAULT CURRENT_TIMESTAMP` | 创建时间 |
| `token` | TEXT |  | Access token |
| `refresh_token` | TEXT |  | Refresh token |
| `auth_user_id` | TEXT | `UNIQUE` | 认证系统用户 ID |
| `auth_user_name` | TEXT |  | 认证系统用户名 |
| `phone` | TEXT |  | 手机号 |
| `email` | TEXT |  | 邮箱 |
| `avatar` | TEXT |  | 头像 |
| `last_login_time` | TEXT |  | 最后登录时间 |
| `is_set_password` | INTEGER | `DEFAULT 0` | 是否已设置密码 |
| `updated_at` | TEXT |  | 更新时间 |

### 2.6 `messages`

用途：本地消息中心。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `recipient` | TEXT | `NOT NULL` | 接收者账号 |
| `message_code` | TEXT | `NOT NULL` | 消息编码 |
| `content` | TEXT | `NOT NULL` | 消息内容 |
| `read` | INTEGER | `DEFAULT 0` | 已读标记，0/1 |
| `created_at` | TEXT | `NOT NULL` | 消息时间 |
| `extra_info` | TEXT |  | 扩展信息 JSON |
| `version` | INTEGER | `DEFAULT 0` | 同步版本号 |

唯一约束：

- `UNIQUE(recipient, message_code)`

### 2.7 `sync_state`

用途：保存同步相关的简单键值状态。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `key` | TEXT | `PRIMARY KEY` | 状态键 |
| `value` | TEXT |  | 状态值 |

当前代码中常见的键包括：

- `device_id`
- `session_token_<account>`
- `last_seq_<account>`

### 2.8 `sync_object_version`

用途：记录每个业务对象的本地版本号。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `entity_type` | TEXT | `NOT NULL` | 对象类型 |
| `entity_id` | TEXT | `NOT NULL` | 对象标识 |
| `version` | INTEGER | `NOT NULL DEFAULT 0` | 当前版本号 |
| `updated_at` | TEXT |  | 更新时间 |

主键：

- `PRIMARY KEY (entity_type, entity_id)`

### 2.9 `sync_outbox`

用途：保存待推送到后端同步接口的 mutation。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `mutation_id` | TEXT | `PRIMARY KEY` | mutation 唯一 ID |
| `account` | TEXT |  | 所属账号 |
| `device_id` | TEXT |  | 设备 ID |
| `entity_type` | TEXT |  | 对象类型 |
| `entity_id` | TEXT |  | 对象标识 |
| `op` | TEXT |  | 操作类型，如 `upsert` / `delete` |
| `payload` | TEXT |  | 变更负载 JSON |
| `base_version` | INTEGER |  | 推送时基准版本 |
| `created_at` | TEXT |  | 创建时间 |
| `status` | TEXT |  | 状态 |

补充说明：

- 当前代码会写入至少两种状态：`pending`、`failed`。
- `mutation_id` 由本地生成，不是数据库自增主键。

## 3. 业务数据结构与持久化映射

以下映射来自 `src/db/database.h` 中的结构体定义，以及 `src/db/database.cpp`
中的读写逻辑。

### 3.1 `User` ↔ `users`

`struct User` 的主要映射关系：

- `User.id` ↔ `users.id`
- `User.username` ↔ `users.username`
- `User.created_at` ↔ `users.created_at`
- `User.token` ↔ `users.token`
- `User.refresh_token` ↔ `users.refresh_token`
- `User.auth_user_id` ↔ `users.auth_user_id`
- `User.auth_user_name` ↔ `users.auth_user_name`
- `User.phone` ↔ `users.phone`
- `User.email` ↔ `users.email`
- `User.avatar` ↔ `users.avatar`
- `User.last_login_time` ↔ `users.last_login_time`
- `User.is_set_password` ↔ `users.is_set_password`

### 3.2 `VisibleUser` ↔ `visible_user`

`struct VisibleUser` 的主要映射关系：

- `VisibleUser.id` ↔ `visible_user.id`
- `VisibleUser.public_key` ↔ `visible_user.public_key`
- `VisibleUser.account` ↔ `visible_user.account`
- `VisibleUser.auth_user_id` ↔ `visible_user.auth_user_id`
- `VisibleUser.auth_user_name` ↔ `visible_user.auth_user_name`

### 3.3 `Domain` ↔ `domain` + 聚合字段

`struct Domain` 的基础字段落在 `domain` 表：

- `Domain.id`
- `Domain.domain_code`
- `Domain.name`
- `Domain.creator`
- `Domain.status`
- `Domain.payer`
- `Domain.description`
- `Domain.public_key`
- `Domain.private_key`
- `Domain.created_at`
- `Domain.updated_at`

聚合字段：

- `Domain.visible_users`：来自 `visible_user`
- `Domain.domain_instances`：来自 `domain_instance`
- `Domain.export_audits`：来自 `export_audit`

### 3.4 `DomainInstance` ↔ `domain_instance`

`struct DomainInstance` 的主要映射关系：

- `DomainInstance.id` ↔ `domain_instance.id`
- `DomainInstance.instance_code` ↔ `domain_instance.instance_code`
- `DomainInstance.domain_public_key` ↔ `domain_instance.domain_pub_key`
- `DomainInstance.status` ↔ `domain_instance.status`
- `DomainInstance.name` ↔ `domain_instance.name`
- `DomainInstance.creator` ↔ `domain_instance.creator`
- `DomainInstance.disk_partition` ↔ `domain_instance.disk_partition`
- `DomainInstance.created_at` ↔ `domain_instance.created_at`
- `DomainInstance.duration` ↔ `domain_instance.duration`
- `DomainInstance.volume_id` ↔ `domain_instance.volumn_id`
- `DomainInstance.volume_size` ↔ `domain_instance.volumn_size`
- `DomainInstance.auth_file` ↔ `domain_instance.auth_file`
- `DomainInstance.acl` ↔ `domain_instance.acl`
- `DomainInstance.extra` ↔ `domain_instance.extra`

派生/聚合字段：

- `DomainInstance.whitelist` 不单独落表，而是由 `acl` JSON 解析得到。
- `DomainInstance.export_audits` 由 `export_audit` 按 `instance_code` 聚合读取。

### 3.5 `ExportAudit` + `ExportFileItem` ↔ `export_audit`

`struct ExportAudit` 的主要映射关系：

- `ExportAudit.id` ↔ `export_audit.id`
- `ExportAudit.apply_code` ↔ `export_audit.apply_code`
- `ExportAudit.apply_type` ↔ `export_audit.apply_type`
- `ExportAudit.instance_code` ↔ `export_audit.instance_code`
- `ExportAudit.public_key` ↔ `export_audit.public_key`
- `ExportAudit.applicant` ↔ `export_audit.applicant`
- `ExportAudit.file_count` ↔ `export_audit.file_count`
- `ExportAudit.total_file_size` ↔ `export_audit.total_file_size`
- `ExportAudit.status` ↔ `export_audit.status`
- `ExportAudit.apply_time` ↔ `export_audit.apply_time`
- `ExportAudit.reason` ↔ `export_audit.reason`
- `ExportAudit.file_items` ↔ `export_audit.file_paths`

`file_paths` 的序列化/反序列化：

- 落库时：`json_helper::FileItemsToJsonArray(items)`
- 读库时：`json_helper::JsonArrayToFileItems(file_paths)`

`struct ExportFileItem` 在 JSON 中主要包含：

- `file_code`
- `file_name`
- `file_path`
- `file_hash`
- `approve_sig`
- `file_size`

### 3.6 `Message` ↔ `messages`

`struct Message` 的主要映射关系：

- `Message.id` ↔ `messages.id`
- `Message.recipient` ↔ `messages.recipient`
- `Message.message_code` ↔ `messages.message_code`
- `Message.content` ↔ `messages.content`
- `Message.read` ↔ `messages.read`
- `Message.created_at` ↔ `messages.created_at`
- `Message.extra_info` ↔ `messages.extra_info`

### 3.7 `SyncObjectVersion` ↔ `sync_object_version`

`struct SyncObjectVersion` 的主要映射关系：

- `SyncObjectVersion.entity_type` ↔ `sync_object_version.entity_type`
- `SyncObjectVersion.entity_id` ↔ `sync_object_version.entity_id`
- `SyncObjectVersion.version` ↔ `sync_object_version.version`
- `SyncObjectVersion.updated_at` ↔ `sync_object_version.updated_at`

### 3.8 `SyncOutboxEntry` ↔ `sync_outbox`

`struct SyncOutboxEntry` 的主要映射关系：

- `SyncOutboxEntry.mutation_id` ↔ `sync_outbox.mutation_id`
- `SyncOutboxEntry.account` ↔ `sync_outbox.account`
- `SyncOutboxEntry.device_id` ↔ `sync_outbox.device_id`
- `SyncOutboxEntry.entity_type` ↔ `sync_outbox.entity_type`
- `SyncOutboxEntry.entity_id` ↔ `sync_outbox.entity_id`
- `SyncOutboxEntry.op` ↔ `sync_outbox.op`
- `SyncOutboxEntry.payload` ↔ `sync_outbox.payload`
- `SyncOutboxEntry.base_version` ↔ `sync_outbox.base_version`
- `SyncOutboxEntry.created_at` ↔ `sync_outbox.created_at`
- `SyncOutboxEntry.status` ↔ `sync_outbox.status`

## 4. 会话文件（非 SQLite）

当前登录用户名单独保存在会话文件中，不属于 SQLite 表结构的一部分：

- Windows：`%APPDATA%\\.dv\\session`
- Linux/macOS：`~/.dv/session`

相关实现位于 `Database::SaveSession()`、`Database::LoadSession()`、
`Database::ClearSession()`。
