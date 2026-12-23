// 与 dvwebd 的 HTTP 契约。
//
// 错误体统一为 {code, message}，其中 code 与守护进程的 StatusReply.code 同源
// （0 成功；2 参数；3 未登录/已过期/会话被接管；4 权限；5 未找到；6 重名；7 状态非法）。
// 前端据 code 分支，而不是去解析 message 文案。

import { tr } from "../i18n";

export interface ApiErrorBody {
  code: number;
  message: string;
}

export class ApiError extends Error {
  readonly code: number;
  readonly httpStatus: number;
  constructor(code: number, message: string, httpStatus: number) {
    super(message);
    this.code = code;
    this.httpStatus = httpStatus;
  }
  /** code=3 覆盖"未登录/登录过期/会话被其他用户接管"，都应退回登录页。 */
  get needsLogin(): boolean {
    return this.code === 3;
  }
}

// 单次请求的上限。没有它的话，服务端一旦卡住，请求会一直挂到浏览器自己的网络
// 超时（分钟级），而域详情页每 15s 还在往上叠新的一批——最终连"页面为什么不动"
// 都看不出来。宁可明确报超时，也不要无声地积压。
//
// 取 30s 是因为后端最慢的同步接口（守护进程侧 EnsureSession 一类的查询）自带
// 20s deadline，留出余量即可；真正的长耗时操作走的是作业/SSE，不经过这里。
const kRequestTimeoutMs = 30000;

async function request<T>(path: string, init?: RequestInit): Promise<T> {
  // 调用方自带 signal 时以它为准，不去覆盖。
  const controller = init?.signal ? null : new AbortController();
  const timer = controller
    ? window.setTimeout(() => controller.abort(), kRequestTimeoutMs)
    : undefined;

  let response: Response;
  try {
    response = await fetch(path, {
      ...init,
      headers: {
        ...(init?.body ? { "Content-Type": "application/json" } : {}),
        ...init?.headers,
      },
      // 会话是 HttpOnly cookie，必须带上；同源请求默认即为 same-origin。
      credentials: "same-origin",
      signal: init?.signal ?? controller?.signal,
    });
  } catch (err) {
    // 超时与网络失败在 fetch 里都是 reject，这里统一翻成 ApiError，
    // 免得各处调用方还要分辨 DOMException 与 TypeError。
    if ((err as DOMException | undefined)?.name === "AbortError" && controller) {
      throw new ApiError(1, tr("error.timeout", { seconds: kRequestTimeoutMs / 1000 }), 0);
    }
    throw new ApiError(1, tr("error.network"), 0);
  } finally {
    if (timer !== undefined) {
      window.clearTimeout(timer);
    }
  }

  const text = await response.text();
  let payload: unknown = undefined;
  if (text) {
    try {
      payload = JSON.parse(text);
    } catch {
      // 非 JSON 响应（例如反向代理返回的错误页）不应让前端崩在 JSON.parse 上。
      throw new ApiError(1, tr("error.nonJson", { status: response.status }), response.status);
    }
  }

  if (!response.ok) {
    const body = payload as ApiErrorBody | undefined;
    // body.message 是网关/守护进程/Java 后端下发的中文自由文本，翻不了（见
    // i18n/index.tsx 顶部的"已知限制"）；只有前端自己兜底的这句能翻。
    throw new ApiError(body?.code ?? 1, body?.message ?? tr("error.requestFailed", { status: response.status }),
                       response.status);
  }
  return payload as T;
}

export const api = {
  get: <T>(path: string) => request<T>(path),
  post: <T>(path: string, body?: unknown) =>
    request<T>(path, { method: "POST", body: body === undefined ? undefined : JSON.stringify(body) }),
  patch: <T>(path: string, body?: unknown) =>
    request<T>(path, { method: "PATCH", body: body === undefined ? undefined : JSON.stringify(body) }),
  del: <T>(path: string) => request<T>(path, { method: "DELETE" }),
};

// ---- 数据形状（与 src/web/json_mapper.cpp 的输出一一对应）----

export interface SessionInfo {
  userId: string;
  userName: string;
  displayName: string;
  avatar: string;
  loginTime: string;
  env: string;
}

export interface VisibleUser {
  account: string;
  authUserId: string;
  authUserName: string;
  displayName: string;
}

export interface DomainInfo {
  domainCode: string;
  domainName: string;
  remarks: string;
  payType: number;
  payerText: string;
  domainType: number;
  domainStatus: number;
  statusText: string;
  syncStatus: number;
  isArchived: boolean;
  creatorUserId: string;
  creatorUserName: string;
  creatorDisplayName: string;
  /**
   * 当前登录用户能否管理该安全域，由守护进程通过 dscc::ops::IsDomainManager 计算下发。
   * 仅用于界面入口展示，权威鉴权由后端执行。
   */
  canManage: boolean;
  /** 创建者可展示名（认证名>显示名>账号，兜底 auth_user_id），网关已解析好。 */
  creatorName: string;
  visibleUsers: VisibleUser[];
  createdAt: number;
  createdAtText: string;
  updatedAtText: string;
  domainPubKey: string;
}

export interface InstanceApplyFileInfo {
  fileName: string;
  filePath: string;
  fileCode: string;
  fileHash: string;
  fileSize: number;
  isMaster: number;
  /** 细粒度条目才有：被授权的完整命令行，argv[0] 起。按路径授权的条目缺省。 */
  argv?: string[];
  /** "exact" 逐项全等；"prefix" 允许进程在其后追加运行参数。 */
  matchMode?: "exact" | "prefix";
  /** argv 中按文件内容哈希锁定的下标（脚本 / jar / js）。 */
  argFileIndexes?: number[];
  /** 已按 POSIX shell 引用渲染好的命令行，直接展示，不要在前端重新拼。 */
  cmdlineText?: string;
}

export interface InstanceInfo {
  instanceCode: string;
  domainCode: string;
  instanceName: string;
  volumnSize: number;
  diskPartition: string;
  storageMode?: "encrypted_device" | "directory" | "unknown";
  directoryPath?: string;
  accessActive?: boolean;
  directoryAvailable?: boolean;
  creatorUserId: string;
  /** 同 DomainInfo.canManage。 */
  canManage: boolean;
  /** 同 DomainInfo.creatorName。 */
  creatorName: string;
  /** Logical root from CoreLib: device mount point or configured directory. */
  mountPoint?: string;
  /** Owned mapper mount only; directories stay false and use accessActive. */
  mounted?: boolean;
  /**
   * 数据卷在不在这台机器上：0 可用 / 1 磁盘未连接 / 2 不在本机。
   * 与 mounted 正交——mounted 说"挂上了没有"，locality 说"能不能挂"。同一账号在
   * 多台机器登录时，从别的机器同步来的实例在本机既没有磁盘路径也没有卷，启动/
   * 加白名单/删除都会被网关挡下（删除尤其危险：它要格式化磁盘分区）。
   */
  locality?: number;
  /** locality 不可用时的原因文案；可用时为空串。直接展示，不要自己拼。 */
  localityReason?: string;
  instanceStatus: number;
  statusText: string;
  /**
   * 同步状态（3 = 创建失败）。判"创建失败"请直接看 statusText —— 网关的
   * InstanceStatusText 已经把 syncStatus 与临时编号两个条件都算进去了，
   * 前端不要再自己拼那套判定。
   */
  syncStatus: number;
  domainId: number;
  createdAtText: string;
  /** 授权截止时刻（epoch 毫秒），0 = 永久。旧数据/mock 中可能缺省。 */
  expireAt?: number;
  applyFiles?: InstanceApplyFileInfo[];
}

/** InstanceInfo.locality 的取值，与守护进程的 daemon_convert::InstanceLocality 一致。 */
export const InstanceLocality = {
  Available: 0,
  DeviceMissing: 1,
  NotOnThisMachine: 2,
} as const;

/**
 * 数据卷此刻在不在这台机器上。缺省（旧网关未下发）按可用处理，保持既有行为。
 * 不可用时不要放行启动/加白名单/删除——网关同样会挡，这里只是不让用户白点一次。
 */
export function isInstanceLocallyAvailable(instance: InstanceInfo): boolean {
  if (instance.storageMode === "unknown") return false;
  if (instance.storageMode === "directory") {
    return !!instance.directoryPath && instance.directoryAvailable === true &&
      instance.locality === InstanceLocality.Available;
  }
  return (instance.locality ?? InstanceLocality.Available) === InstanceLocality.Available;
}

export interface AuditInfo {
  applyCode: string;
  applicantUserId: string;
  fileCode: string;
  fileName: string;
  /** 文件哈希，用于白名单/导出申请详情里的文件校验展示；旧数据/mock 中可能缺省。 */
  fileHash?: string;
  /** 申请人填写的申请原因（可能为空）。 */
  applyReason?: string;
  /** 审核人拒绝时填写的拒绝原因（可能为空）。 */
  rejectReason?: string;
  fileSize: number;
  status: number;
  statusText: string;
  instanceCode: string;
  createdAtText: string;
  /**
   * 主程序行标志。一条白名单申请会展开成多条：主程序、命令行本身、被内容锁定的
   * 参数文件、ldd 依赖。要「一条申请一行」就按 applyCode 分组，再取 isMaster 那条
   * 的状态/时限/fileCode——命令行那条只用来展示批的是什么。
   */
  isMaster?: boolean;
  /** "whitelist" | "export" | "instance"，跨域聚合时用于区分条目来源。 */
  kind?: string;
  /** 授权截止时刻（epoch 毫秒），0 = 永久。 */
  expireAt?: number;
  /** 已按 UTC+8 渲染并标注时区的期限文案，直接展示，不要在前端重新格式化。 */
  expireAtText?: string;
  /** 跨域聚合时注入：dscc 的审核条目本身不带安全域字段。 */
  domainCode?: string;
  domainName?: string;
  /**
   * 细粒度白名单申请里有一条"文件"其实是命令行本身：后端只存得下
   * fileName/fileHash，于是整条命令行就放在 fileName 里，审核人签的是它的哈希。
   * 网关把它解析出来放在这里——按命令行展示，别当文件名。
   */
  cmdlineText?: string;
  matchMode?: "exact" | "prefix";
}

/** 服务端（dvagentd 主机）上的一个目录项。 */
export interface DirEntry {
  name: string;
  path: string;
  isDir: boolean;
  isSymlink: boolean;
  size: number;
  sizeText: string;
  modifiedAt: number;
  modifiedAtText: string;
  readable: boolean;
}

export interface DirListing {
  path: string;
  parent: string;
  truncated: boolean;
  entries: DirEntry[];
}

/** 可作为 dv instance create --disk 目标的块设备。 */
export interface BlockDevice {
  path: string;
  name: string;
  sizeBytes: number;
  sizeText: string;
  fsType: string;
  label: string;
  model: string;
  mountPoint: string;
  removable: boolean;
  eligible: boolean;
  ineligibleReason: string;
}

/** 传输方向，取值同 dscc::kTransferDirection*（流水与进度帧共用）。 */
export const TRANSFER_DIRECTION = {
  send: 1,
  receive: 2,
} as const;

/** 传输阶段，取值同守护进程的 TransferProgress.Stage。 */
export const JOB_STAGE = {
  creatingRoom: 0,
  waitingPeer: 1,
  connecting: 2,
  transferring: 3,
  finished: 4,
} as const;

/** /api/jobs/{id}/events 推送的一帧。 */
export interface JobEvent {
  processed: number;
  total: number;
  finished: boolean;
  stage: number;
  stageText: string;
  /** 传输作业专有：6 位取件码。一经产生，之后每一帧都会重复携带。 */
  roomCode?: string;
  fileName?: string;
  /** 传输作业专有：方向，取值见 TRANSFER_DIRECTION。 */
  direction?: number;
  /**
   * 取件作业专有：实际落盘的绝对路径，收完才有。
   * 别拿"保存目录 + 文件名"自己拼——同名文件不会被覆盖，而是被追加 " (1)"、
   * " (2)" 后缀，只有守护进程知道最终落在哪。
   */
  filePath?: string;
  ok?: boolean;
  code?: number;
  message?: string;
  /** 加密作业完成时：守护进程实际落盘的路径（可能带 " (N)" 后缀）。 */
  resultPath?: string;
}

export interface MessageInfo {
  messageCode: string;
  content: string;
  type: number;
  readStatus: number;
  unread: boolean;
  createdAtText: string;
}

export interface KernelEvent {
  type: number;
  pid: number;
  domainId: number;
  isRead: boolean;
  timestamp: number;
  execPath: string;
  filePath: string;
}

// 内核事件类型文案见 utils/status.ts 的 kernelEventKey()——和其余「数值码 →
// 展示文案」的映射放在一起，这里只留数据形状。

export const authApi = {
  session: () => api.get<SessionInfo>("/api/auth/session"),
  loginUrl: () => api.get<{ authUrl: string }>("/api/auth/login-url"),
  logout: () => api.post<{ ok: boolean }>("/api/auth/logout"),
};

// dv 二进制的编译期版本号（CMakeLists.txt 的 project(dv VERSION ...)），
// 与桌面客户端 UpdateManager::currentVersion() 同源，不在前端手写。
export const versionApi = {
  get: () => api.get<{ version: string }>("/api/version"),
};

/**
 * 账号欠费概览，源头是后端的 /api/user/arrears/overview（网关代拉，见
 * src/web/api_routes.cpp 的 RegisterArrearsRoute）。
 *
 * 两个标志是**递进**关系而不是互斥：余额 < 0 就是 isArrears；欠费额超过信用额度
 * 再熬过 7 天缓冲期才是 isPaused（此时后端会把运行中的实例压成「已暂停」）。
 * 所以展示时 isPaused 优先。
 */
export interface ArrearsOverview {
  isArrears: boolean;
  isPaused: boolean;
  /** 余额，欠费时为负。后端调不通时该字段缺省。 */
  balance?: number;
  /**
   * 缓冲期结束时刻，仅危险欠费时下发。网关原样透传后端的 graceEndTime——
   * 那是个 java.util.Date，按 Jackson 的日期配置可能是 epoch 毫秒也可能是
   * "yyyy-MM-dd HH:mm:ss" 字符串，所以两种都收。
   */
  graceEndTime?: number | string;
  /** 欠费涉及的实例名，后端最多给 5 条。 */
  owedInstances?: string[];
}

export const arrearsApi = {
  /** 网关刻意 fail-open：后端不可达时回 `{isArrears:false,isPaused:false}` 而不是报错。 */
  overview: () => api.get<ArrearsOverview>("/api/arrears"),
};

export const domainApi = {
  list: (archived = false) =>
    api.get<{ domains: DomainInfo[] }>(`/api/domains?archived=${archived}`),
  detail: (code: string) => api.get<DomainInfo>(`/api/domains/${encodeURIComponent(code)}`),
  create: (payload: { name: string; payType: number; remarks?: string; users?: string[] }) =>
    api.post<{ ok: boolean; domainCode: string }>("/api/domains", payload),
  /** 只能改描述（对应 dv domain update --desc）。 */
  update: (code: string, remarks: string) =>
    api.patch(`/api/domains/${encodeURIComponent(code)}`, { remarks }),
  close: (code: string) => api.post(`/api/domains/${encodeURIComponent(code)}/close`),
  archive: (code: string) => api.post(`/api/domains/${encodeURIComponent(code)}/archive`),
  unarchive: (code: string) => api.post(`/api/domains/${encodeURIComponent(code)}/unarchive`),
  remove: (code: string) => api.del(`/api/domains/${encodeURIComponent(code)}`),
  /** user 传用户账号/用户名，由网关经 Casdoor 解析成 authUserId。 */
  addUser: (code: string, user: string) =>
    api.post(`/api/domains/${encodeURIComponent(code)}/users`, { user }),
  /**
   * 必须传 authUserId 而非 account：网关把 URL 段原样交给 RemoveUserFromDomain，
   * 而它认的是 auth_user_id（dv domain remove-user 也是先把账号解析成 id 再调）。
   */
  removeUser: (code: string, authUserId: string) =>
    api.del(`/api/domains/${encodeURIComponent(code)}/users/${encodeURIComponent(authUserId)}`),
};

export const instanceApi = {
  list: (domainCode?: string) =>
    api.get<{ instances: InstanceInfo[] }>(
      `/api/instances${domainCode ? `?domain=${encodeURIComponent(domainCode)}` : ""}`),
  detail: (code: string) => api.get<InstanceInfo>(`/api/instances/${encodeURIComponent(code)}`),
  /**
   * expireDate 必填（形如 2026-07-30，表示该日 23:59:59 UTC+8 前有效）。
   * 网关刻意不代填默认值：授权期限必须是用户看见并确认过的。
   */
  create: (payload: {
    domainCode: string;
    instanceName: string;
    diskPartition: string;
    whitelistPath?: string;
    expireDate: string;
  }) => api.post<{ ok: boolean; instanceCode: string }>("/api/instances", payload),
  start: (code: string) => api.post(`/api/instances/${encodeURIComponent(code)}/start`),
  remove: (code: string) => api.del(`/api/instances/${encodeURIComponent(code)}`),
  /**
   * argv 留空 = 按可执行文件路径授权（旧语义）。给了 argv 就是细粒度授权：
   * 只有以这条命令行启动的进程才获得豁免，argv 中被 argFileIndexes 点名的参数
   * 还会按文件内容哈希锁定。只按路径授权对解释器来说范围过宽——批了 python3
   * 就等于批了它能跑的任何脚本。
   *
   * path 在给了 argv 时可省略：网关按 argv[0] 解析真实可执行文件（含 PATH 查找
   * 与解符号链接），与 `dv instance add-whitelist -- ...` 同一套规则。
   */
  addWhitelist: (
    code: string,
    path: string,
    expireDate?: string,
    argv?: { argv: string[]; matchMode: "exact" | "prefix"; argFileIndexes?: number[] },
  ) =>
    api.post(`/api/instances/${encodeURIComponent(code)}/whitelist`, {
      path,
      expireDate,
      ...(argv
        ? {
            argv: argv.argv,
            matchMode: argv.matchMode,
            argFileIndexes: argv.argFileIndexes ?? [],
          }
        : {}),
    }),
  removeWhitelist: (code: string, fileCode: string) =>
    api.del(`/api/instances/${encodeURIComponent(code)}/whitelist/${encodeURIComponent(fileCode)}`),
  /** 可传单个路径或多个（对齐 dv instance export -f a,b,c），可选附带申请原因。 */
  exportFile: (code: string, paths: string | string[], reason?: string) => {
    const trimmedReason = reason?.trim();
    return api.post(
      `/api/instances/${encodeURIComponent(code)}/export`,
      {
        ...(Array.isArray(paths) ? { paths } : { path: paths }),
        ...(trimmedReason ? { reason: trimmedReason } : {}),
      },
    );
  },
};

export const auditApi = {
  /**
   * 不传 domainCode 时网关会跨"本人创建的全部安全域"聚合（对应 dv audit list）。
   * type=instance 返回归一化后的实例化申请，applyCode 即实例编号。
   */
  list: (type: "whitelist" | "export" | "instance", domainCode?: string, pendingOnly = false) =>
    api.get<{ audits: AuditInfo[] }>(
      `/api/audits?type=${type}` +
        (domainCode ? `&domain=${encodeURIComponent(domainCode)}` : "") +
        (pendingOnly ? "&status=pending" : "")),
  /**
   * reason 仅在 reject 时有意义（拒绝原因）。approve 不需要传任何凭据——
   * approveSign 由 CoreLib 用安全域私钥对本地记录的 fileHash 现签，见
   * dscc/core/ops/op_task_audit.cpp。
   */
  decide: (applyCode: string, approved: boolean, fileCode?: string, reason?: string) =>
    api.post(`/api/audits/${encodeURIComponent(applyCode)}`, { approved, fileCode, reason }),
  decideInstance: (instanceCode: string, approved: boolean) =>
    api.post(`/api/audits/instance/${encodeURIComponent(instanceCode)}`, { approved }),
};

export const messageApi = {
  list: () => api.get<{ messages: MessageInfo[] }>("/api/messages"),
  read: (code: string) => api.post(`/api/messages/${encodeURIComponent(code)}/read`),
  readAll: () => api.post("/api/messages/read-all"),
  remove: (code: string) => api.del(`/api/messages/${encodeURIComponent(code)}`),
};

export const userApi = {
  detail: (authUserId: string) =>
    api.get<VisibleUser>(`/api/users/${encodeURIComponent(authUserId)}`),
  /**
   * 不落地任何变更，只经 Casdoor 核实账号是否存在（同 domainApi.addUser 内部
   * 校验）。账号不存在时后端直接抛"未找到用户: xxx"。
   */
  resolve: (account: string) =>
    api.get<VisibleUser>(`/api/users/resolve?account=${encodeURIComponent(account)}`),
};

/**
 * 服务端文件浏览。选的是 **dvagentd 所在主机** 上的文件——浏览器的 <input type=file>
 * 只拿得到文件名，而加密/导入/白名单接口全部按绝对路径工作。
 */
export const fsApi = {
  list: (options: { path?: string; hidden?: boolean; dirsOnly?: boolean; filter?: string } = {}) => {
    const params = new URLSearchParams();
    if (options.path) params.set("path", options.path);
    if (options.hidden) params.set("hidden", "1");
    if (options.dirsOnly) params.set("dirsOnly", "1");
    if (options.filter) params.set("filter", options.filter);
    return api.get<DirListing>(`/api/fs/list?${params.toString()}`);
  },
  disks: () => api.get<{ devices: BlockDevice[] }>("/api/fs/disks"),
};

/** 长耗时作业（加密 / 导入）。进度经 SSE 订阅，见 api/jobs.ts。 */
export const jobApi = {
  /**
   * 加密。dstFile 可省略，由守护进程推导 <源文件名>.sealed 并回传 resultPath。
   * domainCode 只用于给本地加密流水归属安全域，不参与加密本身。
   */
  encrypt: (payload: { srcFile: string; dstFile?: string; publicKey: string; domainCode?: string }) =>
    api.post<{ jobId: string }>("/api/encrypt", payload),
  importFile: (instanceCode: string, path: string) =>
    api.post<{ jobId: string }>(`/api/instances/${encodeURIComponent(instanceCode)}/import`, {
      path,
    }),
  cancel: (jobId: string) => api.post(`/api/jobs/${encodeURIComponent(jobId)}/cancel`),
};

/** 仍在进行中的一次传输。 */
export interface ActiveTransfer {
  transferId: string;
  /** 见 TRANSFER_DIRECTION。 */
  direction: number;
  /** 发送：待发文件。接收：收完之前为空，收完后是实际落盘路径。 */
  filePath: string;
  fileName: string;
  roomCode: string;
  domainCode: string;
  /** 仅接收：落盘目录。 */
  outputDir: string;
  stage: number;
  stageText: string;
  processed: number;
  total: number;
  startedAt: number;
  startedAtText: string;
}

/**
 * 后台文件传输（收发两端）。
 *
 * 传输归守护进程所有，**不绑定在任何一次请求上**：关掉页面、网关重启都不会中断它
 * （取件码有效期 1 小时，对方随时可能来取）。中止只能显式调 cancel。
 * 因此它不再走 jobApi 那套一次性作业模型。
 */
export const transferApi = {
  send: (path: string, domainCode?: string) =>
    api.post<{ transferId: string }>("/api/transfer/send", { path, domainCode }),
  /**
   * 取件。与命令行的 `dv transfer recv <取件码>` 是同一件事，区别只在由谁落盘：
   * 这条由守护进程代收（文件属 root），命令行那条在 dv 进程内直连（文件属调用
   * 用户）。outputDir 省略时由守护进程退回自己的 HOME。
   */
  recv: (roomCode: string, outputDir?: string) =>
    api.post<{ transferId: string }>("/api/transfer/recv", { roomCode, outputDir }),
  cancel: (transferId: string) =>
    api.post(`/api/transfers/${encodeURIComponent(transferId)}/cancel`),
  /** 当前仍在进行中的传输，用于刷新页面后重新接上。 */
  active: () => api.get<{ transfers: ActiveTransfer[] }>("/api/transfers/active"),
};

/** 一条本地加密流水。 */
export interface EncryptRecord {
  id: number;
  domainCode: string;
  srcPath: string;
  dstPath: string;
  size: number;
  sizeText: string;
  createdAt: number;
  createdAtText: string;
  ok: boolean;
  error: string;
}

/** 一条本地传输流水（发送与接收都记）。 */
export interface TransferRecord {
  id: number;
  transferId: string;
  direction: number; // 1 发送，2 接收
  directionText: string;
  filePath: string;
  fileName: string;
  size: number;
  sizeText: string;
  bytes: number;
  roomCode: string;
  domainCode: string;
  instanceCode: string;
  startedAt: number;
  startedAtText: string;
  finishedAt: number;
  finishedAtText: string;
  status: number; // 0 进行中，1 成功，2 失败，3 已取消
  statusText: string;
  error: string;
}

/**
 * 本地操作记录（持久化在当前用户的 domain.db 中，按登录用户隔离）。
 */
export const recordApi = {
  encrypt: (domainCode?: string, limit?: number) => {
    const params = new URLSearchParams();
    if (domainCode) params.set("domain", domainCode);
    if (limit) params.set("limit", String(limit));
    return api.get<{ records: EncryptRecord[] }>(`/api/records/encrypt?${params.toString()}`);
  },
  transfer: (limit?: number) =>
    api.get<{ records: TransferRecord[] }>(
      `/api/records/transfer${limit ? `?limit=${limit}` : ""}`),
  removeTransfer: (id: number) => api.del(`/api/records/transfer/${id}`),
};
