# 细粒度应用白名单：把授权钉在一条命令行上

给**应用白名单**从"按可执行文件路径授权"收紧到"按整条命令行 + 其中文件参数的内容授权"。

核心约定一句话：

> **命令行本身作为申请单里的一条"文件"被审核人签名背书；下发内核前按本地 argv 与磁盘上的
> 文件重算一遍摘要，必须命中某条已批准且验签通过的行，否则一律不下发——且不允许退回按
> 路径授权的老 ioctl。**

## 现状与动机

内核模块 `trammel_lkm` 原有的 `TRAMMEL_IOCTL_ADD_PROC_WHITELIST` 把一个进程的身份定义为
【可执行文件路径 + 该文件的 SHA-256】。**对解释器来说这根本不算一个身份**：授权了
`/usr/bin/python3`，就等于授权了它能执行的任何脚本。`java -jar`、`node`、`bash`、`perl`
同理，任何"程序 + 参数决定实际行为"的场景都一样。

于是内核新增了 `TRAMMEL_IOCTL_ADD_PROC_ARGV_WHITELIST`（提交 `5c37754`），把身份收紧到
【可执行文件路径 + 其哈希 + 完整 argv + argv 中被声明为文件的那几项的内容哈希】，并支持
`EXACT` / `PREFIX` 两种匹配。机制与解释器无关：由下发方通过 `file_refs[].argv_index` 点名
哪些参数是文件，内核不猜。

本文档记录用户态这一侧怎么把这条能力接上。

## 威胁模型

与 [whitelist-ttl-design.md](whitelist-ttl-design.md) 同一套前提，不重复展开：

- **攻击者 = 本机管理员 / root**，正是本产品要约束的对象。
- 攻击者**能**：任意读写本地数据库、任意改本机文件与时钟、任何 root 操作。
- 攻击者**不能**：绕过内核 ioctl 门禁（`CAP_SYS_ADMIN` + DVAgent 二进制哈希校验）；伪造
  安全域创建者的审批签名。
- **本次要防的攻击目标**：让内核认下一条审核人从未批准过的命令行。

## 为什么命令行必须被服务端背书

后端表 `instance_apply_file` 只有四列参与申请：`file_name` / `file_hash` / `file_size` /
`is_master`，而审批签名 `approve_sign` **只覆盖 `file_hash`**。

注意 `file_path` **从来不出本机**（见 `op_task_instance.cpp` 的
`BuildApplyFilePayloadFromInfo`）。它不受签名保护，却一直是安全的——因为内核拿着签名批准过的
哈希去校验那个路径上的文件，路径被改了就对不上，授权自然落空。**路径的可信来自哈希。**

命令行没有这样一个天然的哈希，所以造一个：

| isMaster | fileName（审核人读的） | fileHash（审核人签的） |
|---|---|---|
| 1 | `python3.8` | sha256(`/usr/bin/python3.8`) |
| 0 | `argv[exact]: /usr/bin/python3 /opt/infer.py --batch 8` | **sha256(规范化 argv spec)** |
| 0 | `infer.py` | sha256(`/opt/infer.py`) |
| 0 | `libc.so.6` …（ldd 依赖，原有行为） | … |

审核人在控制台看到完整命令行那一行并对它签名，命令行就此受服务端背书。**后端无需任何改动。**

### 规范化 argv spec

用于计算摘要，必须无歧义——参数值里可以有任何字符，包括空格和换行，所以用 NUL 分隔 + 显式长度，
而不是拼接：

```
"dvargv1\0"
"exec\0" <canonical_exec_path> "\0"
"mode\0" ("exact"|"prefix") "\0"
"argc\0" <N> "\0"
  for i in 0..N-1:  "a\0" <i> "\0" <len(argv[i])> "\0" <argv[i]> "\0"
  for each file_ref (按 argv_index 升序): "f\0" <argv_index> "\0" <sha256hex(该文件)> "\0"
```

摘要 = SHA-256(上面整串)，小写十六进制。实现见
[argv_whitelist.cpp](../../data-safebox-core/dscc/core/ops/argv_whitelist.cpp)
的 `CanonicalArgvSpec` / `ArgvSpecHash`。

spec 里带上每个被点名文件的内容哈希，于是**一个签名同时绑定命令行与脚本内容**。

展示串（落在 `file_name` 列）另走 POSIX shell 引用规则，只为人看：带空格的参数会被单引号包住，
所以审核人看到的一行能被无歧义地读回成同一组参数。

### 下发门禁

`audit_approval_submitter.cpp` 的白名单分支在调用 ioctl 之前：

1. 从 master 行读出本地存的 argv（本地私有键，随后端同步保留——`BuildFileObject` 以本地对象
   为底座）。
2. 按当前磁盘内容重算每个被点名文件的 SHA-256。
3. 重算 spec 摘要，要求它命中同一申请单里某条 **已批准且 `VerifyApproveSign` 通过** 的行。
4. 每个被点名文件的哈希同样要命中一条已批准且验签通过的行——审批是逐条进行的，"批了命令行、
   驳回了它要跑的脚本"是可能出现的组合。
5. 任何一步不满足就**不下发**，也不标记 `kernel_submitted`（留待下一轮重试）。

**绝不允许在失败时退回 `AddProcWhitelist`**：那正好把这次要收紧掉的范围原样还回去。这一条由
`gtest_audit_approval_submitter.cpp` 的 `AuditApprovalSubmitterArgvTest` 四个用例守着。

## 架构总览

| 层 | 职责 / 改动 |
|---|---|
| 内核 `trammel_lkm` | ioctl 7/8，argv 快照在 `bprm_committed_creds` 采集，四级漏斗比对，环境变量黑名单。**本次未改动** |
| 后端服务 | **未改动**：命令行搭 `file_name`/`file_hash` 两列过去 |
| CoreLib `dscc::ArgvWhitelistSpec` | 公共类型 + `ValidateArgvWhitelistSpec` 这一份权威规则 |
| CoreLib `instance_apply` | 申请文件列表里追加命令行行与各文件参数行；`acl` 持久化 argv |
| CoreLib `TrammelClient` | `AddProcArgvWhitelist` / `RemoveProcArgvWhitelist` 包 ioctl 7/8 |
| CoreLib `AuditApprovalSubmitter` | 上面那道下发门禁（首次下发与重启恢复共用同一处） |
| `dv` / `dvwebd` | `--` 之后的命令行 / `argv` 字段；共用 `bridge::BuildArgvWhitelistSpec` 做前置校验 |
| `dvagentd` | gRPC `ArgvWhitelist` 透传；CoreLib 侧再做一次权威校验 |
| 控制台 `DataSafeboxClientQT` | 审核弹窗里完整展示命令行与匹配模式，不省略 |

## 使用约束

1. **`path` 必须是内核看到的真实可执行文件路径**（`/proc/<pid>/exe` 解析后）。`/usr/bin/python3`
   是符号链接时要填 `/usr/bin/python3.8`；`argv[0]` 则填实际启动时用的字符串。两者可以不同，
   CLI/网关会自动解符号链接。
2. **被点名为文件的 argv 项必须是绝对路径**。内核侧没有调用方的工作目录，相对路径无法可靠解析。
   工具链**不会**替你改写成绝对路径——那样 argv 就和进程实际传的对不上，白名单永远命中不了；
   它会拒绝（显式点名时）或明确警告（自动识别时）。
3. **进程必须在白名单下发之后启动**，更早启动的进程内核没有 argv 快照，永远不会命中。
4. argv 总长 ≤ 4096 字节、参数个数 ≤ 64、文件参数 ≤ 8 个（内核上限）。
5. **渲染后的命令行 ≤ 255 字节**（后端 `file_name` 列宽）。超了直接拒绝提交，不截断：审核人对着
   省略号签字等于没审。
6. 命中 `LD_PRELOAD` / `PYTHONPATH` / `NODE_OPTIONS` 等注入类环境变量的进程，内核一律不授予豁免，
   无论命令行是否匹配。完整列表见 `trammel_lkm/src/policy/argv_whitelist.c` 的 `ft_argv_env_blacklist[]`。

## 用法

CLI：

```bash
# 只授权这一条命令行；/opt/infer.py 的内容会被自动按哈希锁定
dv instance add-whitelist I1 -- /usr/bin/python3 /opt/infer.py --batch 8

# 允许进程在其后追加运行参数（前缀匹配）
dv instance add-whitelist I1 --allow-extra-args -- /usr/bin/python3 /opt/infer.py

# java -jar：机制与解释器无关
dv instance add-whitelist I1 -- /usr/bin/java -jar /opt/app.jar

# 同一程序有多条白名单时，用 `--` 指明要移除哪一条
dv instance remove-whitelist I1 -p /usr/bin/python3.8 -- /usr/bin/python3 /opt/infer.py --batch 8
```

不带 `--` 时保持原有的按路径授权语义，既有部署不受影响。

Web：`POST /api/instances/:code/whitelist`

```json
{
  "path": "/usr/bin/python3",
  "expireDate": "2026-12-31",
  "argv": ["/usr/bin/python3", "/opt/infer.py", "--batch", "8"],
  "matchMode": "exact",
  "argFileIndexes": [1]
}
```

`argv` 缺省即按路径授权。`argFileIndexes` 缺省时由网关自动识别（绝对路径且确实存在的普通文件）。

## 自动识别文件参数

`i >= 1` 且该参数是**绝对路径**、**确实存在**、**是普通文件** → 自动按内容锁定。

- `argv[0]` 不参与：它是程序本身，已由可执行文件哈希锁定。
- 相对路径即使指向真实文件也不锁定，但会**明确报告**给用户（CLI 打警告，说明怎么改）——
  静默跳过会让人以为脚本被钉住了，实际没有。
- `--arg-file <下标>` / `--no-arg-file <下标>` 可以覆盖判定。

规则只有一份：`src/bridge/argv_whitelist_input.cpp` 的 `BuildArgvWhitelistSpec`，`dv` 与
`dvwebd` 共用；权威上限在 CoreLib 的 `dscc::ValidateArgvWhitelistSpec`，由 `dvagentd` 强制执行。
