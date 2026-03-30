# 数据安全柜命令行客户端本地存储说明（WCDB / SQLite）

`datasafebox-cmd-cli` 当前通过 `WCDB` 访问本地数据库，底层文件格式仍然是 `SQLite`。当前版本只支持现行 schema，不做旧库迁移、schema 探测、自动清理或兼容修复。

相关实现文件：

- `src/db/database.cpp`
- `src/db/database.h`
- `src/db/database_path.cpp`
- `src/db/database_path.h`
- `test/database_smoke.cpp`

## 1. 存储布局

数据库目录按当前作用域区分：

| 作用域 | 路径 |
| --- | --- |
| 未登录匿名作用域 | `~/.local/share/yeeztech/datasafebox-client/anonymous/QML/OfflineStorage/Databases/` |
| 已登录用户作用域 | `~/.local/share/yeeztech/datasafebox-client/users/<md5(auth_user_id)>/QML/OfflineStorage/Databases/` |

数据库名固定为 `SecurityDomainsDB`，文件名按 Qt LocalStorage 规则生成：

- 数据库文件：`ac4b375ce02b9fa17cceb5ecd7c082f6.sqlite`
- 元数据文件：`ac4b375ce02b9fa17cceb5ecd7c082f6.ini`
- 运行时伴随文件：同目录下可能出现 `*.sqlite-wal` 和 `*.sqlite-shm`

全局会话文件和配置文件：

- Session：`~/.dv/session`
- Config：`~/.dv/config.yaml`

说明：

- `~/.dv/session` 中保存的是当前 `auth_user_id`
- 匿名作用域与已登录用户作用域完全分离
- 同一台设备上多个用户登录时，会按 `auth_user_id` 的 MD5 使用不同数据库目录

## 2. 打开与初始化规则

- `Database::Open()` 会先读取 `~/.dv/session`，再按当前 `auth_user_id` 选择匿名库或用户库
- `Database::OpenForAuthUserId(auth_user_id)` 用于登录流程中显式打开目标用户目录下的数据库
- `Database::InitTables()` 只做当前 schema 的 `CREATE TABLE IF NOT EXISTS`
- 当前只维护 6 张表：`domain`、`visible_user`、`instance`、`user`、`audit`、`message`
- 不做 schema 版本判断
- 不做旧表探测
- 不做旧库迁移
- 若本地数据库文件结构与当前实现不兼容，处理方式是手动删除对应作用域目录下的 `.sqlite` 文件后重新启动

补充说明：

- `Database::SaveSession()` 的参数名在代码里仍叫 `username`，但当前实际写入的是 `auth_user_id`
- `test/database_smoke.cpp` 已覆盖匿名库、用户 A / 用户 B 隔离、切换 session 后切换数据库路径等行为

## 3. 多用户隔离语义

当前实现已经支持同一设备上多用户分别登录并进行本地数据隔离：

- 未登录状态使用匿名数据库
- 登录成功后切换到 `users/<md5(auth_user_id)>` 作用域数据库
- 再次切换到其他账号时，会切换到另一个用户数据库，而不是复用前一个账号的本地缓存
- `domain`、`instance`、`audit`、`message` 等缓存都跟随当前用户数据库隔离

当前显示语义：

- 稳定身份键使用 `auth_user_id`
- 展示名优先从 `user` 表中的 `auth_user_name` 解析
- `domain.creator`、`instance.creator`、`audit.applicant`、`message.recipient` 等字段当前都按认证用户 ID 语义使用

## 4. 当前表结构

以下结构以 `src/db/database.cpp` 中 `Database::InitTables()` 为准。

### 4.1 `domain`

用途：保存安全域主数据。

| 字段 | 类型 | 约束 | 说明 |
| --- | --- | --- | --- |
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `domain_code` | TEXT | `NOT NULL UNIQUE` | 安全域编号 |
| `name` | TEXT | `NOT NULL` | 安全域名称 |
| `creator` | TEXT | `NOT NULL` | 安全域创建者的 `auth_user_id` |
| `status` | TEXT | `NOT NULL` | 安全域状态 |
| `payer` | TEXT | `NOT NULL` | 费用承担方 |
| `description` | TEXT |  | 安全域描述 |
| `public_key` | TEXT | `NOT NULL UNIQUE` | 安全域公钥 |
| `private_key` | TEXT |  | 安全域私钥 |
| `created_at` | TEXT | `NOT NULL` | 创建时间 |
| `updated_at` | TEXT | `NOT NULL` | 更新时间 |

### 4.2 `visible_user`

用途：保存安全域可见用户。

| 字段 | 类型 | 约束 | 说明 |
| --- | --- | --- | --- |
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `domain_code` | TEXT | `NOT NULL` | 所属安全域编号 |
| `auth_user_id` | TEXT | `NOT NULL` | 可见用户的认证系统用户 ID |

唯一约束：

- `UNIQUE(domain_code, auth_user_id)`

说明：

- 当前表中不再保存旧版文档里的 `account`、`auth_user_name`
- 用户展示名需要通过 `user` 表缓存或后端返回值解析

### 4.3 `instance`

用途：保存安全域实例主数据、授权文件、应用白名单和扩展信息。

| 字段 | 类型 | 约束 | 说明 |
| --- | --- | --- | --- |
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `instance_code` | TEXT | `NOT NULL UNIQUE` | 实例编号 |
| `domain_code` | TEXT | `NOT NULL` | 所属安全域编号 |
| `status` | TEXT | `NOT NULL` | 实例状态 |
| `name` | TEXT | `NOT NULL` | 实例名称 |
| `creator` | TEXT | `NOT NULL` | 实例创建者的 `auth_user_id` |
| `disk_partition` | TEXT |  | 磁盘分区路径 |
| `created_at` | TEXT |  | 创建时间 |
| `volumn_id` | TEXT |  | 卷 ID |
| `volumn_size` | INTEGER |  | 卷大小 |
| `auth_file` | TEXT |  | 授权文件 |
| `acl` | TEXT |  | 应用白名单 JSON |
| `extra` | TEXT |  | 扩展字段 JSON |

说明：

- SQLite 列名当前仍然是 `volumn_id` 和 `volumn_size`
- C++ 结构 `DomainInstance` 中对应字段名为 `volume_id` 和 `volume_size`

### 4.4 `user`

用途：保存当前作用域下的本地用户缓存与 token。

| 字段 | 类型 | 约束 | 说明 |
| --- | --- | --- | --- |
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `username` | TEXT |  | 本地用户名或展示名兼容字段 |
| `password` | TEXT |  | 本地密码或占位值 |
| `created_at` | TEXT | `DEFAULT CURRENT_TIMESTAMP` | 创建时间 |
| `token` | TEXT |  | access token |
| `refresh_token` | TEXT |  | refresh token |
| `auth_user_id` | TEXT | `NOT NULL UNIQUE` | 认证系统用户 ID，当前稳定身份键 |
| `auth_user_name` | TEXT |  | 认证系统用户名 |
| `phone` | TEXT |  | 手机号 |
| `email` | TEXT |  | 邮箱 |
| `avatar` | TEXT |  | 头像 |
| `last_login_time` | TEXT |  | 最后登录时间 |
| `is_set_password` | INTEGER | `DEFAULT 0` | 是否已设置密码 |
| `updated_at` | TEXT |  | 更新时间 |

说明：

- 多用户隔离的关键字段是 `auth_user_id`
- `username` 和 `auth_user_name` 不是同一个概念；展示时优先使用 `auth_user_name`

### 4.5 `audit`

用途：保存实例相关审核申请，包括应用白名单申请和文件导出申请。

| 字段 | 类型 | 约束 | 说明 |
| --- | --- | --- | --- |
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `apply_code` | TEXT | `NOT NULL UNIQUE` | 申请编号 |
| `apply_type` | INTEGER | `NOT NULL` | 申请类型 |
| `instance_code` | TEXT | `NOT NULL` | 实例编号 |
| `domain_code` | TEXT | `NOT NULL` | 安全域编号 |
| `applicant` | TEXT | `NOT NULL` | 申请方的 `auth_user_id` |
| `file_count` | INTEGER | `NOT NULL` | 文件数量 |
| `total_file_size` | INTEGER | `NOT NULL` | 总文件大小 |
| `status` | TEXT | `NOT NULL` | 申请状态 |
| `apply_time` | TEXT | `NOT NULL` | 申请时间 |
| `reason` | TEXT |  | 申请原因 |
| `file_paths` | TEXT | `NOT NULL` | `FileItem[]` 的 JSON 数组 |

### 4.6 `message`

用途：保存本地消息中心数据。

| 字段 | 类型 | 约束 | 说明 |
| --- | --- | --- | --- |
| `id` | INTEGER | `PRIMARY KEY AUTOINCREMENT` | 本地自增主键 |
| `recipient` | TEXT | `NOT NULL` | 当前接收者的 `auth_user_id` |
| `message_code` | TEXT | `NOT NULL UNIQUE` | 消息编号 |
| `content` | TEXT | `NOT NULL` | 消息内容 |
| `read` | INTEGER | `NOT NULL DEFAULT 0` | 已读标记，0/1 |
| `created_at` | TEXT | `NOT NULL` | 消息时间 |
| `extra_info` | TEXT |  | 扩展信息 JSON |

## 5. C++ 结构映射

当前主要结构定义在 `src/db/database.h`：

- `VisibleUser`
  - `domain_code`
  - `auth_user_id`
- `Domain`
  - 聚合 `visible_users`
  - 聚合 `instances`
  - 聚合 `audits`
- `DomainInstance`
  - 聚合 `audits`
  - 从 `acl` 派生 `whitelist`
- `Audit`
  - `file_items` 由 `file_paths` JSON 反序列化
- `Message`
  - 对应 `message` 表的本地消息记录

## 6. 调试命令

本地调试仍可使用：

- `dv db list-tables`
- `dv db show domain`
- `dv db show user`
- `dv db show instance`
- `dv db show audit`
- `dv db show message`

这些命令的含义：

- 只读取当前作用域数据库中的实际表和实际数据
- 不做迁移
- 不做 schema 修复
- 不做历史兼容处理
