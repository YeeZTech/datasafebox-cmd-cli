/**
 * 安全域是否处于「不可再变更」的状态。
 *
 * 判据与桌面客户端 qml/Logic/DomainUtils.js:187-190 的 isDomainInactiveStatus 一致，
 * 也与网关自己的 bridge::IsDomainInactive（src/cli/sdk_facade.cpp:1051-1053）一致：
 * **创建失败与已关闭同为停用态**。
 *
 * 这里之前只比 "已关闭"，于是同步失败（statusText = "创建失败"）的安全域徽标是绿色、
 * 编辑描述/加可见用户/建实例全部可点，点下去必然被后端拒。
 *
 * "停用"/"已停用"/"停用中" 后端从不下发（DomainStatusText 只吐三种值），保留只是为了
 * 与桌面端同口径——万一哪天网关改了文案，这里不必跟着改第二遍。
 */
export function isDomainInactiveStatus(statusText: string | undefined): boolean {
  const s = (statusText ?? "").trim();
  return s === "已关闭" || s === "创建失败" || s === "停用" || s === "已停用" || s === "停用中";
}
