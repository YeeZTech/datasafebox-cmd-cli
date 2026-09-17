# 加密文件点对点传输

数据安全柜控制台把文件加密到安全域后产出 `.sealed`，命令行客户端再把它导入安全域实例。
这一步过去靠 U 盘或 scp 人工搬运。本特性把它集成进产品：控制台生成一个 6 位**取件码**，
命令行客户端凭码把文件直接拉过来。

取件有两个等价的入口：终端里的 `dv transfer recv <取件码>`，以及 Web 端「文件传输」页的
「凭码接收」。两者收到的文件都落在**数据安全柜服务所在主机**上，区别只在由谁落盘
（见 §4）。

文件内容走 WebRTC DataChannel **点对点直传，不经过服务器**；服务器只做房间管理与
SDP/ICE 中继。

```
控制台 (Qt, sender)                    数据安全柜 (receiver: dv 或 dvagentd)
      │                                                      │
      │ POST /api/create-room ──► 信令服务 ──► 取件码 A1B2C3   │
      │                                                      │
      │ ◄──────── WebSocket 信令 (offer/answer/ice) ────────► │
      │                                                      │
      │ ══════════ WebRTC DataChannel (文件内容) ═══════════► │
```

---

## 1. 组成

| 位置 | 内容 |
| --- | --- |
| `data-safebox-core/dscc/transfer/` | 传输核心 `libdscc_transfer`，控制台与命令行客户端共用 |
| `datasafebox-cmd-cli/src/cli/commands/transfer/` | `dv transfer recv`（命令行取件，在 dv 进程内直连） |
| `datasafebox-cmd-cli/src/daemon/transfer_manager.*` | 后台传输的所有者，收发共用；Web 端的发送与取件都在这里跑 |
| `datasafebox-cmd-cli/webui/src/pages/FileTransferPage.tsx` | Web 端的发送 / 凭码接收 / 传输流水 |
| `DataSafeboxClientQT/src/services/FileTransferBridge.*` | 控制台的发送端桥接 |
| `DataSafeboxClientQT/qml/Dialogs/transfer/SendToCliDialog.qml` | 取件码与进度界面 |
| `file-transfer-go` | 信令服务（原样部署，只用其中三个端点） |

`libdscc_transfer` 把 libdatachannel 及其 usrsctp / libjuice 依赖**静态**链在内部，
对下游只表现为一个 `.so`（Windows 上是一个 DLL）。

---

## 2. 协议

与 `file-transfer-go` 的 Web 前端**逐字节兼容** —— 浏览器可以作为任意一端的应急替代，
这也是本实现的回归验证手段之一。协议全文见 `file-transfer-go/PROTOCOL_ANALYSIS.md`。

### 控制面（HTTP）

| 方法 | 路径 | 用途 |
| --- | --- | --- |
| `POST` | `/api/create-room` | 换取 6 位取件码，字符集 `123456789ABCDEFGHIJKLMNPQRSTUVWXYZ`（无 0 和 O） |
| `GET` | `/api/room-info?code=XXX` | 查房间是否存在、两端是否在线 |

### 信令面（WebSocket）

`ws[s]://{host}/api/ws/webrtc?code={码}&role={sender|receiver}&channel=shared`

统一信封 `{type, from, to, payload}`。服务端是纯转发，不解析 payload，自动填 `from`/`to`。
消息类型：`peer-joined` / `offer` / `answer` / `ice-candidate` / `disconnection` / `error`。

### 数据面（DataChannel `shared-channel`）

JSON 信封 `{type, channel:"file-transfer", payload}`，二进制块紧跟在对应的
`file-chunk-info` 之后。

```
sender  ── file-list ──────────►  receiver
        ◄── file-request ───────
        ── file-metadata ──────►
        ── file-chunk-info ────►   ┐
        ── <256 KiB 二进制> ───►   ├ 每块
        ◄── file-chunk-ack ─────   ┘
        ── file-complete ──────►
        ◄── file-received ──────    (本实现新增，见下)
```

分块大小固定 `256 KiB`，校验用 CRC-32（多项式 `0xEDB88320`，8 位小写十六进制），
必须与 Web 前端的 `calculateChecksum()` 逐位一致。这些常量由
`datasafebox-cmd-cli/test/transfer_e2e.cpp --selftest` 守着，在 ctest 里常驻。

### 与 Web 前端实现的三处刻意差异

| 项 | Web 前端 | 本实现 | 原因 |
| --- | --- | --- | --- |
| ICE 候选早到 | 直接丢弃 | 排队，等 remote description 设好后补投 | libdatachannel 的 `addRemoteCandidate()` 在 remote description 之前会抛 `logic_error` |
| 接收端落盘 | 全部块攒在内存里再拼 Blob | 按 `chunkIndex` seek 写入 `<name>.part`，收完改名 | 内存占用必须与文件大小无关 |
| 发块节奏 | 发一块等一个 ACK | 流水线发送 + `bufferedAmount` 背压，ACK 只用于校验与重传 | 逐块等 ACK 会让吞吐被单个 RTT 卡死 |

另外新增了一条 `file-received`：接收端落盘改名后回给发送端，发送端据此才拆连接。
没有它，`file-complete` 可能还排在发送缓冲里就被拆连接丢掉，接收端会永远等不到收尾信号。
Web 前端不发这条消息，因此发送端等它超时（15s）不算失败，只是退回到「缓冲排空即收尾」。

---

## 3. 部署信令服务

```bash
cd /root/file-transfer-go
docker compose up -d          # 或者 go build -o bin/signal-server ./cmd && ./bin/signal-server -port 8080
```

- 房间纯内存存储，1 小时过期，每 5 分钟清理，每间最多 2 人 —— 与「一次性取件码」的语义契合
- 生产环境建议置于 TLS 反代之后，客户端用 `https://` / `wss://`
- 其自带的 Web 前端可以保留，作为应急收发端

配置地址：

| 端 | 位置 |
| --- | --- |
| 命令行客户端 | CMake 的 `PROD_TRANSFER_SIGNAL_URL` / `TEST_TRANSFER_SIGNAL_URL`，编译期烧录，运行时不可覆盖 |
| 控制台 | `src/config/AppConfig.h` 的 `ServerProfile::transferSignalUrl`（两套 profile 各一份） |

两端留空表示该环境未部署：命令行客户端的 `dv transfer recv` 与 Web 端的收发都会直接报错，
控制台则隐藏发送入口。

### NAT 穿透（唯一的硬性网络前提）

默认只配了公网 STUN。**双方都处于对称 NAT 之后时，没有 TURN 就打不通。**
`dscc::transfer::Config::ice_servers` 留了自定义 STUN/TURN 的入口，内网部署时需要补一台
TURN 并把它填进去。

---

## 4. 使用

控制台：安全域详情 → 加密文件到此安全域 → 加密成功后点「发送到命令行客户端」，
弹窗展示 6 位取件码，保持打开直到对方取完。

命令行客户端：

```bash
dv transfer recv A1B2C3                      # 存到当前目录
dv transfer recv A1B2C3 -o /data/inbox       # 指定目录
dv transfer recv A1B2C3 --import INS_xxx     # 取回后直接导入实例
```

Web 端：「文件传输」页右上角「凭码接收」，填取件码、选保存目录，可顺带选一个运行中的
实例，收完自动接力到既有的导入流程（等价于 `--import`）。

同名文件不会被覆盖，自动追加 `(1)`、`(2)` 后缀。传输失败不会留下半截 `.part`。

**两个入口的唯一区别是由谁落盘：**

| 入口 | 执行者 | 落盘文件属主 |
| --- | --- | --- |
| `dv transfer recv` | `dv` 进程内直连，不经过 dvagentd（只有 `--import` 那一步才调它） | 调用用户 |
| Web 端「凭码接收」 | dvagentd 内的 `TransferManager`，与发送端共用 | root |

Web 端没有第三条路：dvwebd 以 `dvweb` 用户 + `ProtectSystem=strict` 运行，写不了 `/root`；
而让浏览器自己做 WebRTC 会把文件收到**浏览器所在的机器**上，而不是安全柜主机，收完没法
导入本机实例。root 属主与 Web 端的加密产物、导入产物一致，不是这条路径新开的口子。

Web 端的取件与发送一样归守护进程所有：关掉页面、刷新、网关重启都不会中断它，回到本页
会自动接上；中止只能点「取消传输」。

---

## 5. 验证

```bash
# 协议常量与 CRC-32 契约（无需网络，随 ctest 跑）
cd build && ctest -R transfer_contract --output-on-failure

# 端到端回环：transfer_e2e 是仅测试用的发送端，模拟控制台
./bin/transfer_e2e --server http://127.0.0.1:8080 -f /tmp/big.sealed   # 打印 ROOM_CODE=xxxxxx
./bin/dv transfer recv <取件码> -o /tmp/out
sha256sum /tmp/big.sealed /tmp/out/big.sealed                          # 必须一致
```

`dv transfer recv` 不再支持运行时覆盖信令地址，上面这条回环验证需要用配置了
`TEST_TRANSFER_SIGNAL_URL=http://127.0.0.1:8080`（或 PROD_）的开发构建，并用
`dv --env test`（或对应环境）执行。

`transfer_e2e` 刻意不安装：生产环境的发送端是数据安全柜控制台。
