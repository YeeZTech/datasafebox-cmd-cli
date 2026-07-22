# 白名单有效期（TTL）设计：抗时间篡改、抗重启重放的全链路方案

给进程白名单、文件白名单增加**可选有效期**（`ttl=0` 永久；`ttl>0` 从生效起 N 秒后自动失效，
最小粒度为秒）。核心约定一句话：

> **有效期只由内核的单调时钟计量；限时白名单一旦下发就再也不被任何自动路径刷新或重下发；
> 机器重启会销毁（而非续期）限时白名单。**

这三条合起来，使得"利用改本地时间 + 重启让白名单永不失效"在**主动使用时间**这个意义上不可能实现。

> **本文档废弃了早期"持久化 `expire_at` 墙钟绝对时间、每次重放用 `remaining = expire_at - now()`
> 重新下发"的方案。** 那套方案把信任锚点交回给了本机墙钟——而改墙钟、触发重放正是攻击者能做的操作，
> 因此从根上不成立。下文不再保留它。

## 现状与动机

内核模块 `trammel_lkm`（[trammel_dev.h](../../dev/trammel_lkm/trammel_dev.h) 等）中的白名单原本
**添加即永久**，只存活于内核内存链表，重启清空。用户态 `datasafebox-cmd-cli` 已实现"开机后自动恢复
安全域实例、并把其进程/文件白名单重新下发进新加载的内核模块"。在此基础上引入 TTL，暴露两个必须正面
处理的问题：

1. **管理员能改本地时间**，所以有效期判断**绝不能依赖墙钟**，否则 `date -s` 回拨即可延长或永驻。
2. **机器会重启**，重启后自动恢复会重新下发白名单——若此时给限时白名单一个"全新的完整 TTL"，
   等于**重启即续期**，可无限重启无限使用。而且重启不是瞬时的（可关机一周再开），"已用时间该算多少、
   要不要算上关机时长"本身就无法用本机时钟可信地回答。

本方案的选择是：**不去持久化"已用时间"、也不试图跨重启续期**，而是让限时白名单的寿命完全绑定在
"一次连续的内核会话"内——重启即销毁、只能重新申请。以简单、可证明安全换取"限时白名单不跨重启存活"
这一可用性代价（见[安全性与部署考量](#安全性与部署考量)）。

## 威胁模型

- **攻击者 = 本机管理员/root**，正是本产品（含 `disable rmmod` 自钉住）要约束的对象——数据防泄漏
  场景下本机操作者往往就是被限制的人，因此"本机 root 能改时间/能重启"**必须**计入威胁模型，不豁免。
- 攻击者**能**：任意修改墙钟（`date -s`/`hwclock`/停 `chronyd`）、任意重启/关机/挂起、执行任何
  root 操作。
- 攻击者**不能**：绕过内核 ioctl 门禁（`CAP_SYS_ADMIN` + DVAgent 二进制哈希校验，只有 dvagentd 能调）；
  在缺少 OpenBao 域密钥时读写加密的本地域库 `domain.db`；伪造服务端权威的审批/ACL。
- **攻击目标**：让某条限时白名单在其 TTL 之后仍然生效（理想是永不失效）。

## 核心设计原则

1. **只用单调时钟（相对时间），墙钟不进入任何环节。** 内核用 `ktime_get_seconds()`
   （`CLOCK_MONOTONIC`，见 [common.h](../../dev/trammel_lkm/common.h)）从下发那一刻起倒计时；
   用户态下发的是**相对秒数 `ttl_seconds`**，从不下发/不计算任何绝对时间。改墙钟无处着力。
2. **一次下发，永不自动刷新。** 一条限时白名单在其生命周期内只被下发内核一次（首次激活时），
   之后**任何自动路径**（开机恢复 `RecoverInstance`、实例启动 `StartInstance`、守护进程重启后的
   reconcile）都**不得**再次下发它、更不得用刷新后的 TTL 覆盖它。续期只能走一次**新的审批**。
3. **重启即销毁。** 机器重启内核清空，限时白名单随之消失；恢复流程**不重新下发**限时白名单，只重新
   下发永久（`ttl=0`）白名单。于是重启对攻击者永远是"丢失"而非"续期"。

## 架构总览

| 层 | 职责 / 改动 | 状态 |
|---|---|---|
| 内核 `trammel_lkm` | ioctl 带 `ttl_seconds`；`ktime_get_seconds()` 单调计到期；到期惰性回收 | **已实现** |
| 内核（可选加固） | re-add 不得**延长**已有条目的到期时刻（取更早的），防止上层误重放导致续期 | 待评估 |
| 持久化（加密 `domain.db` / 服务端 ACL） | 每条白名单记录 `ttl_seconds` + 生命周期状态 + `activation_boot_id` | 待实现，闭源 CoreLib |
| 首次激活下发 | 限时白名单在"实例运行 + 审批通过"首次同时成立时下发一次，全 TTL | 待实现，闭源 CoreLib |
| 恢复 / 启动 / reconcile | 对限时白名单：**只在 PENDING 时下发**；已激活的一律不再下发（跨重启的判为失效） | 待实现，闭源 CoreLib |
| CLI `dv instance add-whitelist` | 新增 `--ttl <秒>`（申请人提交时填，0/不填=永久） | 待实现 |
| gRPC `WhitelistRequest` | 新增 `ttl_seconds` 字段透传 | 待实现 |

## 各层详细设计

### 内核层（已实现）

- ioctl 结构体（[trammel_dev.h](../../dev/trammel_lkm/trammel_dev.h)）末尾 `__u32 ttl_seconds`，`0`=永久；
  条目结构体带 `time64_t expire_at`，由 `ktime_get_seconds()` 换算（单调 uptime）。
- 检查路径（[whitelist.c](../../dev/trammel_lkm/whitelist.c)、[syscall.c](../../dev/trammel_lkm/syscall.c)）
  对到期条目不命中并在持锁遍历时 `list_del`+`kfree` 惰性回收。
- **重启即清空**：白名单只在内核内存，模块自钉住（`disable rmmod`）不可卸载，因此内核 trammel 状态
  被清空 **当且仅当** 机器真正重启——这正是本方案"重启即销毁"和下文用 `boot_id` 做判据的基础。
- **可选加固（防御纵深）**：当前实现中 re-add 同一条目会**刷新**到期时刻（为"续期/提升为永久"设计）。
  若要在内核层再兜一道底，可改为 re-add **只能缩短不能延长**（取 `min(旧 expire_at, 新 expire_at)`），
  这样即便上层出现误重放也无法续期；代价是"续期"必须改由显式 remove+add 表达（进程白名单已有 remove
  ioctl；文件白名单目前无，需评估是否补）。默认不改，主防线在用户态原则 2。

### 白名单生命周期状态机（本方案的核心）

每条**限时**白名单在持久层（加密 `domain.db` / 服务端 ACL）维护三态，外加一个下发时记录的启动会话标识：

```
状态：  PENDING（已审批，尚未激活）
        ACTIVE（已在某次内核会话中下发，记录 activation_boot_id）
        EXPIRED（已消耗/因重启失效，不再下发）
字段：  ttl_seconds(>0)、state、activation_boot_id

boot_id 取自 /proc/sys/kernel/random/boot_id：
  每次机器启动变化一次、同一次启动内稳定、跨守护进程重启不变。
  由于 trammel 模块开机加载且自钉住不卸载，
  "boot_id 变化" 当且仅当 "内核 trammel 状态被清空"。
```

**唯一的全 TTL 下发点 = `PENDING → ACTIVE` 跃迁**：当某条限时白名单**首次**满足"实例运行中 + 审批通过"，
下发内核（`ttl_seconds` 为全值），置 `state=ACTIVE`、`activation_boot_id=当前 boot_id`。此后不再是 PENDING，
故全 TTL 下发在其生命周期内只发生一次。

### 下发决策表

对每条白名单，在各路径下的处理：

| 路径 / 场景 | 永久（`ttl=0`） | 限时 `PENDING` | 限时 `ACTIVE`（boot_id 相同） | 限时 `ACTIVE`（boot_id 不同） |
|---|---|---|---|---|
| 审批通过 / 首次激活 | 下发 | **下发（全 TTL）→ ACTIVE** | —（已激活） | —（已激活） |
| 实例启动 `StartInstance` | 下发 | 下发（全 TTL）→ ACTIVE | **不下发**（内核里还在，继续倒计时） | **不下发**，置 EXPIRED |
| 开机恢复 `RecoverInstance` | 下发 | 下发（全 TTL）→ ACTIVE | **不下发** | **不下发**，置 EXPIRED |
| 守护进程重启后 reconcile | 下发 | 下发（全 TTL）→ ACTIVE | **不下发** | **不下发**，置 EXPIRED |

关键点：
- **`ACTIVE` 且 boot_id 相同** = 仍在同一次内核会话，内核里那条要么还在倒计时、要么已被惰性回收；
  两种情况都**绝不能重下发**（重下发=续期或复活）。守护进程单独重启（内核未清空）走的正是这一格 → 天然不续期。
- **`ACTIVE` 且 boot_id 不同** = 机器重启过、内核已清空 → 判为 `EXPIRED`，**不重下发**。这就是"重启即销毁"。
- **`PENDING`** 才允许全 TTL 下发——它代表一条从未激活过的白名单，是合法首次激活；要进入 PENDING 必须有
  一次**新审批**（服务端/域创建者控制），攻击者无法自行制造，故不构成重置通道。

> 说明：限时白名单的倒计时从**首次激活**起算，而非审批时刻——审批后若一直不启动实例，倒计时不开始；
> 一旦激活便单调倒计时、不可重置。这是刻意与墙钟解耦后的语义，对外承诺应表述为"授予 N 秒**运行时间**"
> 而非"到某个日期为止"。

### 元数据可信性（补齐漏洞 ③）

上表的判据（`ttl_seconds`、`state`、`activation_boot_id`）是安全的**承重点**：若攻击者能把一条限时
白名单在本地伪装成 `ttl=0` 永久、或把 `ACTIVE` 改回 `PENDING`，恢复逻辑就会不断重下发它 = 永不失效。
因此这些字段**必须**存放在攻击者伪造不了的位置：

- 本地 `domain.db` 由 WCDB 加密，密钥经 OpenBao 解出、不以明文落盘（见
  [dscc_bridge.h](../src/bridge/dscc_bridge.h) 关于 domain.db 的说明），本机 root 无法直接篡改；
- 审批/ACL 是**服务端权威**，本地只是缓存。恢复时用于判定"是否限时"的 `ttl_seconds` 应以服务端 ACL /
  加密库为准，不采信任何攻击者可写的明文文件。

## 攻击向量覆盖分析

| 攻击手段 | 是否被挡住 | 机理 |
|---|---|---|
| 改本地时间以延长 TTL | ✅ | 内核用单调时钟，整条链路不读墙钟，无处着力 |
| 重启以重置 TTL | ✅ | 内核清空 + `ACTIVE`(旧 boot_id) 判为 EXPIRED、不重下发 → 重启只销毁 |
| 重启 + 改时间 | ✅ | 重启已销毁，时间无关 |
| 停止→启动实例以刷新 TTL | ✅ | 已激活的限时白名单在 start 路径一律不重下发（原则 2 + 决策表） |
| 杀掉并重启守护进程（不重启机器） | ✅ | 内核未清空、boot_id 不变 → 落在"`ACTIVE` 且 boot_id 相同=不下发"格，倒计时继续 |
| 篡改本地元数据把限时伪装成永久/重置为 PENDING | ✅（依赖） | 判据取自加密 domain.db / 服务端 ACL，本机 root 伪造不了（见上节） |
| 挂起（suspend）冻结倒计时 | ⚠️ 部分 | 见下节：只能推迟使用、拿不到更多**活动**时长，非无限使用漏洞 |

## 接口 / 持久化变更一览

| 位置 | 改动前 | 改动后 |
|---|---|---|
| ioctl struct（`trammel_dev.h`） | 无 ttl | 末尾 `__u32 ttl_seconds`（已实现） |
| gRPC `WhitelistRequest`（`proto/*.proto:249`） | `instance_code` / `file_path` | 新增 `ttl_seconds`（int64，0=永久） |
| CLI `dv instance add-whitelist` | `<实例> -p <路径> [--reason]` | 新增 `[--ttl <秒>]` |
| 持久层白名单记录（加密 domain.db / 服务端） | 无到期概念 | `ttl_seconds` + `state(PENDING/ACTIVE/EXPIRED)` + `activation_boot_id` |

**ABI 提示**：ioctl 结构体变大导致 `_IOW` 编码的 ioctl 号改变，内核模块与调用它的 CoreLib 必须**一起
重编重部署**；旧调用方发旧号命中内核 `default: -ENOTTY`，属安全失败而非误放行。

## 安全性与部署考量

- **可用性代价（本方案的核心权衡，需明确接受）**：限时白名单**在架构上不跨重启存活**。一条合法批准的
  长时限（如 30 天）白名单会在任意一次重启（内核升级、断电、崩溃）中途永久失效，用户须重新申请。
  这是 fail-closed，安全但对长时限授权不友好；对小时级短时限完全可接受。若未来出现"限时白名单必须扛过
  重启"的硬需求，本方案给不了——只能引入**可信外部时间源**：服务端权威剩余时间（reconcile 时问服务端
  还剩多少秒、离线时拒绝续期），或 TPM 单调计数器/NVRAM（重启不重置、OS 不可回拨）。注：现有 TPM 代码
  （[setup.c](../../dev/trammel_lkm/setup.c) `FT_ENABLE_TPM`）只做 PCR extend/read 给 DVAgent 自身做完整性
  度量，**无可复用的计时/计数器能力**，接 TPM 计数器属新工作且仅对带 TPM 的机器生效。
- **挂起（suspend）语义**：`ktime_get_seconds()` 是 `CLOCK_MONOTONIC`，不计入 suspend 时长，攻击者可挂起
  冻结剩余 TTL、推迟使用；但**拿不到超过原始 TTL 的活动使用时间**，不构成无限使用。若"N 秒"必须按墙钟
  寿命理解，可改用 `CLOCK_BOOTTIME`（`ktime_get_boottime_seconds`，需处理 4.15 兼容）——它计 suspend 但仍
  不计关机时间，与"重启即销毁"自洽。默认保持 `CLOCK_MONOTONIC`。
- **自钉住与重启的关系**：模块 `disable rmmod` + 自钉住，使"清空内核 trammel 状态"只能靠真正重启，
  攻击者没有 rmmod→reload 的重置旁路；同时也正因如此，守护进程单独重启时内核倒计时得以延续（决策表中
  "boot_id 相同"格）。二者一致。

## 需在闭源 CoreLib 核实 / 改动的集成点（补齐漏洞 ②）

以下均位于预编译的 `lib/libdv_cli_core.a`（`instance_whitelist_utils.cpp.o` 等），需拿到 SDK 源码后落地：

1. `AddFileWhitelistByIoctl` / `AddProcWhitelistByIoctl` 的调用者，改为遵循[下发决策表](#下发决策表)：
   区分"首次激活（PENDING→ACTIVE，全 TTL）"与"恢复/启动重放（限时一律不重下发）"。
2. `UpdateWhitelistFromAcl(DomainInstance&, vector<ApplyFile>)`：ACL→内核同步入口，须携带并落地
   `ttl_seconds/state/activation_boot_id`，且对已激活的限时项跳过。
3. **核实** `RecoverInstance` 在"挂载完好即幂等空操作"（[dvagent_service.cpp:543-546](../src/daemon/dvagent_service.cpp#L543)、
   [dscc_bridge.h:88-90](../src/bridge/dscc_bridge.h#L88)）时，确实**不**重加任何白名单——这是守护进程单独重启
   不续期的前提。
4. 持久层（WCDB `Database`）白名单表新增 `ttl_seconds/state/activation_boot_id` 列；存量永久白名单
   默认 `ttl=0/state=ACTIVE`，向后兼容、无需迁移。

## 开放问题

- **SDK 源码仓库路径待提供**：上节集成点均由 `nm -C lib/libdv_cli_core.a` 反查符号确认存在，但无源码，
  具体调用参数、表结构、`RecoverInstance` 是否重推白名单都需核实。
- **是否加内核层防御纵深**（re-add 只能缩短不能延长）：需连带决定"续期"如何表达（新审批 vs 显式
  remove+add；文件白名单是否补 remove ioctl）。
- **是否需要全局 TTL 上限**：当前申请人可填任意 `--ttl`；如需封顶（如最长 30 天），应在服务端审批/换算处
  钳制，而非 CLI 或内核。
- **`--ttl` 输入格式**：默认按秒（与内核 ioctl 粒度一致）；是否支持 `1h`/`7d` 友好写法在 CLI 本地转秒，
  纯体验决策，不影响正确性。

## 验证清单

1. 内核部分（**已完成**）：4.15–7.0 内核头下编译通过；`dummy_dvagent add-whitelist <f> <hash> 5` 验证 5 秒
   后失效、`ttl=0` 永久、重复添加刷新到期时间（若采纳内核加固则改为不延长）。
2. `dv instance add-whitelist <实例> -p <路径> --ttl 3600` → 审批通过并激活 → 核实持久层记录
   `state=ACTIVE`、`activation_boot_id=当前 boot_id`、`ttl_seconds=3600`。
3. **停止→启动实例**：核实启动路径对该已激活限时项**不重下发**（内核里的 `expire_at` 不被推后）。
4. **杀掉并重启 dvagentd（不重启机器）**：核实 boot_id 不变、该项落"ACTIVE 且 boot_id 相同=不下发"格，
   内核倒计时连续，未被续期。
5. **机器重启**：核实恢复流程判定该项 `boot_id` 不同 → 置 EXPIRED、不重下发；永久白名单正常恢复。
6. **改本地时间**（`date -s` 大幅前后调）：核实对内核倒计时与上述任何判定均无影响。
7. 交叉验证 `ttl=0` 永久项：跨审批、跨 start、跨守护进程重启、跨机器重启均保持有效。
