/**
 * 后端数值码 → 展示用的语义 key。
 *
 * 网关对每个状态都下发了一对字段：中文文案（`statusText` / `payerText` /
 * `localityReason` / `stageText` / `directionText`）和数值码（`instanceStatus` /
 * `domainStatus` / `payType` / `locality` / `stage` / `direction`）。
 * **前端只认数值码**——中文文案在英文界面下没法用，而且拿它当判定依据的话，
 * 网关哪天改一个字，这边的配色和门禁就会静默失配。
 *
 * 判定逻辑逐条镜像网关侧的 `namespace bridge`（src/cli/sdk_facade.cpp:1046-1156），
 * 改这里之前先去看那边，两边必须同口径。
 *
 * 桌面端对应物是 qml/Theme/Colors.qml:177-203 的 translateStatus()，但那份实现
 * 是拿中文串做 if 比对的，而且漏了 `未知状态(%1)` 分支（英文界面下照样漏中文）。
 * 这里的 `unknown` 分支就是补它那个洞。
 */
import {
  InstanceLocality,
  type AuditInfo,
  type DomainInfo,
  type InstanceInfo,
} from "../api/client";
import { useT } from "../i18n";
import type { MsgKey } from "../i18n/zh";

/** 状态徽标/圆点认的语义 key。配色表与 tokens.css 的 [data-status] 都以此为键。 */
export type StatusKey =
  | "normal"
  | "running"
  | "closed"
  | "createFailed"
  | "pending"
  | "approved"
  | "rejected"
  | "ended"
  | "paused"
  | "expired"
  | "suspended"
  | "unknown";

/**
 * 一个状态的完整描述。带上 `code` 是为了 `unknown` 分支能显示成"未知状态(7)"
 * ——只给 key 的话，那句话里就没数字可填了。
 */
export interface Status {
  key: StatusKey;
  code: number;
}

/**
 * 取一个状态的展示文案。`unknown` 分支会把原始码填进去（"未知状态(7)"），
 * 别让裸数字或空串漏到状态列里。
 */
export function useStatusText(): (status: Status) => string {
  const t = useT();
  return (status: Status) =>
    status.key === "unknown"
      ? t("status.unknown", { code: status.code })
      : t(`status.${status.key}`);
}

/** dscc 的同步状态：3 = 同步失败。见 sdk_facade.cpp 的 kDomainSyncStatusFailed。 */
const kSyncStatusFailed = 3;

/** dscc 的安全域状态：0 = 已关闭。 */
const kDomainStatusClosed = 0;

// ---- 安全域 ----

/**
 * 镜像 bridge::IsDomainCreateFailed（src/cli/sdk_facade.cpp:1046-1049）。
 * 同步失败的安全域后端从没收到过，它拿的还是本地生成的 TMP_D 临时编号。
 */
export function isDomainCreateFailed(domain: DomainInfo): boolean {
  return domain.syncStatus === kSyncStatusFailed && domain.domainCode.startsWith("TMP_D");
}

/** 镜像 bridge::DomainStatusText（sdk_facade.cpp:1055-1061）：失败判定先于状态码。 */
export function domainStatus(domain: DomainInfo): Status {
  if (isDomainCreateFailed(domain)) {
    return { key: "createFailed", code: domain.domainStatus };
  }
  return {
    key: domain.domainStatus === kDomainStatusClosed ? "closed" : "running",
    code: domain.domainStatus,
  };
}

/**
 * 安全域是否处于「不可再变更」的状态——镜像 bridge::IsDomainInactive
 * （sdk_facade.cpp:1051-1053）：**创建失败与已关闭同为停用态**。
 *
 * 创建失败的安全域同样不能再编辑描述、加可见用户或建实例，只能移除；
 * 放行的话用户点下去必然被后端拒。
 */
export function isDomainInactive(domain: DomainInfo | undefined): boolean {
  if (!domain) return false;
  const key = domainStatus(domain).key;
  return key === "closed" || key === "createFailed";
}

// ---- 安全域实例 ----

/** 镜像 bridge::IsInstanceCreateFailed（sdk_facade.cpp:1063-1066）。 */
export function isInstanceCreateFailed(instance: InstanceInfo): boolean {
  return instance.syncStatus === kSyncStatusFailed && instance.instanceCode.startsWith("TMP_I");
}

const kInstanceStatusKeys: Record<number, StatusKey> = {
  0: "pending",
  1: "approved",
  2: "rejected",
  3: "running",
  4: "ended",
  5: "paused",   // 欠费停服，由后端 BillingScheduleTask 从运行中压过来
  6: "expired",  // 授权到期
};

/**
 * 镜像 bridge::InstanceStatusText（sdk_facade.cpp:1084-1110）。
 *
 * **失败判定必须先于状态码**：同步失败的实例 instance_status 还停在建库时写死的
 * 0，按状态码渲染就成了"待审核"——一条谁也审不了的申请。
 */
export function instanceStatus(instance: InstanceInfo): Status {
  if (isInstanceCreateFailed(instance)) {
    return { key: "createFailed", code: instance.instanceStatus };
  }
  return {
    key: kInstanceStatusKeys[instance.instanceStatus] ?? "unknown",
    code: instance.instanceStatus,
  };
}

// ---- 审核条目 ----

const kAuditStatusKeys: Record<number, StatusKey> = {
  0: "pending",
  1: "approved",
  2: "rejected",
  3: "expired",
};

/** 镜像 bridge::AuditStatusText（sdk_facade.cpp:1131-1144）。 */
export function auditStatus(status: number): Status {
  return { key: kAuditStatusKeys[status] ?? "unknown", code: status };
}

/** 审核条目本身带 status 字段，这是给表格/详情弹窗用的便捷重载。 */
export function auditInfoStatus(audit: AuditInfo): Status {
  return auditStatus(audit.status);
}

// ---- 其余「网关中文文案 → 数值码」的派生 ----

/** 镜像 bridge::PayerText（sdk_facade.cpp:1146-1156）：0 免付 / 2 使用方 / 其余创建方。 */
export function payerKey(payType: number): MsgKey {
  if (payType === 0) return "payer.free";
  if (payType === 2) return "payer.user";
  return "payer.creator";
}

/**
 * 镜像 bridge::InstanceLocalityReasonText（sdk_facade.cpp:1072-1082）。
 * 数据盘可用时没有原因可说，返回 null。
 */
export function localityReasonKey(locality: number | undefined, storageMode?: string): MsgKey | null {
  if (storageMode === "directory") {
    if (locality === InstanceLocality.NotOnThisMachine) return "locality.directoryNotLocal";
    if (locality === InstanceLocality.DeviceMissing) return "locality.directoryMissing";
  }
  switch (locality ?? InstanceLocality.Available) {
    case InstanceLocality.NotOnThisMachine:
      return "locality.notOnThisMachine";
    case InstanceLocality.DeviceMissing:
      return "locality.deviceMissing";
    default:
      return null;
  }
}

/** 镜像 web::JobStageText（src/web/job_registry.cpp:85-99）。 */
export function stageKey(stage: number | undefined): MsgKey | null {
  switch (stage) {
    case 0: return "stage.creatingRoom";
    case 1: return "stage.waitingPeer";
    case 2: return "stage.connecting";
    case 3: return "stage.transferring";
    case 4: return "stage.finished";
    default: return null;
  }
}

/** 镜像 web::TransferStatusText（src/web/job_registry.cpp:101-114）。 */
export function transferStatusKey(status: number): MsgKey {
  switch (status) {
    case 0: return "transferStatus.transferring";
    case 1: return "transferStatus.completed";
    case 2: return "transferStatus.failed";
    case 3: return "transferStatus.canceled";
    default: return "transferStatus.unknown";
  }
}

/** 镜像 web::ToJson(TransferRecordInfo)（src/web/json_mapper.cpp:224-226）：2 为接收。 */
export function transferDirectionKey(direction: number): MsgKey {
  return direction === 2 ? "transferDirection.receive" : "transferDirection.send";
}

/** 内核事件类型（KernelEvent.type），与 dv events 的输出保持一致。 */
export function kernelEventKey(type: number): MsgKey | null {
  switch (type) {
    case 0: return "event.fileAccessDenied";
    case 1: return "event.exfiltrationDenied";
    case 2: return "event.networkDenied";
    case 3: return "event.ipcDenied";
    case 4: return "event.ptraceDenied";
    default: return null;
  }
}
