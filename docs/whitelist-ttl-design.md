# 授权期限设计：后端权威时间 + 内核相对倒计时

给**安全域实例**与**应用白名单**增加**授权期限**：申请方给出一个绝对的截止日期
（`--expire-date 2026-07-30`，当日 23:59:59 前有效；不填 = 永久），到期后自动失效。
**文件导出申请没有期限**——后端对 `applyType=2` 不记录任何截止时刻，审核通过即永久有效。

核心约定一句话：

> **有效期的"还剩多少秒"由后端用它自己的可信时钟计算并下发；本地不保存任何时限状态；
> 每次把白名单提交内核前都向后端现取剩余秒数，再以相对秒数交给内核用单调时钟倒计时。**

这样既不受本机管理员改时间影响（时间来自后端），又能在机器重启后自动重提交并携带正确的剩余时间
（白名单不丢、无需重新授权）。

## 现状与动机

内核模块 `trammel_lkm`（[trammel_dev.h](../trammel_lkm/include/uapi/trammel_dev.h) 等）的白名单只存活于内核
内存链表，重启清空。用户态 `datasafebox-cmd-cli` 在机器重启后会自动恢复"运行中"实例并把其进程/文件
白名单重新下发进新加载的内核模块。引入 TTL 后有两条约束必须同时满足：

1. **管理员能改本地时间**，有效期判断绝不能依赖本机墙钟（`date -s` 回拨即可延长或永驻）。
2. **机器会重启**，且重启后实例要自动恢复——限时白名单也应当**随之自动恢复**、并按"已经过去的真实时间"
   缩短剩余有效期，而不是丢失、也不是重新给一份完整时限。

天然满足这两条的做法是把"还剩多少秒"交给一个**本机无法篡改的可信时钟**来算——系统里现成的可信方就是
**后端服务**。本产品的实例恢复本就依赖后端：`StartUserSession → InitializeApp` 需经 OpenBao JWT 登录解出
域库凭证才能挂载 LUKS（见 [dscc_bridge.cpp](../src/bridge/dscc_bridge.cpp) `SetServiceEndpoints` /
`kOpenBaoJwtRequired`）。因此"提交白名单前向后端取剩余时间"**不引入任何新的可用性依赖**——离线时实例本就
起不来，也就不需要白名单。

## 威胁模型

- **攻击者 = 本机管理员/root**，正是本产品（含 `disable rmmod` 自钉住）要约束的对象；"本机 root 能改时间/
  能重启"必须计入威胁模型，不豁免。
- 攻击者**能**：任意改墙钟、任意重启/关机/挂起、任何 root 操作。
- 攻击者**不能**：绕过内核 ioctl 门禁（`CAP_SYS_ADMIN` + DVAgent 二进制哈希校验，只有 hash 匹配的
  dvagentd 能调）；伪造或 MITM 与后端之间的通道（TLS + 证书校验/固定）——这与现有 ACL/鉴权模型**依赖同一
  条前提**，若此前提不成立，整套白名单/ACL 安全性本就已破，与 TTL 无关。
- **攻击目标**：让某条限时白名单在其到期后仍生效。

## 核心设计原则

1. **后端权威剩余时间。** 每条限时白名单的到期由后端用**自己的时钟**裁决：后端下发绝对到期时刻
   `expireTime`，同一次响应的信封里带着后端的"此刻" `serverTime`，剩余 = 两者相减。本机墙钟不进入
   任何环节 —— 减法的两个操作数都来自后端。
2. **内核只收相对秒数，用单调时钟自治倒计时。** 提交给内核的仍是相对 `ttl_seconds`
   （[common.h](../trammel_lkm/include/common.h) `ktime_get_seconds()`）。两次提交之间，内核**自主**按单调时钟
   到期、惰性回收，不需要持续联网。
3. **本地不保存时限，fail-closed。** 本地只有"哪些白名单该提交"（来自已同步的 ACL，本就存在），**不保存
   任何 TTL/剩余时间**。提交前现取；后端不可达或返回错误时**拒绝提交**（绝不回退到默认/完整 TTL）。

## 架构总览

| 层 | 职责 / 改动 | 状态 |
|---|---|---|
| 内核 `trammel_lkm` | ioctl 带相对 `ttl_seconds`；`ktime_get_seconds()` 单调计到期；到期惰性回收 | **已实现** |
| 后端服务 | 记录每条申请/实例的截止日期（`expireDate`）；按文件返回绝对到期时刻 `expireTime` | **已实现**（后端 `9287f37`） |
| 提交前取数（CoreLib） | 每次下发前重拉 `/api/instanceApply/files`，用同一响应的 `expireTime` 与信封 `serverTime` 算剩余；fail-closed | **已实现** |
| 重启恢复 | `RecoverInstance` 对该实例每条申请重拉后端后重提交（永久=0，已过期=跳过） | **已实现** |
| CLI `dv instance add-whitelist` / `create` | `--expire-date <日期>`（不填=永久；`create` 不填则默认 60 天并交互确认） | **已实现** |
| CLI `dv instance export` | 无期限参数，传 `--ttl`/`--expire-date` 直接报错 | **已实现** |
| gRPC `WhitelistRequest` / `CreateInstanceRequest` | `expire_date_ms`（绝对 epoch 毫秒），随申请上送后端 | **已实现** |

## 数据与时间模型

- **申请时**：申请人经 `dv instance add-whitelist --expire-date 2026-07-30` 提交一个**绝对截止日期**。
  客户端把它按 **UTC+8** 解析成当日 23:59:59 的 epoch 毫秒（`utils::ParseExpireDateToMs`），作为
  `expireDate` 上送并**记录在后端**；不填则不带该字段，后端读作永久。
- **无需"锚定"**：截止时刻由申请方直接给出，后端原样落库（`instance_apply.expire_date` /
  `domain_instance.expire_date`，`NULL` = 永久），审批时不需要再算。
- **时区钉死在 UTC+8，不跟随本机**：把"2026-07-30 这一天"翻译成一个时刻必须选定某个时区。
  后端 `spring.jackson.time-zone=GMT+8`，业务侧说的"7 月 30 日"就是北京时间的那一天，因此客户端
  用固定偏移 `utils::kExpireDateUtcOffsetSeconds`（+8h）而**不是 `Qt::LocalTime`**。跟随本机时区
  会让同一条命令在 UTC 主机上把截止时刻整体推后 8 小时（`2026-07-30` 变成北京时间 7 月 31 日
  07:59:59），在 UTC-5 主机上又提前，同一份运维脚本在不同机器上给出不同的授权期限。
  展示侧（`utils::FormatExpireDate` / `instance_commands::FormatExpireAt`）同样按 UTC+8 渲染
  并标注时区，否则用户在非 UTC+8 机器上会看到一个与自己填的日期对不上的时刻。
- **时区不参与到期判定**：它只决定"我申请的是哪一天"。判定始终是后端 `expireTime` 与同一响应
  `serverTime` 相减，改本机时区/时钟改不了"已经申请下来的授权还剩多久"。
- **实例与随附白名单共用一个日期**：`/api/instance/create` 只有一个 `expireDate` 字段，后端把它同时写进
  `domain_instance.expire_date` 与随附主程序白名单的 `instance_apply.expire_date`。因此 `dv instance create`
  只提供一个 `--expire-date`，无法为两者分别设期限。
- **下发路径无本地状态**：客户端要提交某条白名单时，向后端**现取** `expireTime` + `serverTime`；
  内核只持有相对倒计时。本地库里那份 `expire_time` 只喂给 `dv instance show` 之类的展示，
  下发时一律不读 —— 它不在 `approve_sign` 覆盖范围内，读它等于把续期开关交给本机 root。

客户端的五态判定（`ResolveWhitelistTtlForFile`）：

```
响应里有该 fileCode，但无 expireTime / == 0  -> 提交 ttl_seconds = 0（永久）
expireTime - serverTime >= 1000ms            -> 提交 ttl_seconds = ceil(差值/1000)
expireTime - serverTime <  1000ms            -> 已到期，跳过、不提交
有 expireTime 但响应没有 serverTime          -> fail-closed，跳过（绝不当作永久）
响应里根本没有该 fileCode                    -> fail-closed，跳过（绝不当作永久）
```

最后一条是"本地不可续期"性质的关键：**"后端没提这个文件"必须与"后端说它是永久的"严格区分**。
两者若合并，任何让某行不出现在响应里的手段（`data` 为空数组、把本地 `file_code` 改成对不上）
都能把限时条目复活成永久条目。

"响应里有该 fileCode 但无 `expireTime`" 同时是后端字段上线前的兼容路径：那时所有条目都按永久
处理，与改动前行为一致。

## 下发流程（审批 / 启动 / 重启恢复 统一一条）

无论触发点是"审批通过首次下发"、"实例启动"，还是"机器重启后自动恢复"，走的是**同一条**逻辑：

```
对某个待下发的申请 A（applyCode 来自本地 audit，只用来知道"有哪些申请"）：
  resp = POST /api/instanceApply/files { applyCode: A }   # 鉴权 + TLS
  if resp 失败/不可达:  整个申请都不提交（fail-closed），记日志，下一轮重试
  对 resp 里每个已审批通过、且 approveSign 验签通过的文件 F：
      ttl = ResolveWhitelistTtl(F.expireTime, resp.serverTime)   # 上一节的四态
      永久     -> ioctl 提交 F, ttl_seconds = 0
      限时     -> ioctl 提交 F, ttl_seconds = 剩余秒数
      已过期   -> 跳过
      无时钟   -> 跳过（fail-closed）
```

要点：
- **重启后自动重提交**：机器重启→内核清空→`RecoverInstance` 对该实例每条申请跑上面这条→携带的是后端此刻
  算出的剩余秒数，已把"关机+运行"经过的真实时间扣掉。于是**白名单不丢**，且到期时刻严格跟随后端截止时刻。
- **改本地时间无效**：剩余秒数由 `expireTime - serverTime` 得出，两个操作数都来自后端，本地时间无论怎么改
  都不参与。
- **不会因重放而续期**：每次提交现取的剩余只会随真实时间单调变小；反复停止/启动/重启只会让它更小，
  永远逼近后端截止时刻，不可能拉长。
- **两次提交之间**：不需要持续联网，内核用单调时钟按上次拿到的剩余自主到期。
- **守护进程单独重启**（挂载完好）走 `RecoverInstance` 的快速返回分支，不重放 —— 内核未清空，倒计时自然延续。

## 后端接口契约

**不需要新增"取服务器时间戳"接口**：后端 `Result` / `ResultList` 信封本来就带
`serverTime`（`System.currentTimeMillis()`，毫秒），而提交内核前必调的
`/api/instanceApply/files` 正是权威接口 —— 权威时间与权威到期时刻**同一次往返拿到**，
客户端无需外推时钟、也无需判断样本是否新鲜。

沿用现有 `{ "resultCode": 200, "serverTime": ..., "resultDesc": "...", "data": ... }` 信封与
`token` 请求头鉴权。**必须走 TLS 且客户端校验/固定证书**（威胁模型：本机 root 可改
DNS/hosts/iptables、可能向系统信任库注入 CA）。

### 请求侧（申请级）

```
POST /api/instanceApply/create
{
  "applyType": 1,                 # 1 进程白名单 / 2 文件导出
  "applyReason": "...",
  "instanceCode": "I_xxx",
  "expireDate": 1785455999000,    # 绝对截止时刻，epoch 毫秒；缺省 = 永久
  "instanceApplyFileList": [...]
}

POST /api/instance/create         # 一个值同时作用于实例与随附主程序白名单
{ ..., "expireDate": 1785455999000, "instanceApplyFileList": [...] }
```

- **缺省而非 0 表示永久**：后端判的是 `expireDate != null && > 0`，客户端在永久时**不发送该字段**，
  让"永久"只有一种表达方式。
- **`applyType=2`（文件导出）不接受期限**：后端 `InstanceApplyServiceImpl` 显式跳过导出申请的
  `expireDate`，客户端因此根本不发；CLI 侧对 `--ttl`/`--expire-date` 直接报错，避免使用者
  误以为申请到的是限时导出权限。
- **`expireDate` 独立于 `instanceApplyFileList`**：实例本身也有期限，所以不带白名单的
  `instance/create` 同样要发这个字段（早期实现把它嵌在"有白名单才发"的分支里，是错的）。

> **历史坑**：`bfe1f02` 起客户端发的是 `ttlSeconds`（相对秒），而后端 `9287f37` 落地的是
> `expireDate`（绝对毫秒）。Spring 默认不开 `FAIL_ON_UNKNOWN_PROPERTIES`，`ttlSeconds` 被静默
> 丢弃、`expire_date` 恒为 `NULL`，**期间所有申请实际都存成了永久**。本次改动同时修复了这个断链。

### 响应侧（新增字段，每个文件）

```
POST /api/instanceApply/files
响应：{ "resultCode": 200, "serverTime": 1753369200000, "data": [ ... ] }
data[i]:
  {
    "fileCode":    "F_xxx",
    "isApproved":  1,
    "approveSign": "...",
    "expireTime":  1753372800000   # 新增：绝对到期时刻，epoch 毫秒；0 或缺省 = 永久
  }
```

- `expireTime` 就是申请时给的 `expireDate` 原样回吐；永久的行回 `null`（**不是 0**，
  后端 VO 上没有 `@JsonInclude(NON_NULL)`，字段会带着 null 出现在响应里）。
  客户端必须把"缺省"与"显式 null"都读成永久——`ParseExpireTimesByFileCode` 与
  `dscc::ParseOptionalExpireTimeMs` 都按此实现。
- `expireTime` 与 `serverTime` 必须**同源同单位**（都走 `System.currentTimeMillis()`）。
  客户端不解析 `approveTime` 那种本地时区字符串 —— 现有 `ParseDateTimeString` 按 UTC 解析
  会产生 8 小时偏差。
- 建议 `instanceApply/listAudit`、`instanceApply/syncChanges` 的 file 行也带上 `expireTime`，
  客户端用于 `dv instance show` / `dv audit whitelist-detail` 的展示（**仅展示**，见下节）。
- 剩余秒数由客户端用 `expireTime - serverTime` 得出，两个值都来自同一次响应，本机时钟
  不参与任何环节。

## 攻击向量覆盖分析

| 攻击手段 | 是否被挡住 | 机理 |
|---|---|---|
| 改本地时间以延长 TTL | ✅ | 剩余时间来自后端时钟，本地时间不参与任何计算 |
| 重启以重置 TTL | ✅ | 后端截止时刻不因重启改变；恢复时取到的是更小的剩余 |
| 重启 + 改时间 | ✅ | 两者都不影响后端时钟 |
| 停止→启动 / 反复重放刷新 | ✅ | 每次现取的 `remaining` 只随真实时间单调变小，无法拉长 |
| 杀掉并重启守护进程（不重启机器） | ✅ | 内核未清空、按单调时钟继续；若触发重提交也只会取到更小 remaining |
| 伪造 dvagentd 直接调 ioctl 传大 TTL | ✅ | 内核只认 hash 校验的 dvagentd（`CAP_SYS_ADMIN`+DV 哈希） |
| MITM/重放后端响应以注入大 remaining | ✅（依赖） | TLS + 证书校验/固定；与现有 ACL 通道同一前提。阻断通道→fail-closed，不会放行 |
| 断网使白名单不失效 | ✅ | 断网→提交前取数失败→fail-closed 不提交；已在内核的条目仍按单调时钟到期 |
| 挂起（suspend）冻结倒计时 | ⚠️ 部分 | 仅在"机器持续开机且不重提交"时，内核单调时钟暂停；见下节，非无限使用漏洞 |

## 接口 / 数据变更一览

| 位置 | 改动前 | 改动后 |
|---|---|---|
| ioctl struct（`trammel_dev.h`） | 无 ttl | 末尾 `__u32 ttl_seconds`（相对秒） |
| `TrammelClient::AddProcWhitelist` / `AddFileWhitelist` | 无 ttl | 新增 `uint32_t ttl_seconds`，**刻意不给默认值**：逼每个下发点显式决策，防新增路径静默退回永久 |
| CLI `dv instance add-whitelist` | `--ttl <有效期>`（相对时长） | `--expire-date <日期>`（绝对日期，两种写法）；旧参数报错 |
| CLI `dv instance export` | `--ttl <有效期>` | **删除**；传 `--ttl`/`--expire-date` 报错，审核通过即永久 |
| CLI `dv instance create` | `--whitelist-ttl <有效期>` | `--expire-date <日期>`，同时作用于实例与随附白名单；不填默认 60 天 + 交互确认 |
| CLI `dv instance list` / `show` | 无实例期限展示 | 新增"授权期限"列/行；`show` 的导出表删掉"有效期至" |
| gRPC `WhitelistRequest` / `CreateInstanceRequest` | `ttl_seconds`（uint32 相对秒） | `expire_date_ms`（int64 绝对毫秒）；旧 tag 3 一律 `reserved` |
| gRPC `ExportRequest` | `ttl_seconds` | **删除**（tag 3 `reserved`） |
| gRPC `InstanceInfo` | 无到期 | 新增 `expire_at`（epoch 毫秒，0=永久），仅供展示 |
| 后端 | 无到期概念 | 请求收 `expireDate`；`/files` 每文件回 `expireTime` |
| 本地持久层 | —— | audit 文件对象新增 `expire_time`、`db::Instance` 新增 `expire_at`，**均仅供展示**；下发路径一律现取后端，不读它们 |

**为什么下发不读本地 `expire_time`**：`approve_sign` 只覆盖 `file_hash`，不覆盖到期时刻。
若下发时从本地 `domain.db` 读到期时刻，本机 root 改库即可续期 —— 正是本需求要挡的。
因此 `AuditApprovalSubmitter` 把 `expireTime` / `serverTime` **直接从响应体传进提交函数**
（`ExpireTimeByFileCode`），不经数据库中转；落库那份只喂给 `dv instance show`。

**ABI 提示**：ioctl 结构体变大导致 `_IOW` 编码的 ioctl 号改变，内核模块与调它的 CoreLib 必须一起重编重部署；
旧调用方发旧号命中内核 `default: -ENOTTY`，属安全失败。

## 安全性与部署考量

- **可用性与 fail-closed 的一致性**：提交白名单前的后端取数失败即拒绝提交。这与现状一致——实例恢复本就需要
  OpenBao/后端在线，离线时实例起不来、无白名单可提交。因此新增的取数不引入新的"离线不可用"面；只需保证
  取数失败有重试与清晰审计，避免"实例起来了但白名单迟迟没提交"的静默窗口。
- **后端通道完整性是承重前提（与 ACL 共享）**：`remaining` 的可信度依赖"本机 root 无法 MITM/伪造后端响应"。
  这要求后端调用**强制 TLS 且校验证书（建议固定证书/私有信任锚，不采信系统信任库）**——因为本机 root 可注入
  系统 CA。此前提本就是 ACL（决定"放行哪些文件"）可信的前提，TTL 直接继承，不是新增信任假设。
- **挂起（suspend）语义**：两次提交之间内核用 `CLOCK_MONOTONIC`，不计 suspend；攻击者可挂起冻结剩余、推迟
  使用，但拿不到超过截止时刻的**活动**时间，且任一次重提交/重启都会把它拉回后端真实剩余。非无限使用漏洞。
- **撤销/续期的传播**：`remaining` 每次现取，故后端侧的撤销（改小/清零）或续期（改大）会在下次提交/重启时
  生效；若要更快传播到"已在内核里、正在倒计时"的条目，可加一个低频重同步（现取 remaining 并重下发），可选。
- **自钉住与重启**：模块 `disable rmmod` + 自钉住，清空内核 trammel 状态只能靠真正重启，无 rmmod→reload
  重置旁路；重启后由后端权威剩余时间重建，语义闭合。

## CoreLib（`data-safebox-core`）落地位置

| 文件 | 作用 |
|---|---|
| `dscc/core/daemon/whitelist_ttl.h/.cpp` | 纯函数：`ParseServerTimeMs`（信封 `serverTime`）、`ParseExpireTimesByFileCode`（响应行 `expireTime`）、`ResolveWhitelistTtl`（四态：永久 / 限时 / 已过期 / 无服务器时间→fail-closed） |
| `dscc/core/daemon/audit_approval_submitter.cpp` | `RefreshScope` 拉 `/files` 后把 `serverTime` + `expireTime` 直接传给 `SubmitApprovedForScope`；已过期跳过、无服务器时间 fail-closed，两者都不置 `kernel_submitted`，下一轮可重来 |
| 同上 `ReplayInstance` / `ReplayScope` | 重启恢复与移除回滚共用的重放入口：本地库只回答"有哪些申请"，逐 applyCode 重拉后端，忽略 `kernel_submitted`（内核已空），完成后 `ReplayFinished` 自毁 |
| `dscc/core/ops/op_task_instance.cpp` | `FinishRecoverInstance` 调 `ReapplyInstanceWhitelistToKernel`（异步 best-effort，不阻塞 `InstanceRecovered`）；`RemoveWhitelistFromInstance` 的失败回滚改走 `ReapplyApplyWhitelistToKernel`，不再本地直接 re-add（那会把限时条目变永久） |
| `dscc/core/kernel/trammel_client.*` | `AddProcWhitelist` / `AddFileWhitelist` 带 `ttl_seconds` 写进 ioctl |
| `dscc/core/net/updater/audit/audit_record_merge.cpp` | `expireTime` → 本地 `expire_time`，**仅供展示** |

**启动路径说明**：`dv instance start` 只注册内核域、不重放白名单（既有行为，本次未改）；
白名单在审批消息到达时由 `AuditApprovalSubmitter` 下发，重启后由 `RecoverInstance` 重放。

## 开放问题

- **后端不校验 `expireDate` 的合理性**：只判 `!= null && > 0`，既不拒绝过去的日期，也没有上限。
  客户端已拒绝早于今天的输入，但那只是易用性防线——如需产品级封顶（如最长 N 天），要在后端落库处钳制。
- **`/api/instance/run` 存在最长约 24h 的过期窗口**：它只检查 `instance_status == 6`，而该状态由每日
  02:30 的 `AuthorizationExpireScheduleTask` 设置；审批路径 `doApproveInstance` 已直接比对 `expire_date`，
  建议 `runInstance` 比照处理。客户端侧有内核白名单到期兜底（主程序仍跑不起来），故未在本次改动中绕过。
- **API 文档 `expireTime` 的 `0=永久` 描述与实现不符**：代码发的是 `null`，`index.html.md` 十余处需订正。
- **撤销的实时性**：后端改小/清零 `expireTime` 会在下次提交或重启时生效；若要更快传播到"已在内核里、
  正在倒计时"的条目，需加一个低频重同步（可选，未实现）。

## 验证清单

### 已完成（自动化）

1. **内核**：4.15–7.0 内核头下编译通过；`dummy_dvagent add-whitelist <f> <hash> 5` 验证 5 秒后失效、
   `ttl=0` 永久。
2. **CoreLib 单测**（`gtest_whitelist_ttl.cpp`）：无到期→永久；有到期无 `serverTime`→fail-closed；
   剩余 <1s→已过期；秒数向上取整；超 `__u32` 钳位。
3. **CoreLib 集成测试**（`gtest_audit_approval_submitter.cpp`）：`/files` 返回 `serverTime`+`expireTime`
   → 内核收到的 `ttl_seconds` 正确；已过期不下发且不置 `kernel_submitted`；缺 `serverTime` 不下发。
4. **恢复重放**（`gtest_op_task_recover_instance.cpp`）：重启恢复逐申请重拉 `/files`，限时条目带剩余秒数、
   无到期条目 `ttl=0`；伪造签名仍被拒。
5. **移除回滚**（`gtest_op_task_remove_whitelist.cpp`）：服务端拒绝移除后，条目按重拉到的剩余秒数恢复，
   而非变成永久。
6. **CLI 合约**（`cli_contract_smoke.cpp`）：`--expire-date` 的两种日期写法等价、边界落在当日 23:59:59、
   闰日判定、过去日期与旧 `--ttl` 写法被拒、失败时出参归零；默认 60 天期限的取值；
   **时区钉在 UTC+8**（断言外部独立算出的 epoch 常量，实测 `TZ=UTC` / `Asia/Shanghai` /
   `America/New_York` / `Pacific/Kiritimati` 四种机器时区下解析结果完全一致）。
7. **`expireTime: null` 兼容**（`gtest_common.cpp` `ParseOptionalExpireTimeTreatsNullAsPermanent`）：
   缺省与显式 null 都读作永久，present-but-garbled 仍然失败。

### 待真机验证

8. `dv instance add-whitelist <实例> -p /usr/bin/head --expire-date <今天>` → 审批通过 → `dmesg` 核实内核
   收到的 ttl 是"距今日 23:59:59 的剩余秒数"；到点后该进程写入重新被拦。
9. **改本地时间**（`date -s` 大幅前后调）后重复上一步：下发的 ttl 不受影响。
10. **机器重启**：日志出现 `recover: replaying whitelist to kernel`，每条申请一次 `/api/instanceApply/files`，
   下发 ttl 比上次更小；永久条目以 `ttl=0` 恢复。
11. **重启 + 改时间 / 反复停止启动**：提交到内核的 `ttl_seconds` 只单调变小，无法拉长。
12. **断网/后端 502**：恢复时 fail-closed 不下发，日志有 `whitelist TTL: no server time` 告警。
13. **后端撤销/续期**：改后端 `expireTime` 后，下次提交/重启按新值生效。
14. `dv instance show --section whitelist` / `dv audit whitelist-detail` 正确显示"有效期至"与"永久"。
