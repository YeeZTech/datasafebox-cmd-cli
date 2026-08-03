// authUserId -> 用户认证名的解析，与 CLI 的 cli_support::ResolveDisplayName
// （src/cli/command_support.cpp）保持同一套取值顺序，避免两端对同一条记录显示不同的人。
//
// 为什么需要这层：后端各处返回的都是 auth_user_id（形如 oi8VE6nogQDBuo_sBZm_ArS9M4eU），
// 那是 Casdoor 的内部标识，对人没有意义。认证名（形如 dsid_kgmqtfgffs）只在三个地方
// 拿得到：当前会话、安全域的可见用户列表、本地 visible_user 表（经 /api/users/{id}）。
// 注意本地库的 domain 表只存创建者的 auth_user_id，visible_user 表也没有 display_name
// 列——所以既不能指望 DomainInfo.creatorUserName，也不能优先用 displayName，
// 那正是此前各页面回落到裸 id 的原因。
import { userApi, type SessionInfo, type VisibleUser } from "./client";

// 已问过的 authUserId -> 认证名（问不到则为空串）。同一个 id 会在创建方、申请方、
// 实例创建者等多处重复出现，缓存在模块级，免得每张表每一行都打一次接口。
const cache = new Map<string, string>();

/** 认证名 > 显示名 > 账号，同 ResolveDisplayName 的回落顺序。 */
function pickName(user: VisibleUser): string {
  return user.authUserName?.trim() || user.displayName?.trim() || user.account?.trim() || "";
}

export interface UserNameSource {
  session: SessionInfo | null;
  /** 当前安全域的可见用户列表（DomainInfo.visibleUsers），有就传。 */
  visibleUsers?: VisibleUser[];
}

/** 只用手头已有的信息解析，不发请求。解析不出返回空串。 */
export function lookupUserName(userId: string, source: UserNameSource): string {
  const id = userId?.trim();
  if (!id) return "";

  const { session } = source;
  if (session && id === session.userId?.trim()) {
    const name = session.userName?.trim() || session.displayName?.trim();
    if (name) return name;
  }

  const matched = source.visibleUsers?.find((u) => u.authUserId?.trim() === id);
  if (matched) {
    const name = pickName(matched);
    if (name) return name;
  }

  return cache.get(id) ?? "";
}

/**
 * 预热缓存：把上面解析不出的 id 逐个问一次 /api/users/{id}（网关查本地 visible_user
 * 表，同 CLI 的 DetailVisibleUser）。表格渲染前 await 一次，随后的 lookupUserName
 * 就是同步且完整的，不必让每一行各自发请求再触发重渲染。
 */
export async function warmUserNames(userIds: string[], source: UserNameSource): Promise<void> {
  const pending = Array.from(new Set(userIds.map((id) => id?.trim()).filter(Boolean)))
    .filter((id) => !lookupUserName(id, source) && !cache.has(id));
  if (pending.length === 0) return;

  await Promise.all(pending.map(async (id) => {
    try {
      cache.set(id, pickName(await userApi.detail(id)));
    } catch {
      // 查不到就是查不到（比如申请人已被移出可见用户列表）。记一个空结果，
      // 避免同一个 id 在每次刷新时反复重试。
      cache.set(id, "");
    }
  }));
}

/** 解析成可展示的文案；解析不出时原样返回 id，与 CLI 的兜底一致。 */
export function userNameOr(userId: string, source: UserNameSource): string {
  return lookupUserName(userId, source) || userId;
}
