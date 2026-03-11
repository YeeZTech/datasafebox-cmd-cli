# 数据安全柜命令行客户端调用后端 API（`ApiClient`）

本文档用于说明命令行客户端 `datasafebox-cmd-cli` 调用后端接口的方式与字段约定，内容以客户端实现为准：

- 客户端：`datasafebox-cmd-cli/src/net/ApiClient.cpp`、`datasafebox-cmd-cli/src/net/ApiClient.h`
- 参考接口文档：`https://e.gitee.com/YeeZTech/projects/809879/repos/YeeZTech/domain-backend-service/blob/master/README.md`


## 1. 编译期配置

命令行客户端通过编译期宏控制后端访问（见 `datasafebox-cmd-cli/CMakeLists.txt`、`datasafebox-cmd-cli/BUILD.md`）：

| 宏 | 默认值 | 说明 |
|---|---:|---|
| `DOMAIN_MGR_SERVICE_URL` | `http://localhost:8080` | 后端基础地址（末尾 `/` 会被自动去除） |
| `ENABLE_BACKEND_API` | `1` | 是否启用后端 API（`0` 时所有请求直接返回 `backend disabled`） |

## 2. 通用约定

### 2.1 HTTP

- `Accept: application/json`
- `Content-Type: application/json`（`ApiClient` 默认使用 JSON）
- 超时：10 秒（`CURLOPT_TIMEOUT`）
- 跟随重定向：开启（`CURLOPT_FOLLOWLOCATION`）

### 2.2 统一响应结构与成功判定

后端通用响应结构（`Result<T>` 形态）：

```json
{
  "resultCode": 200,
  "resultDesc": "成功",
  "data": {}
}
```

命令行客户端的成功判定（`ApiClient::isResponseSuccess`）：

1. HTTP 状态码为 2xx；
2. 若响应 JSON 中存在 `resultCode` 字段，则要求 `resultCode == 200` 才视为成功；若不存在 `resultCode` 字段，则只要 2xx 就视为成功。

### 2.3 鉴权（token Header）

部分接口需要在请求头带上 `token`：

```
token: <casdoor-token>
```

## 3. 接口列表

### 3.1 用户（登录/信息/搜索/登出）

#### 3.1.1 登录

- **Method**：`POST`
- **Path**：`/user/login`
- **请求体（JSON）**

| 字段 | 类型 | 必填 | 说明 |
|---|---|---:|---|
| `code` | string | 是 | 登录回调 code（命令行侧把它当作“用户 code”） |

- **响应（data）**

| 字段 | 类型 | 说明 |
|---|---|---|
| `token` | string | 会话 token |
| `refreshToken` | string | refresh token |

#### 3.1.2 用户信息

- **Method**：`POST`
- **Path**：`/user/info`
- **请求头**：`token: <token>`
- **请求体**：`{}`

- **响应（data）**（命令行客户端会读取以下字段）

| 字段 | 类型 |
|---|---|
| `userCode` | string |
| `userName` | string |
| `casdoorName` | string |
| `phone` | string |
| `email` | string |
| `avatar` | string |
| `lastLoginTime` | string |
| `isSetPassword` | boolean |

#### 3.1.3 用户搜索

- **Method**：`POST`
- **Path**：`/user/searchUserByName`
- **请求头**：`token: <token>`
- **请求体（JSON）**

| 字段 | 类型 | 必填 | 说明 |
|---|---|---:|---|
| `userName` | string | 是 | 用户名（账号） |

- **响应（data）**

| 字段 | 类型 | 说明 |
|---|---|---|
| `exist` | boolean | 是否存在 |
| `userCode` | string | 用户编码 |
| `casdoorId` | string | casdoor id |
| `casdoorName` | string | casdoor name |

#### 3.1.4 登出

- **Method**：`POST`
- **Path**：`/user/logout`
- **请求头**：`token: <token>`
- **请求体**：`{}`

### 3.2 安全域（创建/关闭/更新可见用户）

#### 3.2.1 创建安全域

- **Method**：`POST`
- **Path**：`/domain/create`
- **请求头**：`token: <token>`
- **请求体（JSON）**

| 字段 | 类型 | 必填 | 说明 |
|---|---|---:|---|
| `domainName` | string | 否 | 安全域名称 |
| `domainPubKey` | string | 否 | 安全域公钥（命令行侧从本地生成/读取） |
| `domainPriKey` | string | 否 | 安全域私钥的密文（命令行侧使用 OpenBao Transit 加密后传入，例如 `vault:v1:...`） |
| `remarks` | string | 否 | 描述 |
| `payType` | int | 是 | 1=创建者承担；2=使用者承担；0=未知（取决于 `Domain.payer`） |
| `visibleNames` | array | 否 | 可见用户列表（见下） |

`visibleNames` 元素结构：

| 字段 | 类型 | 必填 |
|---|---|---:|
| `userCode` | string | 否 |
| `casdoorId` | string | 否 |
| `casdoorName` | string | 否 |

- **响应（data）**

| 字段 | 类型 | 说明 |
|---|---|---|
| `domainCode` | string | 安全域编码 |

#### 3.2.2 关闭安全域

- **Method**：`POST`
- **Path**：`/domain/disable`
- **请求头**：`token: <token>`
- **请求体（JSON）**

| 字段 | 类型 | 必填 |
|---|---|---:|
| `domainCode` | string | 是 |

#### 3.2.3 更新可见用户

- **Method**：`POST`
- **Path**：`/domain/update`
- **请求头**：`token: <token>`
- **请求体（JSON）**

| 字段 | 类型 | 必填 | 说明 |
|---|---|---:|---|
| `domainCode` | string | 是 | 安全域编码 |
| `visibleNames` | array | 否 | 同“创建安全域”中的 `visibleNames` |

### 3.3 实例与申请（创建/删除/审批）

#### 3.3.1 创建实例

- **Method**：`POST`
- **Path**：`/instance/create`
- **请求头**：`token: <token>`
- **请求体（JSON）**

| 字段 | 类型 | 必填 | 说明 |
|---|---|---:|---|
| `domainCode` | string | 是 | 安全域编码 |
| `instanceName` | string | 否 | 实例名称 |
| `totalRunTime` | int | 是 | 从 `DomainInstance.duration` 转 int；解析失败为 0 |
| `volumnId` | string | 是 | 卷标识（`DomainInstance.volumnId` 为空时用 `DomainInstance.id`） |
| `volumnPath` | string | 否 | 磁盘分区/路径（`DomainInstance.diskPartition`） |
| `volumnSize` | int64 | 是 | 字节数（负数会被归零） |
| `instanceApplyFileList` | array | 否 | 初始化申请文件列表（见下） |

`instanceApplyFileList` 元素结构（命令行侧）：

| 字段 | 类型 | 必填 | 说明 |
|---|---|---:|---|
| `fileName` | string | 是 |
| `filePath` | string | 是 |
| `fileHash` | string | 是 |
| `fileSizeMb` | number | 是 | `fileSize / (1024*1024)` 保留 2 位小数 |
| `fileSize` | int64 | 是 |

- **响应（data）**（命令行客户端会解析）

| 字段 | 类型 | 说明 |
|---|---|---|
| `instanceCode` | string | 实例编码 |
| `fileList` | array | 后端回传的文件列表（至少包含 `fileCode/fileName/filePath/fileHash`） |

#### 3.3.2 创建申请

- **Method**：`POST`
- **Path**：`/instanceApply/create`
- **请求头**：`token: <token>`
- **请求体（JSON）**

| 字段 | 类型 | 必填 |
|---|---|---:|
| `applyType` | int | 是 |
| `applyReason` | string | 否 |
| `instanceCode` | string | 是 |
| `instanceApplyFileList` | array | 否 | 与“创建实例”中的列表类似，但命令行侧仅发送 `fileName/filePath/fileHash/fileSizeMb` |

- **响应（data）**

| 字段 | 类型 | 说明 |
|---|---|---|
| `applyCode` | string | 申请编码 |
| `fileList` | array | 后端回传的文件列表（至少包含 `fileCode/fileName/filePath/fileHash`） |

#### 3.3.3 删除实例

- **Method**：`POST`
- **Path**：`/instance/delete`
- **请求头**：`token: <token>`
- **请求体（JSON）**

| 字段 | 类型 | 必填 |
|---|---|---:|
| `instanceCode` | string | 是 |

#### 3.3.4 审批实例

- **Method**：`POST`
- **Path**：`/instance/approve`
- **请求头**：`token: <token>`
- **请求体（JSON）**

| 字段 | 类型 | 必填 | 说明 |
|---|---|---:|---|
| `instanceCode` | string | 是 |
| `isApproved` | int | 是 | 1=授权；2=拒绝 |
| `encryptedDomainPriKey` | string | 否 | 审批通过时必传；CLI 使用 ycrypto 对本地 sqlite 中的安全域私钥字符串加密后生成的 base64 密文；拒绝时可省略 |

#### 3.3.5 审批申请文件

- **Method**：`POST`
- **Path**：`/instanceApply/approve`
- **请求头**：`token: <token>`
- **请求体（JSON）**

| 字段 | 类型 | 必填 |
|---|---|---:|
| `applyCode` | string | 是 |
| `fileCode` | string | 否 |
| `isApproved` | int | 是 | 0/1 |
| `approveSign` | string | 否 |
| `rejectReason` | string | 否 |
