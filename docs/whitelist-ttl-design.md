# 授权期限机制：后端权威时间 + 内核相对倒计时

**安全域实例**与**应用白名单**支持设置授权期限：申请方指定绝对截止日期
（`--expire-date 2026-07-30`，当日 23:59:59 前有效；不填表示永久），到期后自动失效。
**文件导出申请没有期限**——后端对 `applyType=2` 不记录截止时刻，审核通过即永久有效。

核心原则：

> 有效期的剩余秒数由后端依据自身时钟计算并下发，客户端本地不保存时限状态；
> 每次向内核提交白名单前都向后端现取剩余秒数，内核仅按单调时钟对相对秒数倒计时。

该机制既不受本机修改系统时间影响，也能在机器重启后自动重放白名单并携带扣减后的真实剩余时间。

## 动机与前提

内核模块 `trammel_lkm` 的白名单保存在内核内存链表中，机器重启后清空；用户态 `dvagentd` 在开机后自动恢复运行中的实例并重新下发其白名单。引入 TTL 后需同时满足两点：

1. 本机管理员可修改系统墙钟，有效期判断不能依赖本地时间。
2. 机器重启恢复实例时，限时白名单应自动重放，并按已流逝的真实时间缩短剩余有效期。

系统中的可信时钟源是后端服务。实例恢复本身依赖后端（`StartUserSession -> InitializeApp` 经 OpenBao JWT 解出域库凭证后才能挂载 LUKS），因此在提交白名单前向后端现取剩余时间不引入额外可用性依赖。

## 威胁模型

- **攻击者**：本机 root / 管理员，可任意修改本机墙钟、重启/挂起主机、修改本地数据库或文件。
- **防护边界**：攻击者无法绕过内核 ioctl 门禁（`CAP_SYS_ADMIN` + DVAgent 二进制路径与 SHA-256 校验），也无法伪造或篡改与后端之间的 TLS 通道（与现有 ACL/鉴权模型共享同一前提）。
- **防护目标**：防止已到期的限时白名单继续生效或通过改时间/重启延长有效期。

## 核心设计原则

1. **后端权威剩余时间**：每条限时白名单的到期由后端裁决。后端返回绝对到期时刻 `expireTime` 与同一响应信封中的 `serverTime`，客户端按 `expireTime - serverTime` 计算剩余时间，本机墙钟不参与计算。
2. **内核单调时钟倒计时**：提交给内核的是相对秒数 `ttl_seconds`（内核基于 `ktime_get_seconds()` 计时并惰性回收），两次提交之间无需持续联网。
3. **本地不存时限、fail-closed**：本地数据库仅记录申请列表（`expire_time` 字段仅供展示，不参与下发决策）。提交前现取后端数据；后端不可达、缺少 `serverTime` 或响应中缺失目标 `fileCode` 时一律拒绝提交。

## 架构总览

| 层 | 职责 |
|---|---|
| 内核 `trammel_lkm` | ioctl 接收相对 `ttl_seconds`，使用 `ktime_get_seconds()` 单调倒计时并惰性回收 |
| 后端服务 | 存储申请与实例的绝对截止时刻 `expireDate`；`/api/instanceApply/files` 按文件返回 `expireTime` 并在信封附带 `serverTime` |
| CoreLib `AuditApprovalSubmitter` / `whitelist_ttl` | 下发前现拉 `/api/instanceApply/files`，由同一响应的 `expireTime` 与 `serverTime` 计算 `ttl_seconds`，fail-closed |
| CoreLib `OpTask` 重启恢复与回滚 | `RecoverInstance` 逐申请重拉后端并重放白名单；移除失败回滚同样走重拉重放 |
| CLI `dv instance create` / `add-whitelist` | `--expire-date <日期>`（`add-whitelist` 缺省永久；`create` 缺省 60 天并交互确认） |
| CLI `dv instance export` | 不支持期限参数，传入 `--ttl`/`--expire-date` 直接报错 |
| gRPC `WhitelistRequest` / `CreateInstanceRequest` | 通过 `expire_date_ms`（epoch 毫秒）传递截止时刻；`InstanceInfo.expire_at` 仅供展示 |

## 数据与时间模型

- **申请输入**：`--expire-date` 支持 `YYYY-MM-DD` 与 `YYYY/MM/DD`，按 **UTC+8**（对齐后端 `spring.jackson.time-zone=GMT+8`）解析为当日 23:59:59 的 epoch 毫秒（`utils::ParseExpireDateToMs`），作为 `expireDate` 上送后端；永久时不发送该字段。
- **固定 UTC+8 时区**：输入解析与展示渲染（`utils::FormatExpireDate`、`instance_commands::FormatExpireAt`）均固定使用 UTC+8 偏移（`utils::kExpireDateUtcOffsetSeconds`），避免不同主机时区导致同一日期对应不同截止时刻。到期判定本身仅比较后端的 `expireTime` 与 `serverTime`，与本机时区无关。
- **实例与随附白名单共用期限**：`/api/instance/create` 仅接收单个 `expireDate`，同时作用于实例本身与随附主程序白名单。
- **下发路径不读本地期限**：`approve_sign` 仅覆盖 `file_hash`、不覆盖到期时刻，因此下发时一律直接读取 `/api/instanceApply/files` 响应体中的 `expireTime` 与 `serverTime`，本地落库的 `expire_time` / `expire_at` 仅用于展示。

五态判定（`ResolveWhitelistTtlForFile`）：

```text
响应里有该 fileCode，但无 expireTime / == 0  -> 提交 ttl_seconds = 0（永久）
expireTime - serverTime >= 1000ms            -> 提交 ttl_seconds = ceil(差值 / 1000)
expireTime - serverTime <  1000ms            -> 已到期，跳过不提交
有 expireTime 但响应没有 serverTime          -> fail-closed，跳过
响应里没有该 fileCode                        -> fail-closed，跳过
```

将“响应包含该 `fileCode` 但无 `expireTime`”与“响应缺少该 `fileCode`”严格区分，防止通过篡改本地 `file_code` 或空响应把限时条目变成永久条目。

## 下发与重放流程

审批首次下发、重启恢复（`RecoverInstance`）与移除失败回滚均复用同一条刷新下发路径（`dv instance start` 只注册内核域，不重放白名单）：

```text
对某个待处理的申请 A（applyCode 来自本地 audit）：
  resp = POST /api/instanceApply/files { applyCode: A }   # 鉴权 + TLS
  if resp 失败/不可达:  整个申请不提交（fail-closed），记日志待重试
  对 resp 中每个已批准且 approveSign 验签通过的文件 F：
      ttl = ResolveWhitelistTtlForFile(F.fileCode, resp.expireTimes, resp.serverTime)
      kPermanent    -> ioctl 提交 F, ttl_seconds = 0
      kExpiring     -> ioctl 提交 F, ttl_seconds = 剩余秒数
      kExpired      -> 跳过
      kNoServerTime / kNotReported -> 跳过（fail-closed）
```

- 机器重启后内核清空，`RecoverInstance` 逐申请重拉后端，按此刻剩余秒数重放，已流逝的关机与运行时间自动扣除。
- 守护进程单独重启且挂载完好时走快速返回分支，内核倒计时自然延续。
- 反复重放或停止/启动只会使取到的剩余秒数随真实时间单调递减，无法延长授权。

## 后端接口契约

接口沿用 `{ "resultCode": 200, "serverTime": ..., "resultDesc": "...", "data": ... }` 响应信封与 `token` 鉴权头，传输走 TLS。

### 请求侧

```json
POST /api/instanceApply/create
{
  "applyType": 1,
  "applyReason": "...",
  "instanceCode": "I_xxx",
  "expireDate": 1785455999000,
  "instanceApplyFileList": [...]
}
```

- `POST /api/instance/create` 同样携带 `expireDate`（独立于是否附带 `instanceApplyFileList`），同时作用于实例与随附主程序白名单。
- 永久授权省略 `expireDate` 字段（不发送 0）。
- `applyType=2`（文件导出）不携带 `expireDate`。

### 响应侧

```json
POST /api/instanceApply/files
{
  "resultCode": 200,
  "serverTime": 1753369200000,
  "data": [
    {
      "fileCode": "F_xxx",
      "isApproved": 1,
      "approveSign": "...",
      "expireTime": 1753372800000
    }
  ]
}
```

- 永久条目的 `expireTime` 为 `null` 或缺省，客户端将两者均解析为永久。
- `expireTime` 与 `serverTime` 均为服务端 `System.currentTimeMillis()` 毫秒时间戳，同源同单位。

## 攻击向量覆盖

| 攻击手段 | 结果 | 机理 |
|---|---|---|
| 修改本机时间以延长 TTL | 拦截 | 剩余时间由后端 `expireTime - serverTime` 计算，本机时钟不参与 |
| 重启主机以重置 TTL | 拦截 | 恢复重放时现取后端剩余时间，扣减已流逝真实时间 |
| 重启并修改本机时间 | 拦截 | 两者均不影响后端时钟 |
| 反复停止/启动或重放 | 拦截 | 每次现取的剩余秒数单调递减 |
| 重启守护进程（不重启主机） | 拦截 | 内核单调时钟持续倒计时；触发重提交也仅取更小剩余 |
| 伪造 `dvagentd` 调 ioctl 传大 TTL | 拦截 | 内核校验 `CAP_SYS_ADMIN` 与 `dvagentd` 路径/SHA-256 |
| MITM/重放后端响应 | 依赖 TLS | 依赖客户端与后端间的 TLS 校验；通道阻断时 fail-closed |
| 断网阻止白名单失效 | 拦截 | 断网导致提交前取数失败（fail-closed）；内核中既有条目按单调时钟到期 |
| 主机挂起（suspend）冻结倒计时 | 部分受限 | 见下方技术限制 |

## 接口与数据结构摘要

- **内核 UAPI**（`trammel_dev.h`）：`trammel_ioctl_add_whitelist`、`trammel_ioctl_add_proc_whitelist`、`trammel_ioctl_add_proc_argv_whitelist` 均包含 `__u32 ttl_seconds`（`0` 为永久）。
- **CoreLib**：`TrammelClient::AddProcWhitelist` / `AddFileWhitelist` / `AddProcArgvWhitelist` 均显式接收 `uint32_t ttl_seconds`（无默认值）；`ResolveWhitelistTtlForFile` 实现五态判定；`AuditApprovalSubmitter::ReplayInstance` / `ReplayScope` 负责重放。
- **gRPC**（`proto/dvagent.proto`）：`WhitelistRequest` 与 `CreateInstanceRequest` 使用 `int64 expire_date_ms`；`InstanceInfo` 提供仅供展示的 `uint64 expire_at`。
- **本地数据库**：`audit` 文件项的 `expire_time` 与 `db::Instance::expire_at` 仅供展示，不参与内核下发。

## 已知技术限制

- **主机挂起（suspend）**：`ktime_get_seconds()` 在系统挂起期间暂停计数（`CLOCK_MONOTONIC` 而非 `CLOCK_BOOTTIME`）。在持续开机且未触发重放时，挂起时段会冻结倒计时；但期间进程无法运行，且重启/重放时仍按后端真实时间扣除。
- **后端期限校验与定时任务窗口**：后端仅校验 `expireDate != null && > 0`，过去日期校验目前位于客户端入口；`/api/instance/run` 依赖每日定时任务更新 `instance_status == 6`，存在定时窗口，运行时由内核白名单到期兜底。
- **后端提前撤销/缩短有效期**：修改后的 `expireTime` 在下次下发或重启重放时生效；已驻留内核的条目目前无周期性主动缩短重同步。
