# 数据安全柜命令行客户端 SQLite 数据库说明

命令行客户端 `datasafebox-cmd-cli` 与 Qt 客户端共用同一个 SQLite 数据库，主要用于：

- 本地保存安全域/实例/审核/消息等业务数据
- 保存本地登录态（用户与 token）

相关实现文件：

- 表结构与 CRUD：`datasafebox-cmd-cli/src/db/Database.cpp`
- 业务数据结构：`datasafebox-cmd-cli/src/db/Database.h`
- 数据库路径与命名：`datasafebox-cmd-cli/src/db/database_path.h`、`datasafebox-cmd-cli/src/db/database_path.cpp`

## 1. 数据库文件位置与命名

### 1.1 目录位置

数据库目录与 Qt LocalStorage 保持一致（同 `datasafebox-cmd-cli/BUILD.md`）：

| 系统 | 路径 |
|---|---|
| Windows | `%APPDATA%\\yeeztech\\datasafebox-client\\QML\\OfflineStorage\\Databases\\` |
| Linux | `~/.local/share/yeeztech/datasafebox-client/QML/OfflineStorage/Databases/` |
| macOS | `~/Library/Application Support/yeeztech/datasafebox-client/QML/OfflineStorage/Databases/` |

> `database_path` 在 Windows 上优先使用 roaming 的 `%APPDATA%`（对应 `CSIDL_APPDATA`），以对齐 Qt Quick LocalStorage 的行为。

### 1.2 数据库文件名

数据库名固定为 `SecurityDomainsDB`，数据库文件名采用 Qt LocalStorage 规则：`md5(dbName) + ".sqlite"`。

- `dbName`：`SecurityDomainsDB`
- `md5(SecurityDomainsDB)`：`ac4b375ce02b9fa17cceb5ecd7c082f6`

因此数据库文件为：

- `ac4b375ce02b9fa17cceb5ecd7c082f6.sqlite`

同目录下还会有一个元数据 ini 文件（命令行启动时会自动补齐，用于与 Qt 客户端兼容）：

- `ac4b375ce02b9fa17cceb5ecd7c082f6.ini`

## 2. 表结构（Schema）

以下表结构来自 `Database::initTables()` 中的 `CREATE TABLE IF NOT EXISTS ...`。

### 2.1 `domain`（安全域主表）

用途：存储安全域基本信息；通过 `public_key` 作为跨端同步的稳定标识。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | TEXT | `PRIMARY KEY` | 主键（本地/服务端可用） |
| `domain_code` | TEXT |  | 安全域编码（业务侧 domainCode） |
| `name` | TEXT |  | 安全域名称 |
| `creator` | TEXT |  | 创建者账号 |
| `status` | TEXT |  | 状态（字符串） |
| `payer` | TEXT |  | 费用承担方（字符串） |
| `description` | TEXT |  | 描述 |
| `public_key` | TEXT | `NOT NULL UNIQUE` | 安全域公钥（关键索引） |
| `private_key` | TEXT |  | 安全域私钥（如本地保存） |
| `created_at` | TEXT |  | 创建时间 |
| `updated_at` | TEXT |  | 更新时间 |
| `version` | INTEGER | `DEFAULT 0` | 同步版本号 |

关联：

- `visible_user.public_key` → `domain.public_key`
- `domain_instance.domain_pub_key` → `domain.public_key`
- `export_audit.public_key` → `domain.public_key`

### 2.2 `visible_user`（可见用户）

用途：记录每个安全域的可见用户列表；联合主键保证同一域下账号唯一。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `public_key` | TEXT | `NOT NULL` | 安全域公钥 |
| `account` | TEXT | `NOT NULL` | 用户账号 |
| `name` | TEXT |  | 显示名 |
| `user_code` | TEXT |  | 用户编码 |
| `casdoor_id` | TEXT |  | casdoor id |
| `casdoor_name` | TEXT |  | casdoor name |
| `version` | INTEGER | `DEFAULT 0` | 同步版本号 |

主键：`PRIMARY KEY (public_key, account)`

### 2.3 `domain_instance`（安全域实例）

用途：记录实例基本信息及 ACL 等；实例与安全域通过 `domain_pub_key` 关联。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | TEXT | `PRIMARY KEY` | 实例 id（本地/服务端主键） |
| `instance_code` | TEXT |  | 实例编码（业务侧 instanceCode） |
| `domain_pub_key` | TEXT |  | 所属安全域公钥 |
| `status` | TEXT |  | 状态 |
| `name` | TEXT |  | 实例名称 |
| `creator` | TEXT |  | 创建者账号 |
| `disk_partition` | TEXT |  | 磁盘分区/卷路径 |
| `created_at` | TEXT |  | 创建时间 |
| `duration` | TEXT |  | 运行时长（命令行侧常用字符串存储） |
| `volumn_id` | TEXT |  | 卷 id（注意字段名为 volumn_*） |
| `volumn_size` | INTEGER |  | 卷大小（字节） |
| `auth_file` | TEXT |  | 授权文件内容/路径（取决于上层逻辑） |
| `acl` | TEXT |  | ACL（JSON 字符串） |
| `extra` | TEXT |  | 扩展字段（通常为 JSON 字符串） |
| `version` | INTEGER | `DEFAULT 0` | 同步版本号 |

补充说明：

- 命令行侧会从 `acl`（JSON 数组）中提取每项的 `file_path` 组成 `DomainInstance.whitelist`（见 `Database::getDomainInstance/getDomainInstances`）。
- 实例的导出审核列表来自 `export_audit`，通过 `instance_id` 关联。

### 2.4 `export_audit`（导出审核/导出申请）

用途：本地保存导出审核/申请相关信息；其中 `file_paths` 存储的是文件列表的 JSON。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | TEXT | `PRIMARY KEY` | 主键 |
| `apply_code` | TEXT |  | 申请编码 |
| `apply_type` | INTEGER |  | 申请类型 |
| `instance_id` | TEXT | `NOT NULL` | 所属实例 id（关联 `domain_instance.id`） |
| `public_key` | TEXT | `NOT NULL` | 所属安全域公钥（关联 `domain.public_key`） |
| `applicant` | TEXT |  | 申请人账号 |
| `file_count` | INTEGER | `NOT NULL` | 文件数 |
| `total_file_size` | INTEGER | `NOT NULL` | 总大小（字节） |
| `status` | TEXT | `NOT NULL` | 状态 |
| `apply_time` | TEXT | `NOT NULL` | 申请时间 |
| `reason` | TEXT |  | 原因 |
| `file_paths` | TEXT |  | **JSON 字符串**：`ExportFileItem[]` |
| `version` | INTEGER | `DEFAULT 0` | 同步版本号 |

`file_paths` 示例（逻辑格式）：

```json
[
  {
    "fileCode": "F001",
    "fileName": "secret.docx",
    "filePath": "/abs/path/secret.docx",
    "fileHash": "sha256:...",
    "fileSize": 12345
  }
]
```

### 2.5 `users`（本地用户与 token）

用途：保存命令行登录用户（username/password）及后端 token 与用户信息。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 自增主键 |
| `username` | TEXT | `NOT NULL` | 本地用户名 |
| `password` | TEXT | `NOT NULL` | 本地密码（当前表结构未体现加密/哈希） |
| `created_at` | TEXT | `DEFAULT CURRENT_TIMESTAMP` | 创建时间 |
| `token` | TEXT |  | 后端 token |
| `refresh_token` | TEXT |  | 后端 refresh token |
| `user_code` | TEXT | `UNIQUE` | 用户编码 |
| `user_name` | TEXT |  | 用户名（展示名） |
| `casdoor_id` | TEXT |  | casdoor id |
| `casdoor_name` | TEXT |  | casdoor name |
| `phone` | TEXT |  | 手机号 |
| `email` | TEXT |  | 邮箱 |
| `avatar` | TEXT |  | 头像 |
| `last_login_time` | TEXT |  | 最后登录时间 |
| `is_set_password` | INTEGER | `DEFAULT 0` | 是否已设置密码（0/1） |
| `updated_at` | TEXT |  | 更新时间 |

### 2.6 `messages`（消息/通知）

用途：本地消息中心；支持已读/未读与未读计数。

| 字段 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `id` | TEXT | `PRIMARY KEY` | 消息 id |
| `recipient` | TEXT |  | 接收者账号 |
| `content` | TEXT | `NOT NULL` | 内容 |
| `type` | TEXT | `DEFAULT 'info'` | 类型 |
| `time` | TEXT | `NOT NULL` | 时间 |
| `read` | INTEGER | `DEFAULT 0` | 已读标记（0/1） |
| `created_at` | TEXT | `DEFAULT CURRENT_TIMESTAMP` | 创建时间 |
| `version` | INTEGER | `DEFAULT 0` | 同步版本号 |

## 3. 业务数据结构（`Database.h`）与持久化映射

本节描述命令行侧使用的数据结构（C++ struct）以及它们与 SQLite 表字段的对应关系/存储方式。

### 3.1 `User` ↔ `users`

结构：`datasafebox-cmd-cli/src/db/Database.h` 中 `struct User`

映射（主要字段）：

- `User.id` ↔ `users.id`
- `User.username` ↔ `users.username`
- `User.createdAt` ↔ `users.created_at`
- `User.token` ↔ `users.token`
- `User.refreshToken` ↔ `users.refresh_token`
- `User.userCode` ↔ `users.user_code`
- `User.userName` ↔ `users.user_name`
- `User.casdoorId` ↔ `users.casdoor_id`
- `User.casdoorName` ↔ `users.casdoor_name`
- `User.phone/email/avatar/lastLoginTime/isSetPassword` ↔ 对应字段

### 3.2 `Domain` ↔ `domain` + `visible_user` +（聚合读取）

结构：`struct Domain`

- 基础字段存储在 `domain`：
  - `Domain.id/domainCode/name/creator/status/payer/description/publicKey/privateKey/createdAt/updatedAt`
- 聚合字段：
  - `Domain.visibleUsers` 来自 `visible_user WHERE public_key = domain.public_key`
  - `Domain.domainInstances` 来自 `domain_instance WHERE domain_pub_key = domain.public_key`
  - `Domain.exporAudits` 来自 `export_audit WHERE public_key = domain.public_key`

### 3.3 `VisibleUser` ↔ `visible_user`

结构：`struct VisibleUser`

- `publicKey/account/name/userCode/casdoorId/casdoorName` ↔ `visible_user.*`

### 3.4 `DomainInstance` ↔ `domain_instance` +（派生字段）

结构：`struct DomainInstance`

- 基础字段存储在 `domain_instance`：
  - `id/instanceCode/domainPubKey/status/name/creator/diskPartition/createdAt/duration/volumnId/volumnSize/authFile/acl/extra`
- 派生字段：
  - `DomainInstance.whitelist` **不落库**，由 `acl`（JSON）解析每项 `file_path` 得到
  - `DomainInstance.exportAudits` 聚合读取：`export_audit WHERE instance_id = domain_instance.id`

### 3.5 `ExportAudit` + `ExportFileItem` ↔ `export_audit`

结构：`struct ExportAudit`、`struct ExportFileItem`

- `ExportAudit` 基础字段 ↔ `export_audit` 对应列
- `ExportAudit.fileItems` ↔ `export_audit.file_paths`
  - 落库时：`json_helper::fileItemsToJsonArray(fileItems)` 序列化为 JSON 数组字符串写入 `file_paths`
  - 读库时：`json_helper::jsonArrayToFileItems(file_paths)` 解析为 `ExportFileItem[]`

### 3.6 `Message` ↔ `messages`

结构：`struct Message`

- `Message.id/recipient/content/type/time/read` ↔ `messages.*`
- 表中的 `created_at/version` 当前结构体未显式持有（由数据库默认值/同步逻辑使用）

## 4. 备注：会话文件（非 SQLite）

命令行的“当前会话用户名”单独保存在：

- Windows：`%APPDATA%\\.dv\\session`
- Linux/macOS：`~/.dv/session`

相关实现：`Database::saveSession/loadSession/clearSession`（`Database.cpp`）。
