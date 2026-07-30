// 与 dvwebd 的 HTTP 契约。
//
// 错误体统一为 {code, message}，其中 code 与守护进程的 StatusReply.code 同源
// （0 成功；2 参数；3 未登录/已过期/会话被接管；4 权限；5 未找到；6 重名；7 状态非法）。
// 前端据 code 分支，而不是去解析 message 文案。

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

async function request<T>(path: string, init?: RequestInit): Promise<T> {
  const response = await fetch(path, {
    ...init,
    headers: {
      ...(init?.body ? { "Content-Type": "application/json" } : {}),
      ...init?.headers,
    },
    // 会话是 HttpOnly cookie，必须带上；同源请求默认即为 same-origin。
    credentials: "same-origin",
  });

  const text = await response.text();
  let payload: unknown = undefined;
  if (text) {
    try {
      payload = JSON.parse(text);
    } catch {
      // 非 JSON 响应（例如反向代理返回的错误页）不应让前端崩在 JSON.parse 上。
      throw new ApiError(1, `服务返回了非 JSON 响应（HTTP ${response.status}）`, response.status);
    }
  }

  if (!response.ok) {
    const body = payload as ApiErrorBody | undefined;
    throw new ApiError(body?.code ?? 1, body?.message ?? `请求失败（HTTP ${response.status}）`,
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
}

export interface InstanceInfo {
  instanceCode: string;
  domainCode: string;
  instanceName: string;
  volumnSize: number;
  diskPartition: string;
  creatorUserId: string;
  instanceStatus: number;
  statusText: string;
  domainId: number;
  createdAtText: string;
  /** 授权截止时刻（epoch 毫秒），0 = 永久。旧数据/mock 中可能缺省。 */
  expireAt?: number;
  applyFiles?: InstanceApplyFileInfo[];
}

export interface AuditInfo {
  applyCode: string;
  applicantUserId: string;
  fileCode: string;
  fileName: string;
  /** 文件哈希，用于白名单申请详情里的依赖文件校验展示；旧数据/mock 中可能缺省。 */
  fileHash?: string;
  fileSize: number;
  status: number;
  statusText: string;
  instanceCode: string;
  createdAtText: string;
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

/** 内核事件类型文案，与 dv events 的输出保持一致。 */
export const EVENT_TYPE_TEXT: Record<number, string> = {
  0: "域内文件读写被拒",
  1: "数据外泄被拒",
  2: "网络访问被拒",
  3: "IPC 被拒",
  4: "ptrace 被拒",
};

export const authApi = {
  session: () => api.get<SessionInfo>("/api/auth/session"),
  loginUrl: () => api.get<{ authUrl: string; mode: "paste" | "redirect" }>("/api/auth/login-url"),
  submitCode: (code: string) => api.post<SessionInfo>("/api/auth/code", { code }),
  logout: () => api.post<{ ok: boolean }>("/api/auth/logout"),
};

export const domainApi = {
  list: (archived = false) =>
    api.get<{ domains: DomainInfo[] }>(`/api/domains?archived=${archived}`),
  detail: (code: string) => api.get<DomainInfo>(`/api/domains/${encodeURIComponent(code)}`),
  create: (payload: { name: string; payType: number; remarks?: string; users?: string[] }) =>
    api.post<{ ok: boolean; domainCode: string }>("/api/domains", payload),
  close: (code: string) => api.post(`/api/domains/${encodeURIComponent(code)}/close`),
  archive: (code: string) => api.post(`/api/domains/${encodeURIComponent(code)}/archive`),
  unarchive: (code: string) => api.post(`/api/domains/${encodeURIComponent(code)}/unarchive`),
  remove: (code: string) => api.del(`/api/domains/${encodeURIComponent(code)}`),
};

export const instanceApi = {
  list: (domainCode?: string) =>
    api.get<{ instances: InstanceInfo[] }>(
      `/api/instances${domainCode ? `?domain=${encodeURIComponent(domainCode)}` : ""}`),
  detail: (code: string) => api.get<InstanceInfo>(`/api/instances/${encodeURIComponent(code)}`),
  start: (code: string) => api.post(`/api/instances/${encodeURIComponent(code)}/start`),
  remove: (code: string) => api.del(`/api/instances/${encodeURIComponent(code)}`),
  addWhitelist: (code: string, path: string, expireDate?: string) =>
    api.post(`/api/instances/${encodeURIComponent(code)}/whitelist`, { path, expireDate }),
  removeWhitelist: (code: string, fileCode: string) =>
    api.del(`/api/instances/${encodeURIComponent(code)}/whitelist/${encodeURIComponent(fileCode)}`),
  exportFile: (code: string, path: string) =>
    api.post(`/api/instances/${encodeURIComponent(code)}/export`, { path }),
};

export const auditApi = {
  list: (type: "whitelist" | "export", domainCode?: string) =>
    api.get<{ audits: AuditInfo[] }>(
      `/api/audits?type=${type}${domainCode ? `&domain=${encodeURIComponent(domainCode)}` : ""}`),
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
