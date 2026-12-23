import { useCallback, useEffect, useRef, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";

import {
  ApiError, auditApi, domainApi, instanceApi, jobApi, recordApi, transferApi,
  type AuditInfo, type DomainInfo, type EncryptRecord, type InstanceInfo, type SessionInfo,
} from "../api/client";
import { jobPercent, useJobStream, useTransferStream } from "../api/jobs";
import { userNameOr, warmUserNames } from "../api/userNames";
import { errorText } from "../api/useAsyncAction";
import { formatBytes } from "../utils/format";
import {
  auditStatus, domainStatus, instanceStatus, isDomainInactive, payerKey, stageKey, useStatusText,
  type Status,
} from "../utils/status";
import { ServerFilePicker } from "../components/FilePicker";
import {
  Card, DIALOG_INSTANCE_AUTHORIZED_COLOR, DIALOG_STATUS_COLORS, DialogStatusBadge,
  ErrorNotice, GridTable, Pagination, ProgressBar, Toast,
} from "../components/ui";
import { AddVisibleUserModal } from "../components/AddVisibleUserModal";
import { useT } from "../i18n";

function StatusBadge({ status }: { status: Status }) {
  // 按 StatusKey 查 DIALOG_STATUS_COLORS（与 Qt 的 Colors.statusColors 同一份色板）。
  // 早先这里是 `已关闭 ? 灰 : 绿` 的二元判断，"创建失败" 落进 else 分支被涂成绿色；
  // 后来改成查表但仍以中文串为键，英文界面下会整体退化成兜底色。现在键是语义码，
  // 且 Record<StatusKey, …> 保证漏一个状态就编译不过。
  const statusText = useStatusText();
  const c = DIALOG_STATUS_COLORS[status.key];
  return (
    <span
      style={{
        display: "inline-flex",
        alignItems: "center",
        height: 24,
        paddingLeft: 8,
        paddingRight: 8,
        borderRadius: "var(--radius-badge)",
        fontSize: "var(--font-small)",
        background: c.bg,
        border: `1px solid ${c.border}`,
        color: c.text,
        whiteSpace: "nowrap",
      }}
    >
      {statusText(status)}
    </span>
  );
}

/** 三个详情弹窗共用的头部：20px 粗标题 + 圆形悬浮态关闭按钮，取自 Qt BaseDialog。 */
function DialogHeader({ title, onClose }: { title: string; onClose: () => void }) {
  return (
    <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 16 }}>
      <h2 style={{ fontSize: "18px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>{title}</h2>
      <button
        onClick={onClose}
        style={{
          width: 24, height: 24, borderRadius: 12, border: "none", background: "transparent",
          color: "var(--text-label)", fontSize: "18px", cursor: "pointer", display: "flex",
          alignItems: "center", justifyContent: "center", padding: 0, lineHeight: 1,
          transition: "background-color 120ms, color 120ms",
        }}
        onMouseEnter={(e) => { e.currentTarget.style.background = "#E8F0FE"; e.currentTarget.style.color = "var(--color-primary)"; }}
        onMouseLeave={(e) => { e.currentTarget.style.background = "transparent"; e.currentTarget.style.color = "var(--text-label)"; }}
      >×</button>
    </div>
  );
}

/** 三个详情弹窗共用的"拒绝/同意"操作按钮：颜色、圆角取自 Qt SecondaryButton(accent)/PrimaryButton。 */
function DialogAuditActions({ onReject, onApprove }: { onReject: () => void; onApprove: () => void }) {
  const t = useT();
  return (
    <div style={{ display: "flex", justifyContent: "flex-end", gap: 8, marginTop: 12 }}>
      <button
        onClick={onReject}
        style={{
          height: 36, minWidth: 88, padding: "0 16px", borderRadius: "var(--radius-button)",
          background: "#FFFFFF", color: "var(--text-label)", border: "1px solid var(--border-field)",
          cursor: "pointer", fontSize: "14px", transition: "background-color 120ms, border-color 120ms",
        }}
        onMouseEnter={(e) => { e.currentTarget.style.background = "#E8F8FF"; e.currentTarget.style.borderColor = "#79AECD"; }}
        onMouseLeave={(e) => { e.currentTarget.style.background = "#FFFFFF"; e.currentTarget.style.borderColor = "var(--border-field)"; }}
        onMouseDown={(e) => { e.currentTarget.style.background = "#BEDBFF"; e.currentTarget.style.borderColor = "#ADD3E6"; }}
        onMouseUp={(e) => { e.currentTarget.style.background = "#E8F8FF"; e.currentTarget.style.borderColor = "#79AECD"; }}
      >{t("audit.reject")}</button>
      <button
        onClick={onApprove}
        style={{
          height: 36, minWidth: 88, padding: "0 16px", borderRadius: "var(--radius-button)",
          border: "none", background: "var(--color-primary)", color: "var(--color-primary-text)",
          cursor: "pointer", fontSize: "14px", transition: "background-color 120ms",
        }}
        onMouseEnter={(e) => { e.currentTarget.style.background = "#2A6A9A"; }}
        onMouseLeave={(e) => { e.currentTarget.style.background = "var(--color-primary)"; }}
        onMouseDown={(e) => { e.currentTarget.style.background = "#063367"; }}
        onMouseUp={(e) => { e.currentTarget.style.background = "#2A6A9A"; }}
      >{t("audit.approve")}</button>
    </div>
  );
}

export default function DomainDetailPage({
  domains,
  instances,
  session,
  refreshVersion = 0,
  onDomainChanged,
}: {
  domains: DomainInfo[];
  instances?: InstanceInfo[];
  /** 当前会话：创建方/申请方是本人时，认证名只能从这里取（后端不回填）。 */
  session?: SessionInfo | null;
  /** 由外壳 SSE 实时推送递增，触发详情与审核队列即时静默刷新。 */
  refreshVersion?: number;
  /** 任何安全域变更成功后调用，让外壳重新拉取（后端可能同时改了别的字段）。 */
  onDomainChanged?: () => void;
}) {
  const t = useT();
  const { code = "" } = useParams();
  const navigate = useNavigate();
  const [domain, setDomain] = useState<DomainInfo | null>(null);
  // domain 目前是不是来自详情接口（否则只是外壳列表里的占位，见下方加载 effect）。
  const [detailLoaded, setDetailLoaded] = useState(false);
  const [error, setError] = useState("");
  const [showTooltip, setShowTooltip] = useState(false);
  const [showUserModal, setShowUserModal] = useState(false);
  const [editingDescription, setEditingDescription] = useState(false);
  const [editDescriptionText, setEditDescriptionText] = useState("");
  const [showInstanceModal, setShowInstanceModal] = useState(false);
  const [selectedInstance, setSelectedInstance] = useState<{
    applicant: string;
    name: string;
    created: string;
    expiry: string;
    status: Status;
    instanceCode: string;
    size: string;
    fee: string;
  } | null>(null);

  const [showWhitelistModal, setShowWhitelistModal] = useState(false);
  const [selectedWhitelist, setSelectedWhitelist] = useState<{
    applyId: string;
    applicant: string;
    instance: string;
    instanceCode: string;
    app: string;
    created: string;
    expiry: string;
    status: Status;
    files: number;
    dependencyFiles: { name: string; hash: string }[];
    // 回传给 auditApi.decide 的申请编号。
    applyCode?: string;
    // CoreLib 按申请编号批量审批同一份申请下的全部文件，但仍要求传一个属于该
    // 申请的 fileCode 作为锚点（同 dv audit whitelist 用 matches.front().file_code）；
    // 取分组里第一条 AuditInfo 的 fileCode 即可，不需要精确到"哪一个"文件。
    fileCode?: string;
    applyReason?: string;
    rejectReason?: string;
  } | null>(null);

  const [showExportModal, setShowExportModal] = useState(false);
  const [selectedExport, setSelectedExport] = useState<{
    applyId: string;
    applicant: string;
    instance: string;
    instanceCode: string;
    fileSize: string;
    created: string;
    status: Status;
    files: number;
    fileName: string;
    fileHash?: string;
    applyReason?: string;
    rejectReason?: string;
    // 回传给 auditApi.decide 的申请编号/文件编号。
    applyCode?: string;
    fileCode?: string;
  } | null>(null);
  const [auditRejectReason, setAuditRejectReason] = useState("");
  const [exportHashCopied, setExportHashCopied] = useState(false);

  const [showEncryptModal, setShowEncryptModal] = useState(false);
  // 使用方（非创建者）点击"加密文件至此安全域"时的提示弹窗，对应 Qt 端
  // UserEncryptHintDialog：加密只能由创建者执行，使用方点了不弹真正的加密
  // 弹窗，只提示"接收加密文件即可"。
  const [showEncryptHint, setShowEncryptHint] = useState(false);

  const [showEncryptSuccessModal, setShowEncryptSuccessModal] = useState(false);
  const [showGuide, setShowGuide] = useState(false);
  const [guideStep, setGuideStep] = useState(1);
  const [guideDontShowAgain, setGuideDontShowAgain] = useState(false);
  const encryptBtnRef = useRef<HTMLButtonElement>(null);
  const createInstanceBtnRef = useRef<HTMLButtonElement>(null);
  const visibleUsersRef = useRef<HTMLDivElement>(null);
  const instancesCardRef = useRef<HTMLElement>(null);
  const whitelistCardRef = useRef<HTMLElement>(null);
  const exportCardRef = useRef<HTMLElement>(null);
  const [guideTooltipStyle, setGuideTooltipStyle] = useState<React.CSSProperties>({});
  const [guideArrowUp, setGuideArrowUp] = useState(true);
  const [guideReady, setGuideReady] = useState(true);
  const [showRemoveConfirmModal, setShowRemoveConfirmModal] = useState(false);
  const [showTransferModal, setShowTransferModal] = useState(false);
  const [copiedPickupCode, setCopiedPickupCode] = useState(false);
  const [copiedCommand, setCopiedCommand] = useState(false);

  // 安全域变更（描述/可见用户/停用/归档/删除）的 in-flight 与错误出口。
  const [actionPending, setActionPending] = useState(false);
  const [actionError, setActionError] = useState("");
  // 归档/恢复成功提示，对应 main.qml 的 window.showArchiveToast("Archived/Restored
  // successfully")；停用/移除/描述/可见用户改动走已有的错误 Toast 出口即可，唯独
  // 归档类操作在 Qt 端专门有这条成功反馈。
  const [actionNotice, setActionNotice] = useState("");

  // ---- 加密：真实作业 ----
  // 选中的是 dvagentd 主机上的绝对路径（经服务端文件选择器取得），不是浏览器
  // <input type=file> 那个只有文件名的东西。
  const [encryptSrcPath, setEncryptSrcPath] = useState("");
  const [encryptOutDir, setEncryptOutDir] = useState("");
  const [encryptJobId, setEncryptJobId] = useState<string | null>(null);
  const [showSrcPicker, setShowSrcPicker] = useState(false);
  const [showOutPicker, setShowOutPicker] = useState(false);
  const encryptJob = useJobStream(encryptJobId);
  const isEncrypting = encryptJobId !== null && !encryptJob.done;
  // 加密流水由守护进程持久化在 domain.db 中，页面刷新后仍可拉取展示。
  const [encryptedFiles, setEncryptedFiles] = useState<EncryptRecord[]>([]);

  const loadEncryptRecords = useCallback(() => {
    if (!code) {
      setEncryptedFiles([]);
      return;
    }
    recordApi.encrypt(code, 50)
      .then((r) => setEncryptedFiles(r.records))
      .catch(() => undefined);
  }, [code]);
  useEffect(loadEncryptRecords, [loadEncryptRecords]);

  // ---- 传输：后台任务 ----
  // 传输归守护进程所有，关掉页面不会中断（取件码有效期 1 小时）。
  const [transferPath, setTransferPath] = useState("");
  const [transferId, setTransferId] = useState<string | null>(null);
  const [showTransferPicker, setShowTransferPicker] = useState(false);
  const transferJob = useTransferStream(transferId);
  const pickupCode = transferJob.roomCode ?? "";

  // 加密完成：刷新流水并弹成功框。
  useEffect(() => {
    if (!encryptJob.done || !encryptJob.ok) return;
    if (!encryptJob.resultPath) return;
    loadEncryptRecords();
    setShowEncryptModal(false);
    setShowEncryptSuccessModal(true);
  }, [encryptJob.done, encryptJob.ok, encryptJob.resultPath, loadEncryptRecords]);

  const closeEncryptModal = () => {
    setShowEncryptModal(false);
    setEncryptSrcPath("");
    setEncryptOutDir("");
    setEncryptJobId(null);
  };

  const startEncrypt = async () => {
    if (!domain || !encryptSrcPath || isEncrypting) return;
    setActionError("");
    try {
      // dstFile 留空即由守护进程推导 <源文件名>.sealed（重名自动追加 " (N)"）：
      // 重名判定要 stat 目标目录，浏览器做不到。
      const result = await jobApi.encrypt({
        srcFile: encryptSrcPath,
        dstFile: encryptOutDir || undefined,
        publicKey: domain.domainPubKey,
        domainCode: domain.domainCode,
      });
      setEncryptJobId(result.jobId);
    } catch (e) {
      setActionError(errorText(e));
    }
  };

  const startTransfer = async (path: string) => {
    if (!path) return;
    setActionError("");
    setTransferId(null);
    try {
      const result = await transferApi.send(path, domain?.domainCode);
      setTransferPath(path);
      setTransferId(result.transferId);
      setShowTransferModal(true);
    } catch (e) {
      setActionError(errorText(e));
    }
  };

  const cancelTransfer = async () => {
    if (!transferId) return;
    await transferApi.cancel(transferId).catch(() => undefined);
  };

  // 计算引导提示框位置
  useEffect(() => {
    if (!showGuide) return;

    const tipW = guideStep === 4 ? 460 : 380;
    const tipH = guideStep === 4 ? 340 : 200;

    const mainEl = document.querySelector("main");
    if (!mainEl) return;

    const doCalc = (ready: boolean) => {
      let btn: HTMLElement | null = null;
      if (guideStep === 1) btn = encryptBtnRef.current;
      else if (guideStep === 2) btn = createInstanceBtnRef.current;
      else if (guideStep === 3) btn = visibleUsersRef.current;
      else if (guideStep === 4) btn = instancesCardRef.current;
      else if (guideStep === 5) btn = whitelistCardRef.current;
      else if (guideStep === 6) btn = exportCardRef.current;

      if (btn) {
        const rect = btn.getBoundingClientRect();
        const vw = window.innerWidth;
        const vh = window.innerHeight;

        let left = rect.left + rect.width / 2;
        if (left + tipW / 2 > vw - 8) left = vw - tipW / 2 - 8;
        if (left - tipW / 2 < 8) left = tipW / 2 + 8;

        let top: number;
        let arrowUp: boolean;

        if (guideStep === 3 || guideStep === 4 || guideStep === 5 || guideStep === 6) {
          top = rect.top - tipH - 12;
          arrowUp = false;
          if (top < 8) {
            top = rect.bottom + 12;
            arrowUp = true;
          }
        } else {
          top = rect.bottom + 12;
          arrowUp = true;
          if (top + tipH > vh - 8) {
            top = rect.top - tipH - 12;
            arrowUp = false;
          }
        }

        setGuideArrowUp(arrowUp);
        setGuideTooltipStyle({
          position: "fixed",
          top,
          left,
          transform: "translateX(-50%)",
        });
        setGuideReady(ready);
      }
    };

    if (guideStep === 4 || guideStep === 5 || guideStep === 6) {
      // 先隐藏弹窗
      setGuideReady(false);

      const card = guideStep === 4 ? instancesCardRef.current : guideStep === 5 ? whitelistCardRef.current : exportCardRef.current;
      if (card) {
        const cardRect = card.getBoundingClientRect();
        const cardH = cardRect.height;
        const cardDocY = cardRect.top + mainEl.scrollTop;
        const vh = window.innerHeight;
        const targetCardTopInViewport = vh / 2 + (tipH + 12 - cardH) / 2;
        const scrollTarget = cardDocY - targetCardTopInViewport;
        mainEl.scrollTo({ top: Math.max(0, scrollTarget), behavior: "smooth" });
      }

      // 用 setTimeout 等待平滑滚动完成（约400ms）
      const timer = setTimeout(() => {
        doCalc(true);
      }, 400);
      return () => clearTimeout(timer);
    } else {
      setGuideReady(true);
      const timer = setTimeout(() => doCalc(true), 50);
      return () => clearTimeout(timer);
    }
  }, [showGuide, guideStep]);

  const [instancePage, setInstancePage] = useState(1);
  const [whitelistPage, setWhitelistPage] = useState(1);
  const [exportPage, setExportPage] = useState(1);

  // 三张子表格的行类型，分别从 instanceApi.list / auditApi.list("whitelist"|"export") 派生。
  type InstanceRow = {
    applicant: string;
    name: string;
    created: string;
    expiry: string;
    status: Status;
    instanceCode: string;
    size: string;
    fee: string;
  };
  type WhitelistRow = {
    applicant: string;
    instance: string;
    instanceCode: string;
    app: string;
    files: number;
    created: string;
    status: Status;
    applyCode?: string;
    /** 授权期限文案，由后端按 UTC+8 渲染（0 = 永久授权）。 */
    expiry?: string;
    dependencyFiles?: { name: string; hash: string }[];
    /** 分组内第一条 AuditInfo 的 fileCode，审批时作为锚点传给 auditApi.decide。 */
    fileCode?: string;
    applyReason?: string;
    rejectReason?: string;
  };
  type ExportRow = {
    applicant: string;
    instance: string;
    instanceCode: string;
    fileSize: string;
    created: string;
    status: Status;
    applyCode?: string;
    fileCode?: string;
    fileName?: string;
    fileHash?: string;
    applyReason?: string;
    rejectReason?: string;
  };

  const [instanceRows, setInstanceRows] = useState<InstanceRow[]>([]);
  const [whitelistRows, setWhitelistRows] = useState<WhitelistRow[]>([]);
  const [exportRows, setExportRows] = useState<ExportRow[]>([]);

  const pageSize = 5;

  // 页面上的"创建方""申请方"展示的是用户认证名（dsid_xxx），不是 auth_user_id。
  // 解析顺序见 api/userNames.ts，与 dv 的 ResolveDisplayName 一致。
  const nameSource = { session: session ?? null, visibleUsers: domain?.visibleUsers };

  function resolveDisplayName(userId: string): string {
    if (!userId) return userId;
    const name = userNameOr(userId, nameSource);
    if (name !== userId) return name;
    // 创建者兜底：本地库的 domain 表只存 auth_user_id。详情接口（CoreLib
    // DetailDomainInfo）会去 SSO 查一次，把典枢号填进 creatorUserName；列表接口
    // 不查，填的就是 auth_user_id 本身——所以这个值只有来自详情时才有意义。
    if (domain && userId === domain.creatorUserId) {
      return domain.creatorUserName || domain.creatorDisplayName || userId;
    }
    return userId;
  }

  // 占位阶段解析不出名字就先显示"-"（Qt 端这时是空的），不要先闪一下
  // auth_user_id、等详情回来再换成典枢号。
  function creatorText(): string {
    if (!domain) return "-";
    const name = resolveDisplayName(domain.creatorUserId);
    return !detailLoaded && name === domain.creatorUserId ? "-" : name;
  }

  // 用 instances prop 把实例编号解析成实例名称，找不到就原样展示编号。
  function resolveInstanceName(instanceCode: string): string {
    return instances?.find(i => i.instanceCode === instanceCode)?.instanceName || instanceCode;
  }

  // 这里刻意不用 toLocaleDateString()：它跟随**浏览器**语言，会和页面上其他所有
  // 日期（网关按 yyyy-MM-dd HH:mm:ss / UTC+8 渲染好后下发）对不上，而且和界面
  // 语言设置也不同步——切成英文界面时它未必跟着变。yyyy-MM-dd 本身是语言中立的。
  function formatDate(ms: number): string {
    const d = new Date(ms);
    const pad = (n: number) => String(n).padStart(2, "0");
    return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}`;
  }

  function formatFileSize(bytes: number): string {
    if (!bytes || bytes <= 0) return "0B";
    const units = ["B", "KB", "MB", "GB", "TB"];
    let value = bytes;
    let idx = 0;
    while (value >= 1024 && idx < units.length - 1) {
      value /= 1024;
      idx++;
    }
    const rounded = idx === 0 ? Math.round(value) : Math.round(value * 10) / 10;
    return `${rounded}${units[idx]}`;
  }

  // 加载"相关安全域实例"表格：直接向后端查询该域下的实例列表（而不是依赖
  // App.tsx 传入的 instances prop——那份数据在本页面完成审核操作后不会自动
  // 刷新，会导致同意/拒绝后表格看起来"没反应"）。
  // silent：后台自动刷新（见下方轮询 effect）用，一次网络抖动不该把整页替换成
  // 错误态——那种失败只在下一轮轮询里静默重试，不通过 setError 打断当前页面。
  function loadInstancesTable(options?: { silent?: boolean }) {
    if (!code) return;
    instanceApi.list(code)
      // 先把这批创建者的认证名问齐，再一次性建表：resolveDisplayName 是同步的，
      // 缓存没热就会把裸 id 写进行里，而行里的值之后不会再重算。
      .then(async ({ instances: domainInstances }) => {
        await warmUserNames(domainInstances.map(i => i.creatorUserId), nameSource);
        setInstanceRows(domainInstances.map(i => ({
          applicant: resolveDisplayName(i.creatorUserId),
          name: i.instanceName,
          created: i.createdAtText,
          expiry: i.expireAt ? formatDate(i.expireAt) : t("common.permanent"),
          status: instanceStatus(i),
          instanceCode: i.instanceCode,
          size: formatBytes(i.volumnSize),
          fee: "-",
        })));
      })
      .catch((e: ApiError) => { if (!options?.silent) setError(e.message); });
  }

  // 加载"应用白名单审核"表格：真实数据按 applyCode 分组（一次申请 = 一个可执行
  // 文件 + 若干 ldd 依赖，对应真实的 /api/audits?type=whitelist 返回形状）。
  function loadWhitelistTable(options?: { silent?: boolean }) {
    if (!code) return;
    auditApi.list("whitelist", code)
      .then(async ({ audits }) => {
        await warmUserNames(audits.map(a => a.applicantUserId), nameSource);
        const groups = new Map<string, AuditInfo[]>();
        audits.forEach(a => {
          const list = groups.get(a.applyCode);
          if (list) list.push(a);
          else groups.set(a.applyCode, [a]);
        });
        setWhitelistRows(Array.from(groups.values()).map(group => {
          // 主程序那条给状态、时限与 fileCode；命令行那条（fileName 里存的就是整条
          // 命令行，网关解析后放在 cmdlineText）才说得清到底批了什么——同一个
          // 可执行文件可以有多条按命令行授权，只显示程序名等于让人盲签。
          const first = group.find(a => a.isMaster) ?? group[0];
          const argv = group.find(a => a.cmdlineText);
          return {
            applicant: resolveDisplayName(first.applicantUserId),
            instance: resolveInstanceName(first.instanceCode),
            instanceCode: first.instanceCode,
            app: argv?.cmdlineText || first.fileName || "-",
            files: group.length,
            created: first.createdAtText,
            status: auditStatus(first.status),
            applyCode: first.applyCode,
            // 后端已按 UTC+8 渲染好并标注了时区，前端不再二次格式化：期限以 GMT+8
            // 存储，按本机时区重排会显示成与用户填写不同的日期。
            // 但 expireAt <= 0 时后端给的是中文"永久"（utils::FormatExpireDate），
            // 那一句必须走词典——日期部分是语言中立的，只有它不是。
            expiry: first.expireAt ? (first.expireAtText || "-") : t("common.permanent"),
            dependencyFiles: group.map(g => ({
              // 命令行本身直接展示，避免在有限表格空间里重复无信息量的前缀。
              name: g.cmdlineText || g.fileName,
              hash: g.fileHash || "-",
            })),
            fileCode: first.fileCode,
            applyReason: first.applyReason?.trim() || group.find(g => g.applyReason?.trim())?.applyReason?.trim() || "",
            rejectReason: first.rejectReason?.trim() || group.find(g => g.rejectReason?.trim())?.rejectReason?.trim() || "",
          };
        }));
      })
      .catch((e: ApiError) => { if (!options?.silent) setError(e.message); });
  }

  // 加载"文件导出审核"表格：不分组，每条 AuditInfo 对应一行，与真实的
  // `dv audit list --type export`（按文件展示）语义一致。
  function loadExportsTable(options?: { silent?: boolean }) {
    if (!code) return;
    auditApi.list("export", code)
      .then(async ({ audits }) => {
        await warmUserNames(audits.map(a => a.applicantUserId), nameSource);
        setExportRows(audits.map(a => ({
          applicant: resolveDisplayName(a.applicantUserId),
          instance: resolveInstanceName(a.instanceCode),
          instanceCode: a.instanceCode,
          fileSize: formatFileSize(a.fileSize),
          created: a.createdAtText,
          status: auditStatus(a.status),
          applyCode: a.applyCode,
          fileCode: a.fileCode,
          fileName: a.fileName,
          fileHash: a.fileHash || "",
          applyReason: a.applyReason?.trim() || "",
          rejectReason: a.rejectReason?.trim() || "",
        })));
      })
      .catch((e: ApiError) => { if (!options?.silent) setError(e.message); });
  }

  // 将可见用户和实例名称映射序列化为稳定依赖键，避免 15s 轮询更新对象引用时
  // 反复重建审批表加载函数与定时器。
  const visibleUsersKey = (domain?.visibleUsers ?? []).map((u) => u.authUserId).join(",");
  const instanceNamesKey = (instances ?? [])
    .map((i) => `${i.instanceCode}:${i.instanceName}`)
    .join(",");

  // eslint-disable-next-line react-hooks/exhaustive-deps
  useEffect(loadInstancesTable, [code, instanceNamesKey, visibleUsersKey, session]);
  // eslint-disable-next-line react-hooks/exhaustive-deps
  useEffect(loadWhitelistTable, [code, instanceNamesKey, visibleUsersKey, session]);
  // eslint-disable-next-line react-hooks/exhaustive-deps
  useEffect(loadExportsTable, [code, instanceNamesKey, visibleUsersKey, session]);

  // 颜色取自 Colors.qml 的 statusColors；仅安全域实例表的"已授权"按
  // getInstanceStatusColor 显示为蓝色，白名单/导出表的"已授权"保持绿色。
  function StatusTag({ status, instance }: { status: Status; instance?: boolean }) {
    const statusText = useStatusText();
    const c = (instance && status.key === "approved")
      ? DIALOG_INSTANCE_AUTHORIZED_COLOR
      : DIALOG_STATUS_COLORS[status.key];
    return (
      <span style={{
        display: "inline-flex",
        alignItems: "center",
        height: 24,
        paddingLeft: 8,
        paddingRight: 8,
        borderRadius: "var(--radius-badge)",
        fontSize: "var(--font-small)",
        background: c.bg,
        border: `0.65px solid ${c.border}`,
        color: c.text,
        whiteSpace: "nowrap",
      }}>{statusText(status)}</span>
    );
  }

  // 首帧先用列表项占位，随后拉取详情作为准数据源；仅在 code 变化时重跑，
  // 避免轮询更新 domains 列表时用列表项覆盖已加载的详情数据。
  useEffect(() => {
    setError("");
    setShowEncryptSuccessModal(false);
    setDetailLoaded(false);
    const placeholder = domains.find((d) => d.domainCode === code) ?? null;
    setDomain(placeholder);
    let cancelled = false;
    domainApi.detail(code)
      .then((d) => {
        if (cancelled) return;
        setDomain(d);
        setDetailLoaded(true);
      })
      .catch((e: ApiError) => {
        if (cancelled) return;
        // 本地已查不到：外壳列表里那份占位正是过期数据，不能留着。
        if (isDomainGone(e)) markDomainGone(code);
        // 其余失败有占位就先用着，下一轮轮询会再拉一次详情；没有占位才整页报错。
        else if (!placeholder) setError(e.message);
      });
    return () => { cancelled = true; };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [code]);

  // 停用态 = 已关闭 **或** 创建失败，与桌面端 DomainUtils.isDomainInactiveStatus
  // 和网关的 IsDomainInactive 同口径。创建失败的安全域同样不能再编辑描述、加可见
  // 用户或建实例，只能移除。判据来自数值码，不比对网关下发的中文文案。
  const isDeactivated = isDomainInactive(domain ?? undefined);
  // canManage 由守护进程通过 dscc::ops::IsDomainManager 计算下发。
  const isCreator = !!domain && domain.canManage === true;
  // 仅安全域创建者且安全域未停用时可执行审批；普通成员仅可查看。
  const canAudit = isCreator && !isDeactivated;

  // 变更成功后重新拉一次详情，而不是就地改本地对象：后端会连带更新
  // updatedAt、状态等字段，本地拼出来的必然与真实记录有出入。
  const reloadDomain = async () => {
    if (!code) return;
    try {
      setDomain(await domainApi.detail(code));
      setDetailLoaded(true);
    } catch (e) {
      if (isDomainGone(e)) markDomainGone(code);
      else setActionError(errorText(e));
    }
    onDomainChanged?.();
  };

  // 本地库里已经没有这个域了：服务端删除了它（或当前账号已不在其可见用户里）
  // 之后，守护进程的周期同步会把本地记录连同可见用户一并删掉。页面若还停在旧
  // 数据上，之后任何操作都会被 CoreLib 以 "Domain record not found." 驳回——
  // 在"添加可见用户"里看起来就像典枢号填错了，其实和填的是谁无关。
  // 所以一旦确认它没了，就整页换成提示，并让外壳重拉列表，把侧边栏那一项也摘掉。
  // 详情接口只在"本地查不到"时回 code=5（api_routes.cpp），网络抖动不会误判。
  function isDomainGone(e: unknown): boolean {
    return e instanceof ApiError && e.code === 5;
  }
  // 请求在途时用户可能已切到别的域，过期的结论不能落到新页面上。
  const codeRef = useRef(code);
  codeRef.current = code;
  const markDomainGone = (checkedCode: string) => {
    if (checkedCode !== codeRef.current) return;
    setError(t("domain.gone"));
    onDomainChanged?.();
  };
  // 操作失败后复核一次：失败原因可能正是这个域已经不在了，不必等下一轮轮询。
  const recheckDomainExists = () => {
    const checkedCode = code;
    domainApi.detail(checkedCode).catch((e) => { if (isDomainGone(e)) markDomainGone(checkedCode); });
  };

  // 自动刷新：对齐 Qt 端 DsccBridge 的 15s 后台同步定时器
  // （kSyncTimerIntervalMs）—— 同步完成后 main.qml 的 onDataSynced 会调用
  // securityDomainDetail.reloadAllData()，把域概要 + 相关实例 + 白名单/导出
  // 审核原地刷新一遍，用户不需要手动刷新就能看到别人审核/新建的申请。
  // Web 端没有常驻的本地同步进程，用轮询代替；用静默版本（不经 setError/
  // setActionError）避免一次网络抖动就把整页面替换成错误态或弹出提示。
  //
  // tick 放进 ref：它每次渲染都要闭包到最新的 loader，但**定时器本身**只该在
  // code 变化时重建。把这些可变值直接写进依赖数组，会让每一轮刷新都
  // 顺手清掉并重建定时器，实际间隔被不断推后或挤在一起，根本不是稳定的 15s。
  const tickRef = useRef<() => void>(() => undefined);
  tickRef.current = () => {
    const checkedCode = code;
    // 不再顺带 onDomainChanged：侧边栏由外壳自己的 15s 轮询刷新（App.tsx），
    // 这里再触发一次只会让每轮请求翻倍，还会每 15s 多打一次远端的欠费接口。
    domainApi.detail(checkedCode).then((d) => {
      setDomain(d);
      setDetailLoaded(true);
    }).catch((e) => {
      // 其余失败仍按上面说的静默重试；只有"本地已查不到"是确定的结论。
      if (isDomainGone(e)) markDomainGone(checkedCode);
    });
    loadInstancesTable({ silent: true });
    loadWhitelistTable({ silent: true });
    loadExportsTable({ silent: true });
  };

  useEffect(() => {
    if (!code || refreshVersion === 0) return;
    tickRef.current();
  }, [code, refreshVersion]);

  useEffect(() => {
    if (!code) return;
    const timer = setInterval(() => tickRef.current(), 60000);
    return () => clearInterval(timer);
  }, [code]);

  /** 统一的变更执行器：跑接口 -> 失败弹 Toast -> 成功重新拉取。 */
  const runDomainAction = async (action: () => Promise<unknown>, options?: { skipReload?: boolean }) => {
    if (actionPending) return false;
    setActionPending(true);
    setActionError("");
    try {
      await action();
      if (!options?.skipReload) await reloadDomain();
      return true;
    } catch (e) {
      setActionError(errorText(e));
      recheckDomainExists();
      return false;
    } finally {
      setActionPending(false);
    }
  };

  const handleDeactivate = async () => {
    if (!domain || isDeactivated) return;
    await runDomainAction(() => domainApi.close(domain.domainCode));
  };

  const handleAddUser = async (account: string) => {
    // 用户名由网关经 Casdoor 解析成 authUserId（同 dv domain add-user）；账号不
    // 存在时后端会直接抛"未找到用户: xxx"，AddVisibleUserModal 会原样展示并
    // 保持弹窗打开——同创建安全域页"添加可见用户"弹窗走的同一个组件。
    if (!domain) return;
    try {
      await domainApi.addUser(domain.domainCode, account);
    } catch (e) {
      // 报错照常交给弹窗展示；若原因是域已不在，复核会把整页换成提示。
      recheckDomainExists();
      throw e;
    }
    await reloadDomain();
  };

  const handleRemoveUser = async (authUserId: string) => {
    if (!domain || !authUserId) return;
    // 必须传 authUserId：网关把 URL 段原样交给 RemoveUserFromDomain，它认的是 id。
    await runDomainAction(() => domainApi.removeUser(domain.domainCode, authUserId));
  };

  const handleSaveDescription = async () => {
    if (!domain) return;
    const ok = await runDomainAction(() => domainApi.update(domain.domainCode, editDescriptionText.trim()));
    if (ok) setEditingDescription(false);
  };

  const handleToggleArchive = async () => {
    if (!domain) return;
    // 归档/恢复成功后停留在详情页，只刷新概要（按钮据此翻转文案）——对应
    // main.qml 的 onDomainArchived/onDomainUnarchived 注释："保持在详情页、
    // 不改变安全域状态"，不像停用/移除那样需要离开当前页。成功提示文案要在
    // 调用前取 isArchived，回读后这个字段已经翻转了。
    const wasArchived = domain.isArchived;
    const ok = await runDomainAction(() => (wasArchived
      ? domainApi.unarchive(domain.domainCode)
      : domainApi.archive(domain.domainCode)));
    if (ok) {
      setActionNotice(wasArchived ? t("domain.restored") : t("domain.archived"));
      onDomainChanged?.();
    }
  };

  const handleDeleteDomain = async () => {
    if (!domain) return;
    const ok = await runDomainAction(() => domainApi.remove(domain.domainCode), { skipReload: true });
    if (ok) {
      setShowRemoveConfirmModal(false);
      onDomainChanged?.();
      navigate("/");
    }
  };

  if (error) return <ErrorNotice message={error} />;
  if (!domain) return <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)" }}>{t("common.loading")}</div>;

  return (
    <div style={{ display: "flex", flexDirection: "column", minHeight: "100%" }}>
      <header style={{ display: "flex", alignItems: "center", justifyContent: "space-between", marginBottom: 32 }}>
        <h1 style={{ fontSize: "24px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
          {domain.domainName}
        </h1>
        <div style={{ display: "flex", alignItems: "center", gap: 16 }}>
          <a
            href="#"
            onClick={(e) => { e.preventDefault(); setShowGuide(true); setGuideStep(1); }}
            style={{ fontSize: "var(--font-body)", color: "var(--color-primary)", textDecoration: "none", transition: "color 120ms" }}
            onMouseEnter={(e) => { e.currentTarget.style.color = "var(--link-hover)"; e.currentTarget.style.textDecoration = "underline"; }}
            onMouseLeave={(e) => { e.currentTarget.style.color = "var(--color-primary)"; e.currentTarget.style.textDecoration = "none"; }}
          >
            {t("guide.viewIntro")}
          </a>
          <button
            ref={createInstanceBtnRef}
            onClick={() => { if (!isDeactivated) navigate(`/domains/${code}/instances/create`); }}
            style={{
              display: "flex",
              alignItems: "center",
              gap: 8,
              height: 36,
              padding: "0 16px",
              borderRadius: "var(--radius-button)",
              background: isDeactivated ? "#f5f5f5" : "#FFFFFF",
              color: isDeactivated ? "#d9d9d9" : "var(--color-primary)",
              border: isDeactivated ? "1px solid #e8e8e8" : "1px solid var(--color-primary)",
              cursor: isDeactivated ? "not-allowed" : "pointer",
              fontSize: "var(--font-body)",
              fontWeight: 500,
              transition: "background-color 120ms, border-color 120ms",
              boxShadow: showGuide && guideStep === 2 ? "0 0 0 4px rgba(255,255,255,0.9), 0 0 0 8px rgba(30,58,138,0.3)" : "none",
              position: "relative",
              zIndex: showGuide && guideStep === 2 ? 1002 : "auto",
            }}
            onMouseEnter={(e) => {
              if (!isDeactivated) e.currentTarget.style.backgroundColor = "#E8F0FE";
            }}
            onMouseLeave={(e) => {
              if (!isDeactivated) e.currentTarget.style.backgroundColor = "#FFFFFF";
            }}
            onMouseDown={(e) => {
              if (!isDeactivated) e.currentTarget.style.backgroundColor = "#D0E0FA";
            }}
            onMouseUp={(e) => {
              if (!isDeactivated) e.currentTarget.style.backgroundColor = "#FFFFFF";
            }}
          >
            <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
              <polygon points="5 3 19 12 5 21 5 3" />
            </svg>
            {t("domain.createInstance")}
          </button>
          <div style={{ position: "relative" }}>
            {/* 加密入口按钮：对应 Qt 端 DomainInfoHeader.qml 的 encryptFileButton——
                任何状态（含已停用）下都保持可点击，创建者点开真正的加密弹窗，
                使用方点开的是"仅创建者可加密"的提示弹窗；已停用只挡在弹窗内的
                "加密文件"提交按钮上（PRD 3.3/3.6），不挡这颗入口按钮。 */}
            <button
              ref={encryptBtnRef}
              onClick={() => {
                if (!isCreator) { setShowEncryptHint(true); return; }
                setEncryptSrcPath(""); setEncryptOutDir(""); setEncryptJobId(null); setShowEncryptModal(true);
              }}
              style={{
                display: "flex",
                alignItems: "center",
                gap: 8,
                height: 36,
                padding: "0 16px",
                borderRadius: "var(--radius-button)",
                background: "var(--color-primary)",
                color: "var(--color-primary-text)",
                border: "none",
                cursor: "pointer",
                fontSize: "var(--font-body)",
                fontWeight: 500,
                transition: "background-color 120ms",
                boxShadow: showGuide ? "0 0 0 4px rgba(255,255,255,0.9), 0 0 0 8px rgba(30,58,138,0.3)" : "none",
                position: "relative",
                zIndex: showGuide ? 1002 : "auto",
              }}
              onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#2A6A9A"; }}
              onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
              onMouseDown={(e) => { e.currentTarget.style.backgroundColor = "#063367"; }}
              onMouseUp={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
            >
              <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                <path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4" />
                <polyline points="7 10 12 15 17 10" />
                <line x1="12" y1="15" x2="12" y2="3" />
              </svg>
              {t("domain.encryptToDomain")}
            </button>
          </div>
          {/* 发送已有的 .sealed 文件（对应控制台的「发送到命令行客户端」）。
              接收端执行 dv transfer recv <取件码>。 */}
          <button
            onClick={() => { if (!isDeactivated) setShowTransferPicker(true); }}
            disabled={isDeactivated}
            style={{
              display: "flex",
              alignItems: "center",
              gap: 8,
              height: 36,
              padding: "0 16px",
              borderRadius: "var(--radius-button)",
              background: "#FFFFFF",
              color: isDeactivated ? "#b0b0b0" : "var(--color-primary)",
              border: `1px solid ${isDeactivated ? "#d9d9d9" : "var(--color-primary)"}`,
              cursor: isDeactivated ? "not-allowed" : "pointer",
              fontSize: "var(--font-body)",
              fontWeight: 500,
              whiteSpace: "nowrap",
              transition: "background-color 120ms",
            }}
            onMouseEnter={(e) => { if (!isDeactivated) e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
            onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
          >
            <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
              <line x1="22" y1="2" x2="11" y2="13" />
              <polygon points="22 2 15 22 11 13 2 9 22 2" />
            </svg>
            {t("domain.sendEncryptedFile")}
          </button>
        </div>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16, flex: 1 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("domain.code")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {domain.domainCode}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("domain.creatorDianshuId")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {creatorText()}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
              <StatusBadge status={domainStatus(domain)} />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.createdAt")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {domain.createdAtText}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <div style={{ display: "flex", alignItems: "center", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("domainCreate.payerPlain")}</span>
                <div
                  style={{
                    position: "relative",
                    display: "flex",
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                  onMouseEnter={() => setShowTooltip(true)}
                  onMouseLeave={() => setShowTooltip(false)}
                >
                  <span style={{
                    width: 16,
                    height: 16,
                    borderRadius: "50%",
                    background: "var(--bg-gray)",
                    color: "var(--text-caption)",
                    fontSize: "var(--font-small)",
                    display: "flex",
                    alignItems: "center",
                    justifyContent: "center",
                    cursor: "help",
                  }}>?</span>
                  {showTooltip && (
                    <div style={{
                      position: "absolute",
                      top: "100%",
                      left: 0,
                      marginTop: 8,
                      padding: "8px 12px",
                      background: "var(--color-primary)",
                      color: "var(--color-primary-text)",
                      fontSize: "var(--font-caption)",
                      borderRadius: 4,
                      whiteSpace: "nowrap",
                      zIndex: 100,
                      boxShadow: "0 2px 8px rgba(0,0,0,0.15)",
                    }}>
                      {t("domain.payerTooltipShort")}
                    </div>
                  )}
                </div>
              </div>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {t(payerKey(domain.payType))}
              </span>
            </div>
            {/* 停用时间：对应 Qt 端 DomainBasicInfoCard.qml:229，比的是 "已关闭" 本身而不是
                停用态谓词——创建失败的安全域从没被停用过，updatedAt 不是停用时刻。 */}
            {domainStatus(domain).key === "closed" && (
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("domain.closedAt")}</span>
                <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                  {domain.updatedAtText}
                </span>
              </div>
            )}
          </div>
          <div style={{ display: "flex", flexDirection: "column", gap: 4, marginTop: 24 }}>
            <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("domain.descriptionPlain")}</span>
              {/* 编辑入口：对应 Qt 端 DomainBasicInfoCard.qml，仅创建者可见——
                  非创建者连编辑态都不能进入，跟其他创建者专属操作口径一致。 */}
              {isCreator && !editingDescription && (
                <a
                  href="#"
                  onClick={(e) => {
                    e.preventDefault();
                    setEditDescriptionText(domain.remarks || "");
                    setEditingDescription(true);
                  }}
                  style={{ display: "flex", alignItems: "center", gap: 4, fontSize: "var(--font-body)", color: "var(--color-primary)", textDecoration: "none", transition: "color 120ms" }}
                  onMouseEnter={(e) => { e.currentTarget.style.color = "var(--link-hover)"; e.currentTarget.style.textDecoration = "underline"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.color = "var(--color-primary)"; e.currentTarget.style.textDecoration = "none"; }}
                >
                  <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                    <path d="M17 3a2.85 2.83 0 1 1 4 4L7.5 20.5 2 22l1.5-5.5Z" />
                    <polyline points="13 2 13 9 16 9" />
                  </svg>
                  {t("common.edit")}
                </a>
              )}
            </div>
            {editingDescription ? (
              <div style={{ display: "flex", flexDirection: "column", gap: 8 }}>
                <textarea
                  value={editDescriptionText}
                  onChange={(e) => setEditDescriptionText(e.target.value)}
                  placeholder={t("domain.descriptionPlaceholder")}
                  maxLength={500}
                  style={{
                    width: "100%",
                    minHeight: 100,
                    padding: "8px 12px",
                    borderRadius: 4,
                    border: "1px solid var(--border-field)",
                    background: "#FFFFFF",
                    fontSize: "14px",
                    color: "var(--text-label)",
                    outline: "none",
                    resize: "vertical",
                    boxSizing: "border-box",
                    fontFamily: "inherit",
                    lineHeight: 1.6,
                  }}
                />
                <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center" }}>
                  <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>{editDescriptionText.length}/500</span>
                  <div style={{ display: "flex", gap: 8 }}>
                    <button
                      onClick={() => setEditingDescription(false)}
                      style={{
                        height: 32,
                        padding: "0 16px",
                        borderRadius: 4,
                        background: "#FFFFFF",
                        color: "var(--text-label)",
                        border: "1px solid var(--border-field)",
                        cursor: "pointer",
                        fontSize: "14px",
                        transition: "background-color 120ms",
                      }}
                      onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                      onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                    >{t("common.cancel")}</button>
                    <button
                      onClick={() => { void handleSaveDescription(); }}
                      disabled={actionPending || isDeactivated}
                      title={isDeactivated ? t("domain.inactiveNotSupported") : undefined}
                      style={{
                        height: 32,
                        padding: "0 16px",
                        borderRadius: 4,
                        border: "none",
                        background: isDeactivated ? "#cbd5e0" : "var(--color-primary)",
                        color: "var(--color-primary-text)",
                        cursor: isDeactivated ? "not-allowed" : "pointer",
                        fontSize: "14px",
                        transition: "background-color 120ms",
                      }}
                      onMouseEnter={(e) => { if (!isDeactivated) e.currentTarget.style.backgroundColor = "#2A6A9A"; }}
                      onMouseLeave={(e) => { if (!isDeactivated) e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
                    >{t("common.save")}</button>
                  </div>
                </div>
              </div>
            ) : (
              <p style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500, lineHeight: 1.6, margin: 0 }}>
                {domain.remarks || t("domain.noDescription")}
              </p>
            )}
          </div>
        </Card>

        <Card
          ref={visibleUsersRef}
          style={{
            position: "relative",
            zIndex: showGuide && guideStep === 3 ? 1002 : "auto",
            ...(showGuide && guideStep === 3
              ? { boxShadow: "0 0 0 4px rgba(255,255,255,0.95), 0 0 0 8px rgba(30,58,138,0.3)" }
              : {}),
          }}
        >
          <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>{t("domainCreate.visibleUsersPlain")}</h3>
            {/* 添加按钮：对应 Qt 端 DomainVisibleUsersCard.qml，只按 isCreator 门禁——
                创建者即使在已停用的安全域下也能打开弹窗（弹窗内提交按钮再按状态置灰），
                不像其余"使用方"按钮那样按 isDeactivated 门禁。 */}
            <button
              onClick={() => { if (isCreator) setShowUserModal(true); }}
              style={{
                display: "flex",
                alignItems: "center",
                gap: 4,
                height: 32,
                padding: "0 12px",
                borderRadius: 4,
                background: isCreator ? "#FFFFFF" : "#f5f5f5",
                color: isCreator ? "var(--color-primary)" : "#d9d9d9",
                border: isCreator ? "1px solid var(--color-primary)" : "1px solid #e8e8e8",
                cursor: isCreator ? "pointer" : "not-allowed",
                fontSize: "var(--font-body)",
                transition: "background-color 120ms, border-color 120ms",
              }}
              onMouseEnter={(e) => {
                if (isCreator) e.currentTarget.style.backgroundColor = "#E8F0FE";
              }}
              onMouseLeave={(e) => {
                if (isCreator) e.currentTarget.style.backgroundColor = "#FFFFFF";
              }}
              onMouseDown={(e) => {
                if (isCreator) e.currentTarget.style.backgroundColor = "#D0E0FA";
              }}
              onMouseUp={(e) => {
                if (isCreator) e.currentTarget.style.backgroundColor = "#FFFFFF";
              }}
            >
              <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                <path d="M12 5v14" />
                <path d="M5 12h14" />
              </svg>
              {t("common.add")}
            </button>
          </div>
          {domain.visibleUsers && domain.visibleUsers.length > 0 && (
            <GridTable
              rowKey={(user, idx) => user.authUserId || idx}
              rows={domain.visibleUsers}
              columns={[
                // 本地 visible_user 表不含 display_name 列，通过 resolveDisplayName 解析认证名。
                { key: "authName", title: t("domain.dianshuId"), value: (u) => resolveDisplayName(u.authUserId) },
                { key: "account", title: t("domain.nickname"), width: "280px", align: "center", value: (u) => u.account },
                {
                  // 移除是即时操作、没有二次弹窗，所以直接在这一颗按钮上同时按
                  // isCreator 和 !isDeactivated 门禁（对应 DomainVisibleUsersCard.qml
                  // 的 !isDomainReadOnly = isCreator && !isDomainInactive）。
                  key: "action", title: t("common.actions"), align: "right", render: (u) => {
                    const removable = isCreator && !isDeactivated;
                    return (
                      <button
                        onClick={() => { if (removable) void handleRemoveUser(u.authUserId); }}
                        disabled={!removable}
                        title={!isCreator ? t("domain.onlyCreatorCanRemoveUser") : (isDeactivated ? t("domain.inactiveNotSupported") : undefined)}
                        style={{
                          border: "none", background: "none",
                          color: removable ? "#ff4d4f" : "#d9d9d9",
                          cursor: removable ? "pointer" : "not-allowed",
                          fontSize: "14px", padding: 0, transition: "color 120ms",
                        }}
                        onMouseEnter={(e) => { if (removable) { e.currentTarget.style.color = "#d9363e"; e.currentTarget.style.textDecoration = "underline"; } }}
                        onMouseLeave={(e) => { if (removable) { e.currentTarget.style.color = "#ff4d4f"; e.currentTarget.style.textDecoration = "none"; } }}
                      >{t("common.remove")}</button>
                    );
                  },
                },
              ]}
            />
          )}
        </Card>

        {/* 添加可见用户弹窗：与创建安全域页复用同一个组件。触发按钮已经按 isCreator
            门禁（见上面"添加"按钮），这里再传 disableSubmit 让已停用安全域下打开的
            弹窗把"添加"提交按钮置灰，对应 AddVisibleUserDialog.qml 的 domainInactive。 */}
        <AddVisibleUserModal
          open={showUserModal}
          existingAccounts={(domain?.visibleUsers ?? []).map((u) => u.account)}
          currentUserAccount={session?.userName}
          onAdd={handleAddUser}
          onClose={() => setShowUserModal(false)}
          disableSubmit={isDeactivated}
          disableSubmitReason={t("domain.inactiveNotSupported")}
        />

        {/* 加密文件（本次会话内的真实结果；系统尚无加密历史的持久化存储） */}
        <Card>
          <div style={{ marginBottom: 16, display: "flex", justifyContent: "space-between", alignItems: "center" }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>{t("domain.encryptedFiles")}</h3>
            <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>{t("domain.encryptRecordsHint")}</span>
          </div>
          <GridTable
            rowKey={(f) => f.id}
            rows={encryptedFiles}
            columns={[
              { key: "name", title: t("transfer.colFileName"), width: "320px", value: (f) => f.dstPath.split("/").pop() || f.dstPath },
              {
                key: "path", title: t("domain.saveDirectory"), width: "480px", render: (f) => (
                  <div
                    title={f.dstPath}
                    style={{ overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap", fontSize: "14px", color: "var(--color-primary)" }}
                  >{f.dstPath}</div>
                ),
              },
              { key: "size", title: t("audit.fileSize"), value: (f) => f.sizeText },
              { key: "time", title: t("domain.encryptedAt"), value: (f) => f.createdAtText },
              {
                key: "action", title: t("common.actions"), align: "right", render: (f) => (
                  f.ok ? (
                    <span
                      style={{ color: "var(--color-primary)", cursor: "pointer", fontSize: "14px", transition: "color 120ms" }}
                      onClick={() => { void startTransfer(f.dstPath); }}
                      onMouseEnter={(e) => { e.currentTarget.style.color = "var(--link-hover)"; e.currentTarget.style.textDecoration = "underline"; }}
                      onMouseLeave={(e) => { e.currentTarget.style.color = "var(--color-primary)"; e.currentTarget.style.textDecoration = "none"; }}
                    >{t("domain.generatePickupCode")}</span>
                  ) : (
                    <span style={{ color: "#ff4d4f", fontSize: "14px" }} title={f.error}>{t("domain.encryptFailedShort")}</span>
                  )
                ),
              },
            ]}
          />
          {encryptedFiles.length === 0 && (
            <div style={{ padding: "28px 0", textAlign: "center", color: "var(--text-caption)", fontSize: "13px" }}>
              {t("domain.encryptEmpty")}
            </div>
          )}
        </Card>

        {/* 相关安全域实例 */}
        <Card
          ref={instancesCardRef}
          style={{
            position: "relative",
            zIndex: showGuide && guideStep === 4 ? 1002 : "auto",
            ...(showGuide && guideStep === 4
              ? { boxShadow: "0 0 0 4px rgba(255,255,255,0.95), 0 0 0 8px rgba(30,58,138,0.3)" }
              : {}),
          }}
        >
          <div style={{ display: "flex", alignItems: "center", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>{t("domain.relatedInstances")}</h3>
          </div>
          <GridTable
            rowKey={(_, i) => i}
            rows={instanceRows.slice((instancePage - 1) * pageSize, instancePage * pageSize)}
            columns={[
              { key: "instanceCode", title: t("instance.code"), value: (item) => item.instanceCode },
              { key: "applicant", title: t("audit.applicant"), value: (item) => item.applicant },
              { key: "name", title: t("instanceCreate.nameLabelPlain"), width: "320px", value: (item) => item.name },
              { key: "status", title: t("common.status"), render: (item) => <StatusTag status={item.status} instance /> },
              { key: "created", title: t("instance.createdAt"), value: (item) => item.created },
              {
                key: "action", title: t("common.actions"), align: "right", render: (item) => (
                  <span
                    style={{ color: "var(--color-primary)", cursor: "pointer", fontSize: "14px", transition: "color 120ms" }}
                    onClick={() => {
                      setSelectedInstance(item);
                      setShowInstanceModal(true);
                    }}
                    onMouseEnter={(e) => { e.currentTarget.style.color = "var(--link-hover)"; e.currentTarget.style.textDecoration = "underline"; }}
                    onMouseLeave={(e) => { e.currentTarget.style.color = "var(--color-primary)"; e.currentTarget.style.textDecoration = "none"; }}
                  >{t("common.view")}</span>
                ),
              },
            ]}
          />
          <Pagination page={instancePage} pageCount={Math.ceil(instanceRows.length / pageSize)} onChange={setInstancePage} />
        </Card>

        {/* 应用白名单审核 */}
        <Card
          ref={whitelistCardRef}
          style={{
            position: "relative",
            zIndex: showGuide && guideStep === 5 ? 1002 : "auto",
            ...(showGuide && guideStep === 5
              ? { boxShadow: "0 0 0 4px rgba(255,255,255,0.95), 0 0 0 8px rgba(30,58,138,0.3)" }
              : {}),
          }}
        >
          <div style={{ display: "flex", alignItems: "center", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>{t("domain.whitelistAudits")}</h3>
          </div>
          <GridTable
            rowKey={(_, i) => i}
            rows={whitelistRows.slice((whitelistPage - 1) * pageSize, whitelistPage * pageSize)}
            columns={[
              { key: "applyId", title: t("audit.applyCode"), value: (item) => item.applyCode || "-" },
              { key: "applicant", title: t("audit.applicant"), value: (item) => item.applicant },
              { key: "app", title: t("whitelist.appName"), width: "320px", value: (item) => item.app },
              { key: "instance", title: t("audit.belongsToInstance"), width: "320px", value: (item) => item.instanceCode },
              { key: "status", title: t("common.status"), render: (item) => <StatusTag status={item.status} /> },
              { key: "created", title: t("instance.appliedAt"), value: (item) => item.created },
              {
                key: "action", title: t("common.actions"), align: "right", render: (item) => (
                  <span
                    style={{ color: "var(--color-primary)", cursor: "pointer", fontSize: "14px", transition: "color 120ms" }}
                    onMouseEnter={(e) => { e.currentTarget.style.color = "var(--link-hover)"; e.currentTarget.style.textDecoration = "underline"; }}
                    onMouseLeave={(e) => { e.currentTarget.style.color = "var(--color-primary)"; e.currentTarget.style.textDecoration = "none"; }}
                    onClick={() => {
                      setSelectedWhitelist({
                        applyId: item.applyCode || "-",
                        applicant: item.applicant,
                        instance: item.instance,
                        instanceCode: item.instanceCode,
                        app: item.app,
                        created: item.created,
                        expiry: item.expiry || "-",
                        status: item.status,
                        files: item.files,
                        dependencyFiles: item.dependencyFiles || [],
                        applyCode: item.applyCode,
                        fileCode: item.fileCode,
                        applyReason: item.applyReason || "",
                        rejectReason: item.rejectReason || "",
                      });
                      setAuditRejectReason("");
                      setShowWhitelistModal(true);
                    }}
                  >{t("common.view")}</span>
                ),
              },
            ]}
          />
          <Pagination page={whitelistPage} pageCount={Math.ceil(whitelistRows.length / pageSize)} onChange={setWhitelistPage} />
        </Card>

        {/* 文件导出审核 */}
        <Card
          ref={exportCardRef}
          style={{
            position: "relative",
            zIndex: showGuide && guideStep === 6 ? 1002 : "auto",
            ...(showGuide && guideStep === 6
              ? { boxShadow: "0 0 0 4px rgba(255,255,255,0.95), 0 0 0 8px rgba(30,58,138,0.3)" }
              : {}),
          }}
        >
          <div style={{ display: "flex", alignItems: "center", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>{t("domain.exportAudits")}</h3>
          </div>
          <GridTable
            rowKey={(_, i) => i}
            rows={exportRows.slice((exportPage - 1) * pageSize, exportPage * pageSize)}
            columns={[
              { key: "applyId", title: t("audit.applyCode"), value: (item) => item.applyCode || "-" },
              { key: "applicant", title: t("audit.applicant"), value: (item) => item.applicant },
              { key: "fileName", title: t("transfer.colFileName"), width: "320px", value: (item) => item.fileName || "-" },
              { key: "fileSize", title: t("audit.fileSize"), value: (item) => item.fileSize },
              { key: "instance", title: t("audit.belongsToInstance"), width: "320px", value: (item) => item.instanceCode },
              { key: "status", title: t("common.status"), render: (item) => <StatusTag status={item.status} /> },
              { key: "created", title: t("instance.appliedAt"), value: (item) => item.created },
              {
                key: "action", title: t("common.actions"), align: "right", render: (item) => (
                  <span
                    style={{ color: "var(--color-primary)", cursor: "pointer", fontSize: "14px", transition: "color 120ms" }}
                    onMouseEnter={(e) => { e.currentTarget.style.color = "var(--link-hover)"; e.currentTarget.style.textDecoration = "underline"; }}
                    onMouseLeave={(e) => { e.currentTarget.style.color = "var(--color-primary)"; e.currentTarget.style.textDecoration = "none"; }}
                    onClick={() => {
                      setSelectedExport({
                        applyId: item.applyCode || "-",
                        applicant: item.applicant,
                        instance: item.instance,
                        instanceCode: item.instanceCode,
                        fileSize: item.fileSize,
                        created: item.created,
                        status: item.status,
                        files: 1,
                        fileName: item.fileName || "-",
                        fileHash: item.fileHash || "",
                        applyReason: item.applyReason || "",
                        rejectReason: item.rejectReason || "",
                        applyCode: item.applyCode,
                        fileCode: item.fileCode,
                      });
                      setAuditRejectReason("");
                      setExportHashCopied(false);
                      setShowExportModal(true);
                    }}
                  >{t("common.view")}</span>
                ),
              },
            ]}
          />
          <Pagination page={exportPage} pageCount={Math.ceil(exportRows.length / pageSize)} onChange={setExportPage} />
        </Card>
      </div>

      <div style={{ marginTop: "auto", paddingTop: 24, display: "flex", justifyContent: "center", gap: 12 }}>
        {/* 停用/移除按钮：对应 Qt 端 DomainTabView.qml 的 disableBtn/removeBtn，
            两者互斥（一个要求未停用、一个要求已停用）且都只对创建者可见，
            所以在这里合并成一个按钮、按 isDeactivated 切换文案即可等价实现。
            对应 CLI 的 close/delete，同样要求创建者身份（domain/common.cpp 的
            EnsureCreator）。 */}
        {isCreator && (
        <button
          onClick={isDeactivated ? () => setShowRemoveConfirmModal(true) : handleDeactivate}
          disabled={false}
          style={{
            height: 36,
            padding: "0 24px",
            borderRadius: "var(--radius-button)",
            background: "#FFFFFF",
            color: "#ff4d4f",
            border: "1px solid #ff4d4f",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            transition: "background-color 120ms, border-color 120ms",
          }}
          onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#fff1f0"; }}
          onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
          onMouseDown={(e) => { e.currentTarget.style.backgroundColor = "#ffccc7"; }}
          onMouseUp={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
        >
          {isDeactivated ? t("domain.remove") : t("domain.deactivate")}
        </button>
        )}

        {/* 归档/恢复按钮：对应 Qt 端的 archiveBtn/restoreBtn，注释明确写着
            "always available, any status / any role" ——不受停用状态或创建者
            身份影响，任何能看到这个安全域的人随时都能操作（归档只是个人视图
            分类，不改变安全域本身的任何状态）。之前"已停用时不显示"是错的。 */}
        <div style={{ position: "relative" }}>
          <button
            onClick={() => { void handleToggleArchive(); }}
            onMouseEnter={(e) => {
              e.currentTarget.style.backgroundColor = "#E8F0FE";
              const tooltip = e.currentTarget.parentElement?.querySelector(".archive-tooltip") as HTMLElement;
              if (tooltip) tooltip.style.display = "block";
            }}
            onMouseLeave={(e) => {
              e.currentTarget.style.backgroundColor = "#FFFFFF";
              const tooltip = e.currentTarget.parentElement?.querySelector(".archive-tooltip") as HTMLElement;
              if (tooltip) tooltip.style.display = "none";
            }}
            style={{
              height: 36,
              padding: "0 24px",
              borderRadius: "var(--radius-button)",
              background: "#FFFFFF",
              color: "var(--color-primary)",
              border: "1px solid var(--color-primary)",
              cursor: "pointer",
              fontSize: "var(--font-body)",
              transition: "background-color 120ms",
            }}
          >
            {domain?.isArchived ? t("domain.restore") : t("domain.archive")}
          </button>
          {/* Tooltip */}
          <div
            className="archive-tooltip"
            style={{
              display: "none",
              position: "absolute",
              bottom: "100%",
              left: "50%",
              transform: "translateX(-50%)",
              marginBottom: 8,
              background: "var(--color-primary)",
              color: "#FFFFFF",
              fontSize: "13px",
              padding: "6px 12px",
              borderRadius: 4,
              whiteSpace: "nowrap",
              boxShadow: "0 2px 8px rgba(0,0,0,0.15)",
              pointerEvents: "none",
              zIndex: 10,
            }}
          >
            {domain?.isArchived
              ? t("domain.restoreHint")
              : t("domain.archiveHint")}
            <div style={{
              position: "absolute",
              top: "100%",
              left: "50%",
              transform: "translateX(-50%)",
              borderLeft: "5px solid transparent",
              borderRight: "5px solid transparent",
              borderTop: "5px solid var(--color-primary)",
            }} />
          </div>
        </div>
      </div>

      {/* 安全域实例申请详情弹窗：字段布局与文案取自 Qt InstanceDetailDialog.qml */}
      {showInstanceModal && selectedInstance && (
        <div
          onClick={() => { setShowInstanceModal(false); setSelectedInstance(null); }}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 500,
              background: "#FFFFFF",
              borderRadius: 10,
              border: "1px solid rgba(0,0,0,0.1)",
              padding: "24px 24px 32px 24px",
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
              boxSizing: "border-box",
            }}
          >
            <DialogHeader
              title={t("domain.instanceApplyDetail")}
              onClose={() => { setShowInstanceModal(false); setSelectedInstance(null); }}
            />

            {/* 字段区：实例编号/状态、创建者/安全域实例大小、申请时间/申请授权有效期至 */}
            <div style={{
              display: "grid",
              gridTemplateColumns: "1fr 1fr",
              columnGap: 16,
              rowGap: 12,
            }}>
              <div style={{ display: "flex", flexDirection: "column", gap: 4, minWidth: 0 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.code")}</span>
                <span
                  style={{ fontSize: "16px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
                  title={selectedInstance.instanceCode}
                >{selectedInstance.instanceCode}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
                <DialogStatusBadge status={selectedInstance.status} instance />
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4, minWidth: 0 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("domain.creator")}</span>
                <span
                  style={{ fontSize: "16px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
                  title={selectedInstance.applicant}
                >{selectedInstance.applicant}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("domain.instanceSize")}</span>
                <span style={{ fontSize: "16px", color: "#000" }}>{selectedInstance.size}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.appliedAt")}</span>
                <span style={{ fontSize: "16px", color: "#000" }}>{selectedInstance.created}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.validUntil")}</span>
                <span style={{ fontSize: "16px", color: "#000" }}>{selectedInstance.expiry}</span>
              </div>
            </div>

            {/* 弹窗底部：仅创建者对待审核的申请显示操作按钮 */}
            {canAudit && selectedInstance.status.key === "pending" && (
              <DialogAuditActions
                onReject={async () => {
                  try {
                    await auditApi.decideInstance(selectedInstance.instanceCode, false);
                    setShowInstanceModal(false);
                    setSelectedInstance(null);
                    loadInstancesTable();
                    onDomainChanged?.();
                  } catch (e) {
                    setActionError(errorText(e));
                  }
                }}
                onApprove={async () => {
                  try {
                    await auditApi.decideInstance(selectedInstance.instanceCode, true);
                    setShowInstanceModal(false);
                    setSelectedInstance(null);
                    loadInstancesTable();
                    onDomainChanged?.();
                  } catch (e) {
                    setActionError(errorText(e));
                  }
                }}
              />
            )}
          </div>
        </div>
      )}

      {/* 应用白名单申请/详情弹窗：字段布局与文案取自 Qt AppWhitelistDetailDialog.qml */}
      {showWhitelistModal && selectedWhitelist && (
        <div
          onClick={() => { setShowWhitelistModal(false); setSelectedWhitelist(null); setAuditRejectReason(""); }}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 500,
              maxHeight: "90vh",
              overflowY: "auto",
              background: "#FFFFFF",
              borderRadius: 10,
              border: "1px solid rgba(0,0,0,0.1)",
              padding: 24,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
              boxSizing: "border-box",
            }}
          >
            <DialogHeader
              title={selectedWhitelist.status.key === "pending" ? t("domain.whitelistApply") : t("domain.whitelistDetail")}
              onClose={() => { setShowWhitelistModal(false); setSelectedWhitelist(null); }}
            />

            {/* 字段区：申请编号/状态、申请人/安全域实例名称、申请时间/应用名称、申请授权有效期至 */}
            <div style={{
              display: "grid",
              gridTemplateColumns: "1fr 1fr",
              columnGap: 16,
              rowGap: 12,
              marginBottom: 12,
            }}>
              <div style={{ display: "flex", flexDirection: "column", gap: 4, minWidth: 0 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.applyCode")}</span>
                <span
                  style={{ fontSize: "16px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
                  title={selectedWhitelist.applyId}
                >{selectedWhitelist.applyId}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
                <DialogStatusBadge status={selectedWhitelist.status} />
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4, minWidth: 0 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.applicant")}</span>
                <span
                  style={{ fontSize: "16px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
                  title={selectedWhitelist.applicant}
                >{selectedWhitelist.applicant}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4, minWidth: 0 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.belongsToInstance")}</span>
                <span
                  style={{ fontSize: "16px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
                  title={selectedWhitelist.instanceCode}
                >{selectedWhitelist.instanceCode}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.appliedAt")}</span>
                <span style={{ fontSize: "16px", color: "#000" }}>{selectedWhitelist.created}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4, minWidth: 0 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("whitelist.appName")}</span>
                <span
                  style={{ fontSize: "16px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
                  title={selectedWhitelist.app}
                >{selectedWhitelist.app}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.validUntil")}</span>
                <span style={{ fontSize: "16px", color: "#000" }}>{selectedWhitelist.expiry}</span>
              </div>
            </div>

            {/* 依赖文件表格 */}
            <div style={{ fontSize: "14px", color: "var(--text-caption)", marginBottom: 8 }}>
              {t("domain.whitelistDependencies")}
            </div>
            <div style={{ border: "1px solid var(--border-separator)", borderRadius: 8, overflow: "hidden" }}>
              <div style={{
                display: "flex",
                background: "var(--bg-sidebar)",
                borderBottom: "1px solid var(--border-separator)",
                height: 40,
                alignItems: "center",
                padding: "0 8px",
              }}>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-caption)", textAlign: "center" }}>{t("domain.executableName")}</div>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-caption)", textAlign: "center" }}>{t("domain.hash")}</div>
              </div>
              <div style={{ maxHeight: 36 * 5, overflowY: "auto" }}>
                {selectedWhitelist.dependencyFiles.length === 0 ? (
                  <div style={{ height: 40, display: "flex", alignItems: "center", justifyContent: "center", fontSize: "14px", color: "var(--text-counter)" }}>
                    {t("common.noData")}
                  </div>
                ) : (
                  selectedWhitelist.dependencyFiles.map((file, i) => (
                    <div
                      key={i}
                      style={{
                        display: "flex",
                        alignItems: "center",
                        height: 36,
                        borderBottom: i < selectedWhitelist.dependencyFiles.length - 1 ? "1px solid rgba(0,0,0,0.1)" : "none",
                        padding: "0 8px",
                      }}
                    >
                      <div
                        style={{ flex: 1, fontSize: "14px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap", padding: "0 8px" }}
                        title={file.name}
                      >{file.name}</div>
                      <div
                        style={{ flex: 1, fontSize: "14px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap", padding: "0 8px" }}
                        title={file.hash}
                      >{file.hash}</div>
                    </div>
                  ))
                )}
              </div>
            </div>

            {selectedWhitelist.applyReason && (
              <div style={{ marginTop: 12 }}>
                <div style={{ fontSize: "14px", color: "var(--text-caption)", marginBottom: 6 }}>
                  {t("audit.applyReason")}
                </div>
                <div style={{
                  border: "1px solid var(--border-field)", borderRadius: 8, padding: "10px 12px",
                  fontSize: "14px", color: "#000", whiteSpace: "pre-wrap", wordBreak: "break-word",
                  maxHeight: 96, overflowY: "auto",
                }}>
                  {selectedWhitelist.applyReason}
                </div>
              </div>
            )}

            {selectedWhitelist.rejectReason && (
              <div style={{ marginTop: 12 }}>
                <div style={{ fontSize: "14px", color: "var(--text-caption)", marginBottom: 6 }}>
                  {t("audit.rejectReason")}
                </div>
                <div style={{
                  border: "1px solid var(--border-field)", borderRadius: 8, padding: "10px 12px",
                  fontSize: "14px", color: "#000", whiteSpace: "pre-wrap", wordBreak: "break-word",
                  maxHeight: 96, overflowY: "auto",
                }}>
                  {selectedWhitelist.rejectReason}
                </div>
              </div>
            )}

            {/* 弹窗底部：仅创建者对待审核的申请显示拒绝原因输入与操作按钮 */}
            {canAudit && selectedWhitelist.status.key === "pending" && (
              <>
                <div style={{ marginTop: 12 }}>
                  <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 6 }}>
                    <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.rejectReasonOptional")}</span>
                    <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>{auditRejectReason.length}/500</span>
                  </div>
                  <textarea
                    value={auditRejectReason}
                    onChange={(e) => setAuditRejectReason(e.target.value.slice(0, 500))}
                    maxLength={500}
                    rows={2}
                    placeholder={t("audit.rejectReasonPlaceholder")}
                    style={{
                      width: "100%", border: "1px solid var(--border-field)", borderRadius: 8,
                      padding: "8px 10px", fontSize: "14px", color: "#000", resize: "vertical",
                      boxSizing: "border-box", fontFamily: "inherit",
                    }}
                  />
                </div>
                <DialogAuditActions
                  onReject={async () => {
                    if (!selectedWhitelist.applyCode) {
                      setShowWhitelistModal(false);
                      setSelectedWhitelist(null);
                      setAuditRejectReason("");
                      return;
                    }
                    try {
                      await auditApi.decide(
                        selectedWhitelist.applyCode,
                        false,
                        selectedWhitelist.fileCode,
                        auditRejectReason.trim() || undefined,
                      );
                      setShowWhitelistModal(false);
                      setSelectedWhitelist(null);
                      setAuditRejectReason("");
                      loadWhitelistTable();
                    } catch (e) {
                      setError(e instanceof ApiError ? e.message : String(e));
                    }
                  }}
                  onApprove={async () => {
                    if (!selectedWhitelist.applyCode) {
                      setShowWhitelistModal(false);
                      setSelectedWhitelist(null);
                      setAuditRejectReason("");
                      return;
                    }
                    try {
                      await auditApi.decide(selectedWhitelist.applyCode, true, selectedWhitelist.fileCode);
                      setShowWhitelistModal(false);
                      setSelectedWhitelist(null);
                      setAuditRejectReason("");
                      loadWhitelistTable();
                    } catch (e) {
                      setError(e instanceof ApiError ? e.message : String(e));
                    }
                  }}
                />
              </>
            )}
          </div>
        </div>
      )}

      {/* 文件导出详情弹窗：字段布局与文案取自 Qt ExportDetailDialog.qml（标题固定为
          "文件导出详情"，不像应用白名单弹窗那样随状态切换成"申请"） */}
      {showExportModal && selectedExport && (
        <div
          onClick={() => { setShowExportModal(false); setSelectedExport(null); setAuditRejectReason(""); }}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 500,
              maxHeight: "90vh",
              overflowY: "auto",
              background: "#FFFFFF",
              borderRadius: 10,
              border: "1px solid rgba(0,0,0,0.1)",
              padding: 24,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
              boxSizing: "border-box",
            }}
          >
            <DialogHeader
              title={t("domain.exportDetail")}
              onClose={() => { setShowExportModal(false); setSelectedExport(null); }}
            />

            {/* 字段区：申请编号/状态、申请人/所属安全域、申请时间/文件大小 */}
            <div style={{
              display: "grid",
              gridTemplateColumns: "1fr 1fr",
              columnGap: 16,
              rowGap: 12,
              marginBottom: 12,
            }}>
              <div style={{ display: "flex", flexDirection: "column", gap: 4, minWidth: 0 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.applyCode")}</span>
                <span
                  style={{ fontSize: "16px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
                  title={selectedExport.applyId}
                >{selectedExport.applyId}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
                <DialogStatusBadge status={selectedExport.status} />
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4, minWidth: 0 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.applicant")}</span>
                <span
                  style={{ fontSize: "16px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
                  title={selectedExport.applicant}
                >{selectedExport.applicant}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4, minWidth: 0 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.belongsToInstance")}</span>
                <span
                  style={{ fontSize: "16px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
                  title={selectedExport.instanceCode}
                >{selectedExport.instanceCode}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.appliedAt")}</span>
                <span style={{ fontSize: "16px", color: "#000" }}>{selectedExport.created}</span>
              </div>

              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.fileSize")}</span>
                <span style={{ fontSize: "16px", color: "#000" }}>{selectedExport.fileSize}</span>
              </div>
            </div>

            {/* 申请导出的文件 */}
            <div style={{ fontSize: "14px", color: "var(--text-caption)", marginBottom: 8 }}>
              {t("domain.exportedFile")}
            </div>
            <div style={{
              border: "1px solid var(--border-field)",
              borderRadius: 8,
              padding: 13,
              display: "flex",
              alignItems: "center",
              gap: 8,
            }}>
              <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="#000" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" style={{ flexShrink: 0 }}>
                <path d="M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z" />
                <polyline points="14 2 14 8 20 8" />
              </svg>
              <span
                style={{ fontSize: "14px", color: "#000", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
                title={selectedExport.fileName}
              >{selectedExport.fileName}</span>
            </div>

            {/* 文件 SHA-256 哈希，便于审核人核对即将签名的摘要 */}
            {selectedExport.fileHash && (
              <div style={{ marginTop: 12 }}>
                <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 6 }}>
                  <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.fileHash")}</span>
                  <button
                    type="button"
                    onClick={() => {
                      if (!selectedExport.fileHash) return;
                      void navigator.clipboard?.writeText(selectedExport.fileHash);
                      setExportHashCopied(true);
                      window.setTimeout(() => setExportHashCopied(false), 1500);
                    }}
                    style={{
                      border: "none", background: "transparent", padding: 0, cursor: "pointer",
                      fontSize: "12px", fontWeight: 500,
                      color: exportHashCopied ? "#2e7d32" : "var(--color-primary)",
                    }}
                  >
                    {exportHashCopied ? t("common.copied") : t("common.copy")}
                  </button>
                </div>
                <div style={{
                  background: "#F5F7FA", border: "1px solid #E3E8EF", borderRadius: 6,
                  padding: "8px 10px", fontSize: "12px", fontFamily: "monospace",
                  color: "#000", wordBreak: "break-all",
                }}>
                  {selectedExport.fileHash}
                </div>
              </div>
            )}

            {selectedExport.applyReason && (
              <div style={{ marginTop: 12 }}>
                <div style={{ fontSize: "14px", color: "var(--text-caption)", marginBottom: 6 }}>
                  {t("audit.applyReason")}
                </div>
                <div style={{
                  border: "1px solid var(--border-field)", borderRadius: 8, padding: "10px 12px",
                  fontSize: "14px", color: "#000", whiteSpace: "pre-wrap", wordBreak: "break-word",
                  maxHeight: 96, overflowY: "auto",
                }}>
                  {selectedExport.applyReason}
                </div>
              </div>
            )}

            {selectedExport.rejectReason && (
              <div style={{ marginTop: 12 }}>
                <div style={{ fontSize: "14px", color: "var(--text-caption)", marginBottom: 6 }}>
                  {t("audit.rejectReason")}
                </div>
                <div style={{
                  border: "1px solid var(--border-field)", borderRadius: 8, padding: "10px 12px",
                  fontSize: "14px", color: "#000", whiteSpace: "pre-wrap", wordBreak: "break-word",
                  maxHeight: 96, overflowY: "auto",
                }}>
                  {selectedExport.rejectReason}
                </div>
              </div>
            )}

            {/* 弹窗底部：仅创建者对待审核的申请显示拒绝原因输入与操作按钮 */}
            {canAudit && selectedExport.status.key === "pending" && (
              <>
                <div style={{ marginTop: 12 }}>
                  <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 6 }}>
                    <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.rejectReasonOptional")}</span>
                    <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>{auditRejectReason.length}/500</span>
                  </div>
                  <textarea
                    value={auditRejectReason}
                    onChange={(e) => setAuditRejectReason(e.target.value.slice(0, 500))}
                    maxLength={500}
                    rows={2}
                    placeholder={t("audit.rejectReasonPlaceholder")}
                    style={{
                      width: "100%", border: "1px solid var(--border-field)", borderRadius: 8,
                      padding: "8px 10px", fontSize: "14px", color: "#000", resize: "vertical",
                      boxSizing: "border-box", fontFamily: "inherit",
                    }}
                  />
                </div>
                <DialogAuditActions
                  onReject={async () => {
                    if (!selectedExport.applyCode || !selectedExport.fileCode) {
                      setShowExportModal(false);
                      setSelectedExport(null);
                      setAuditRejectReason("");
                      return;
                    }
                    try {
                      await auditApi.decide(
                        selectedExport.applyCode,
                        false,
                        selectedExport.fileCode,
                        auditRejectReason.trim() || undefined,
                      );
                      setShowExportModal(false);
                      setSelectedExport(null);
                      setAuditRejectReason("");
                      loadExportsTable();
                    } catch (e) {
                      setError(e instanceof ApiError ? e.message : String(e));
                    }
                  }}
                  onApprove={async () => {
                    if (!selectedExport.applyCode || !selectedExport.fileCode) {
                      setShowExportModal(false);
                      setSelectedExport(null);
                      setAuditRejectReason("");
                      return;
                    }
                    try {
                      await auditApi.decide(selectedExport.applyCode, true, selectedExport.fileCode);
                      setShowExportModal(false);
                      setSelectedExport(null);
                      setAuditRejectReason("");
                      loadExportsTable();
                    } catch (e) {
                      setError(e instanceof ApiError ? e.message : String(e));
                    }
                  }}
                />
              </>
            )}
          </div>
        </div>
      )}

      {/* 使用方点"加密文件至此安全域"时的提示弹窗，对应 Qt 端 UserEncryptHintDialog：
          仅作提示，取消/确定都只是关闭弹窗，不触发任何操作 (PRD 3.6)。 */}
      {showEncryptHint && (
        <div
          onClick={() => setShowEncryptHint(false)}
          style={{
            position: "fixed", inset: 0, background: "rgba(0, 0, 0, 0.5)",
            display: "flex", alignItems: "center", justifyContent: "center", zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{ width: 480, background: "#FFFFFF", borderRadius: 8, padding: 32, boxShadow: "0 4px 20px rgba(0,0,0,0.15)" }}
          >
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 24 }}>
              <h2 style={{ fontSize: "22px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>{t("domain.encryptFile")}</h2>
              <button
                onClick={() => setShowEncryptHint(false)}
                style={{
                  width: 24, height: 24, borderRadius: 12, border: "none", background: "transparent",
                  color: "var(--text-label)", fontSize: "20px", cursor: "pointer",
                  display: "flex", alignItems: "center", justifyContent: "center", padding: 0, lineHeight: 1,
                  transition: "background-color 120ms, color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.background = "#E8F0FE"; e.currentTarget.style.color = "var(--color-primary)"; }}
                onMouseLeave={(e) => { e.currentTarget.style.background = "transparent"; e.currentTarget.style.color = "var(--text-label)"; }}
              >×</button>
            </div>
            <p style={{ fontSize: "14px", color: "var(--text-caption)", lineHeight: 1.7, margin: "0 0 32px" }}>
              {t("domain.encryptCreatorOnly")}
            </p>
            <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
              <button
                onClick={() => setShowEncryptHint(false)}
                style={{
                  height: 36, padding: "0 20px", borderRadius: 4, background: "#FFFFFF",
                  color: "var(--text-label)", border: "1px solid var(--border-field)", cursor: "pointer",
                  fontSize: "14px", transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
              >{t("common.cancel")}</button>
              <button
                onClick={() => setShowEncryptHint(false)}
                style={{
                  height: 36, padding: "0 20px", borderRadius: 4, border: "none",
                  background: "var(--color-primary)", color: "var(--color-primary-text)", cursor: "pointer",
                  fontSize: "14px", transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#2A6A9A"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
              >{t("common.ok")}</button>
            </div>
          </div>
        </div>
      )}

      {/* 加密文件至此安全域弹窗（对应 dv domain encrypt） */}
      {showEncryptModal && (
        <div
          onClick={() => { if (!isEncrypting) closeEncryptModal(); }}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 32 }}>
              <h2 style={{ fontSize: "20px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                {t("domain.encryptToDomain")}
              </h2>
              <button
                onClick={() => { if (!isEncrypting) closeEncryptModal(); }}
                style={{
                  width: 24, height: 24, borderRadius: 12, border: "none", background: "transparent",
                  color: "var(--text-label)", fontSize: "20px", cursor: isEncrypting ? "not-allowed" : "pointer",
                  display: "flex", alignItems: "center", justifyContent: "center", padding: 0, lineHeight: 1,
                  transition: "background-color 120ms, color 120ms",
                }}
                onMouseEnter={(e) => { if (!isEncrypting) { e.currentTarget.style.background = "#E8F0FE"; e.currentTarget.style.color = "var(--color-primary)"; } }}
                onMouseLeave={(e) => { e.currentTarget.style.background = "transparent"; e.currentTarget.style.color = "var(--text-label)"; }}
              >×</button>
            </div>

            {/* 弹窗内容 */}
            <div style={{ marginBottom: isEncrypting ? 24 : 40 }}>
              {/* 选择文件 */}
              <div style={{ fontSize: "16px", color: "var(--text-label)", marginBottom: 12 }}>
                <span style={{ color: "#ff4d4f" }}>*</span>{t("instance.pickFileLabel")}
              </div>
              <div style={{ display: "flex", gap: 8 }}>
                <div
                  style={{
                    flex: 1,
                    height: 44,
                    border: "1px solid #d9d9d9",
                    borderRadius: 6,
                    background: "#FFFFFF",
                    display: "flex",
                    alignItems: "center",
                    padding: "0 12px",
                    boxSizing: "border-box",
                    overflow: "hidden",
                  }}
                  title={encryptSrcPath}
                >
                  <span style={{
                    fontSize: "14px",
                    color: encryptSrcPath ? "var(--text-label)" : "#8c8c8c",
                    whiteSpace: "nowrap",
                    overflow: "hidden",
                    textOverflow: "ellipsis",
                  }}>
                    {encryptSrcPath || t("instance.noFileSelected")}
                  </span>
                </div>
                <button
                  onClick={() => { if (!isEncrypting) setShowSrcPicker(true); }}
                  disabled={isEncrypting}
                  style={{
                    height: 44,
                    padding: "0 20px",
                    borderRadius: 6,
                    background: "#FFFFFF",
                    color: "var(--color-primary)",
                    border: "1px solid var(--color-primary)",
                    cursor: isEncrypting ? "not-allowed" : "pointer",
                    fontSize: "14px",
                    fontWeight: 500,
                    whiteSpace: "nowrap",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { if (!isEncrypting) e.currentTarget.style.background = "#E8F0FE"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.background = "#FFFFFF"; }}
                >{t("common.browse")}</button>
              </div>

              {/* 输出路径（非必选） */}
              <div style={{ marginTop: 24 }}>
                <div style={{ fontSize: "16px", color: "var(--text-label)", marginBottom: 12 }}>
                  {t("domain.outputPath")}<span style={{ fontSize: "13px", color: "#8c8c8c", marginLeft: 4 }}>{t("domain.outputPathOptional")}</span>
                </div>
                <div style={{ display: "flex", gap: 8 }}>
                  <div
                    style={{
                      flex: 1,
                      height: 44,
                      border: "1px solid #d9d9d9",
                      borderRadius: 6,
                      background: "#FFFFFF",
                      display: "flex",
                      alignItems: "center",
                      padding: "0 12px",
                      boxSizing: "border-box",
                      overflow: "hidden",
                    }}
                    title={encryptOutDir}
                  >
                    <span style={{
                      fontSize: "14px",
                      color: encryptOutDir ? "var(--text-label)" : "#8c8c8c",
                      whiteSpace: "nowrap",
                      overflow: "hidden",
                      textOverflow: "ellipsis",
                    }}>
                      {encryptOutDir || t("domain.noPathSelected")}
                    </span>
                  </div>
                  <button
                    onClick={() => { if (!isEncrypting) setShowOutPicker(true); }}
                    disabled={isEncrypting}
                    style={{
                      height: 44,
                      padding: "0 20px",
                      borderRadius: 6,
                      background: "#FFFFFF",
                      color: "var(--color-primary)",
                      border: "1px solid var(--color-primary)",
                      cursor: isEncrypting ? "not-allowed" : "pointer",
                      fontSize: "14px",
                      fontWeight: 500,
                      whiteSpace: "nowrap",
                      transition: "background-color 120ms",
                    }}
                    onMouseEnter={(e) => { if (!isEncrypting) e.currentTarget.style.background = "#E8F0FE"; }}
                    onMouseLeave={(e) => { e.currentTarget.style.background = "#FFFFFF"; }}
                  >{t("common.browse")}</button>
                </div>
              </div>

              {/* 加密进度：由守护进程的真实字节进度驱动 */}
              {isEncrypting && (
                <div style={{ marginTop: 32 }}>
                  <ProgressBar value={jobPercent(encryptJob)} label={t("domain.encryptProgress")} />
                  <div style={{ marginTop: 20, display: "flex", justifyContent: "center" }}>
                    <span style={{ fontSize: "14px", color: "#8c8c8c" }}>
                      {encryptJob.total
                        ? t("domain.encryptedBytes", { processed: formatBytes(encryptJob.processed), total: formatBytes(encryptJob.total) })
                        : t("domain.encryptingWait")}
                    </span>
                  </div>
                </div>
              )}

              {/* 进度连接断开：加密仍在守护进程里跑，但这个弹窗已经收不到进度与
                  收尾帧了。必须说出来——否则弹窗会一直停在"加密中…"，让人以为
                  卡死，而实际上文件可能已经加好了。 */}
              {encryptJob.streamError && !encryptJob.done && (
                <div style={{
                  marginTop: 24, padding: "10px 12px", borderRadius: 4,
                  background: "#fffbe6", color: "#874d00", fontSize: "13px", lineHeight: 1.6,
                }}>
                  {t("domain.encryptStreamLost", { reason: encryptJob.streamError })}
                </div>
              )}

              {/* 失败：直接展示守护进程返回的原因 */}
              {encryptJob.done && !encryptJob.ok && (
                <div style={{
                  marginTop: 24, padding: "10px 12px", borderRadius: 4,
                  background: "var(--bg-error, #fef2f2)", color: "var(--text-error, #b91c1c)", fontSize: "13px",
                }}>
                  {t("domain.encryptFailed", { reason: encryptJob.message || t("common.unknownError") })}
                </div>
              )}
            </div>

            {/* 弹窗底部 */}
            <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
              <button
                onClick={() => { if (!isEncrypting) closeEncryptModal(); }}
                disabled={isEncrypting}
                style={{
                  height: 36,
                  padding: "0 20px",
                  borderRadius: 4,
                  background: "#FFFFFF",
                  color: "var(--text-label)",
                  border: "1px solid var(--border-field)",
                  cursor: isEncrypting ? "not-allowed" : "pointer",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { if (!isEncrypting) e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
              >{t("common.cancel")}</button>
              <button
                onClick={() => { void startEncrypt(); }}
                disabled={!encryptSrcPath || isEncrypting || isDeactivated}
                title={isDeactivated ? t("domain.inactiveNotSupported") : undefined}
                style={{
                  height: 36,
                  padding: "0 20px",
                  borderRadius: 4,
                  border: "none",
                  background: (!encryptSrcPath || isEncrypting || isDeactivated) ? "#cbd5e0" : "var(--color-primary)",
                  color: (!encryptSrcPath || isEncrypting || isDeactivated) ? "#FFFFFF" : "var(--color-primary-text)",
                  cursor: (!encryptSrcPath || isEncrypting || isDeactivated) ? "not-allowed" : "pointer",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => {
                  if (encryptSrcPath && !isEncrypting && !isDeactivated) e.currentTarget.style.backgroundColor = "#2A6A9A";
                }}
                onMouseLeave={(e) => {
                  if (encryptSrcPath && !isEncrypting && !isDeactivated) e.currentTarget.style.backgroundColor = "var(--color-primary)";
                }}
              >{isEncrypting ? t("domain.encrypting") : t("domain.encryptFile")}</button>
            </div>
          </div>
        </div>
      )}

      {/* 服务端文件/目录选择器：选的是数据安全柜服务所在主机上的真实路径 */}
      <ServerFilePicker
        open={showSrcPicker}
        mode="file"
        title={t("domain.pickEncryptSource")}
        onPick={setEncryptSrcPath}
        onClose={() => setShowSrcPicker(false)}
      />
      <ServerFilePicker
        open={showOutPicker}
        mode="directory"
        title={t("domain.pickEncryptOutDir")}
        onPick={setEncryptOutDir}
        onClose={() => setShowOutPicker(false)}
      />
      <ServerFilePicker
        open={showTransferPicker}
        mode="file"
        title={t("transfer.pickTitle")}
        filter=".sealed"
        onPick={(path) => { void startTransfer(path); }}
        onClose={() => setShowTransferPicker(false)}
      />

      {/* 加密文件至此安全域（成功状态）弹窗 */}
      {showEncryptSuccessModal && (
        <div
          onClick={() => setShowEncryptSuccessModal(false)}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 40 }}>
              <h2 style={{ fontSize: "20px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                {t("domain.encryptToDomain")}
              </h2>
              <button
                onClick={() => setShowEncryptSuccessModal(false)}
                style={{
                  width: 24, height: 24, borderRadius: 12, border: "none", background: "transparent",
                  color: "var(--text-label)", fontSize: "20px", cursor: "pointer",
                  display: "flex", alignItems: "center", justifyContent: "center", padding: 0, lineHeight: 1,
                  transition: "background-color 120ms, color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.background = "#E8F0FE"; e.currentTarget.style.color = "var(--color-primary)"; }}
                onMouseLeave={(e) => { e.currentTarget.style.background = "transparent"; e.currentTarget.style.color = "var(--text-label)"; }}
              >×</button>
            </div>

            {/* 弹窗内容 */}
            <div style={{ display: "flex", flexDirection: "column", alignItems: "center", marginBottom: 48 }}>
              <div style={{
                width: 72,
                height: 72,
                borderRadius: "50%",
                background: "#f6ffed",
                display: "flex",
                alignItems: "center",
                justifyContent: "center",
              }}>
                <svg width="36" height="36" viewBox="0 0 24 24" fill="none" stroke="#52c41a" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <path d="M22 11.08V12a10 10 0 1 1-5.93-9.14" />
                  <polyline points="22 4 12 14.01 9 11.01" />
                </svg>
              </div>
              <div style={{ fontSize: "18px", color: "var(--text-heading)", marginTop: 16 }}>
                {t("domain.encryptSuccess")}
              </div>
              <div style={{ fontSize: "13px", color: "#8c8c8c", marginTop: 12, textAlign: "center", padding: "0 20px", lineHeight: 1.5 }}>
                {t("domain.encryptSuccessHint")}
              </div>
              {/* 展示守护进程实际落盘的路径：重名时会带 " (N)" 后缀，用户需要知道
                  真正生成的是哪个文件。原先这里是「查看加密记录」「查看本地文件」两个
                  没有任何 onClick 的控件——没有加密历史存储，浏览器也打不开服务端目录。 */}
              {encryptJob.resultPath && (
                <div style={{
                  marginTop: 16, padding: "10px 14px", borderRadius: 6, background: "#f8fafc",
                  fontSize: "12px", color: "var(--text-label)", wordBreak: "break-all",
                  fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace", maxWidth: "100%",
                }}>
                  {encryptJob.resultPath}
                </div>
              )}
            </div>

            {/* 弹窗底部 */}
            <div style={{ display: "flex", justifyContent: "flex-end", alignItems: "center" }}>
              <div style={{ display: "flex", gap: 12 }}>
                <button
                  onClick={() => setShowEncryptSuccessModal(false)}
                  style={{
                    height: 36,
                    padding: "0 20px",
                    borderRadius: 4,
                    background: "#FFFFFF",
                    color: "var(--text-label)",
                    border: "1px solid var(--border-field)",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                >{t("common.close")}</button>
                <button
                  onClick={() => {
                    setShowEncryptSuccessModal(false);
                    // 发送刚加密出来的那个文件（守护进程回传的真实落盘路径）。
                    void startTransfer(encryptJob.resultPath ?? "");
                  }}
                  style={{
                    height: 36,
                    padding: "0 20px",
                    borderRadius: 4,
                    border: "none",
                    background: "var(--color-primary)",
                    color: "var(--color-primary-text)",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#2A6A9A"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
                >{t("domain.transferFile")}</button>
              </div>
            </div>
          </div>
        </div>
      )}

      {/* 移除此安全域确认弹窗 */}
      {showRemoveConfirmModal && (
        <div
          onClick={() => setShowRemoveConfirmModal(false)}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 24 }}>
              <h2 style={{ fontSize: "22px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                {t("domain.removeConfirmTitle")}
              </h2>
              <button
                onClick={() => setShowRemoveConfirmModal(false)}
                style={{
                  width: 24, height: 24, borderRadius: 12, border: "none", background: "transparent",
                  color: "var(--text-label)", fontSize: "20px", cursor: "pointer",
                  display: "flex", alignItems: "center", justifyContent: "center", padding: 0, lineHeight: 1,
                  transition: "background-color 120ms, color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.background = "#E8F0FE"; e.currentTarget.style.color = "var(--color-primary)"; }}
                onMouseLeave={(e) => { e.currentTarget.style.background = "transparent"; e.currentTarget.style.color = "var(--text-label)"; }}
              >×</button>
            </div>

            {/* 警告提示框 */}
            <div style={{
              display: "flex",
              alignItems: "center",
              gap: 12,
              padding: 16,
              background: "#fffbe6",
              border: "1px solid #ffe58f",
              borderRadius: 6,
              marginBottom: 32,
            }}>
              <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="#fa8c16" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" style={{ flexShrink: 0 }}>
                <circle cx="12" cy="12" r="10" />
                <line x1="12" y1="8" x2="12" y2="12" />
                <line x1="12" y1="16" x2="12.01" y2="16" />
              </svg>
              <span style={{ fontSize: "14px", color: "var(--text-label)", lineHeight: 1.5 }}>
                {t("domain.removeConfirmHint")}
              </span>
            </div>

            {/* 弹窗底部 */}
            <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
              <button
                onClick={() => setShowRemoveConfirmModal(false)}
                style={{
                  height: 36,
                  padding: "0 20px",
                  borderRadius: 4,
                  background: "#FFFFFF",
                  color: "var(--text-label)",
                  border: "1px solid var(--border-field)",
                  cursor: "pointer",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
              >{t("common.cancel")}</button>
              <button
                onClick={() => { void handleDeleteDomain(); }}
                disabled={actionPending}
                style={{
                  height: 36,
                  padding: "0 20px",
                  borderRadius: 4,
                  border: "none",
                  background: "#ff4d4f",
                  color: "#FFFFFF",
                  cursor: "pointer",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#f5222d"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#ff4d4f"; }}
              >{t("common.ok")}</button>
            </div>
          </div>
        </div>
      )}

      {/* 文件传输弹窗 */}
      {/* 文件传输（取件码）弹窗。
          发送端在守护进程里跑 WebRTC 直传，接收端是 `dv transfer recv <取件码>`；
          文件内容点对点传输，不经过服务器。关闭弹窗**不会**中断传输——取件码有效
          期一小时，对方可能正要来取；中断只能点「取消传输」。 */}
      {showTransferModal && (
        <div
          onClick={() => setShowTransferModal(false)}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 32 }}>
              <h2 style={{ fontSize: "20px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                {t("nav.fileTransfer")}
              </h2>
              <button
                onClick={() => setShowTransferModal(false)}
                style={{
                  width: 24, height: 24, borderRadius: 12, border: "none", background: "transparent",
                  color: "var(--text-label)", fontSize: "20px", cursor: "pointer",
                  display: "flex", alignItems: "center", justifyContent: "center", padding: 0, lineHeight: 1,
                  transition: "background-color 120ms, color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.background = "#E8F0FE"; e.currentTarget.style.color = "var(--color-primary)"; }}
                onMouseLeave={(e) => { e.currentTarget.style.background = "transparent"; e.currentTarget.style.color = "var(--text-label)"; }}
              >×</button>
            </div>

            {(() => {
              const failed = transferJob.done && !transferJob.ok;
              const succeeded = transferJob.done && transferJob.ok;
              const statusText = failed
                ? t("transferStatus.failed")
                : succeeded
                  ? t("transferStatus.completed")
                  : t(stageKey(transferJob.stage) ?? "stage.creatingRoom");
              const statusColor = failed ? "#ff4d4f" : succeeded ? "#52c41a" : "var(--color-primary)";
              const recvCommand = pickupCode ? `dv transfer recv ${pickupCode}` : "";
              const percent = jobPercent(transferJob);

              return (
                <div style={{ display: "flex", flexDirection: "column", gap: 20 }}>
                  {/* 第一行：取件码标题与状态 */}
                  <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center" }}>
                    <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("domain.pickupCodeHint")}</span>
                    <span style={{ fontSize: "14px", color: statusColor }}>{statusText}</span>
                  </div>

                  {/* 第二行：取件码本体 —— 由守护进程从信令服务取回的真码 */}
                  <div style={{ display: "flex", alignItems: "center", justifyContent: "center", gap: 16 }}>
                    <span style={{
                      fontSize: "36px",
                      fontWeight: "bold",
                      letterSpacing: 12,
                      color: pickupCode ? "var(--text-heading)" : "#c0c0c0",
                      fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace",
                    }}>
                      {pickupCode ? pickupCode.split("").join(" ") : "· · · · · ·"}
                    </span>
                    {pickupCode && (copiedPickupCode ? (
                      <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="#52c41a" strokeWidth="2.5" strokeLinecap="round" strokeLinejoin="round" style={{ flexShrink: 0 }}>
                        <polyline points="20 6 9 17 4 12" />
                      </svg>
                    ) : (
                      <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="var(--color-primary)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" style={{ cursor: "pointer", flexShrink: 0, opacity: 0.75, transition: "opacity 120ms" }}
                        onClick={() => {
                          navigator.clipboard.writeText(pickupCode).then(() => {
                            setCopiedPickupCode(true);
                            setTimeout(() => setCopiedPickupCode(false), 2000);
                          });
                        }}
                        onMouseEnter={(e) => { e.currentTarget.style.opacity = "1"; }}
                        onMouseLeave={(e) => { e.currentTarget.style.opacity = "0.75"; }}
                      >
                        <rect x="9" y="9" width="13" height="13" rx="2" ry="2" />
                        <path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1" />
                      </svg>
                    ))}
                  </div>

                  {/* 第三行：操作提示 */}
                  <div style={{ fontSize: "14px", color: "var(--text-caption)", textAlign: "center" }}>
                    {t("domain.recvCommandHint")}
                  </div>

                  {/* 第四行：命令行代码块 —— 与上方展示的取件码同源 */}
                  <div style={{
                    background: "#1e293b",
                    borderRadius: 8,
                    padding: "12px 16px",
                    display: "flex",
                    alignItems: "center",
                    gap: 16,
                  }}>
                    <span style={{ fontSize: "14px", color: "#94a3b8", fontFamily: "monospace" }}>1</span>
                    <span style={{ fontSize: "14px", fontFamily: "monospace", flex: 1 }}>
                      <span style={{ color: "#22c55e" }}>dv</span>
                      <span style={{ color: "#eab308" }}> transfer</span>
                      <span style={{ color: "#FFFFFF" }}> recv {pickupCode || "……"}</span>
                    </span>
                    {recvCommand && (copiedCommand ? (
                      <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="#52c41a" strokeWidth="2.5" strokeLinecap="round" strokeLinejoin="round" style={{ flexShrink: 0 }}>
                        <polyline points="20 6 9 17 4 12" />
                      </svg>
                    ) : (
                      <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" style={{ cursor: "pointer", flexShrink: 0, opacity: 0.75, transition: "opacity 120ms" }}
                        onClick={() => {
                          navigator.clipboard.writeText(recvCommand).then(() => {
                            setCopiedCommand(true);
                            setTimeout(() => setCopiedCommand(false), 2000);
                          });
                        }}
                        onMouseEnter={(e) => { e.currentTarget.style.opacity = "1"; }}
                        onMouseLeave={(e) => { e.currentTarget.style.opacity = "0.75"; }}
                      >
                        <rect x="9" y="9" width="13" height="13" rx="2" ry="2" />
                        <path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1" />
                      </svg>
                    ))}
                  </div>

                  {/* 第五行：真实传输进度 */}
                  <div style={{
                    border: "1px solid #e8e8e8",
                    borderRadius: 8,
                    padding: "16px 20px",
                    background: "#FFFFFF",
                  }}>
                    <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 12 }}>
                      <span style={{ fontSize: "16px", fontWeight: "bold", color: "var(--text-label)" }}>
                        {transferJob.fileName || transferPath.split("/").pop() || t("domain.fileToSend")}
                      </span>
                      <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>
                        {transferJob.total
                          ? `${formatBytes(transferJob.processed)} / ${formatBytes(transferJob.total)}`
                          : "--"}
                      </span>
                    </div>

                    <ProgressBar value={percent} height={14} />

                    <div style={{ display: "flex", justifyContent: "space-between", fontSize: "14px", color: "var(--text-caption)", marginTop: 8 }}>
                      <span>{failed ? (transferJob.message || t("transferStatus.failed")) : statusText}</span>
                      <span>{percent === null ? "" : `${percent}%`}</span>
                    </div>
                  </div>

                  {/* 底部：取消传输（唯一的中断入口；关闭弹窗不会中断） */}
                  {!transferJob.done && (
                    <div style={{ display: "flex", justifyContent: "flex-end" }}>
                      <button
                        onClick={() => { void cancelTransfer(); }}
                        style={{
                          height: 36,
                          padding: "0 20px",
                          borderRadius: 4,
                          background: "#FFFFFF",
                          color: "var(--text-label)",
                          border: "1px solid var(--border-field)",
                          cursor: "pointer",
                          fontSize: "14px",
                          transition: "background-color 120ms",
                        }}
                        onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "var(--btn-secondary-hover)"; }}
                        onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                        onMouseDown={(e) => { e.currentTarget.style.backgroundColor = "var(--btn-secondary-pressed)"; }}
                        onMouseUp={(e) => { e.currentTarget.style.backgroundColor = "var(--btn-secondary-hover)"; }}
                      >{t("transfer.cancel")}</button>
                    </div>
                  )}
                  <div style={{ fontSize: "12px", color: "var(--text-caption)", textAlign: "center" }}>
                    {t("domain.transferCloseHint")}
                  </div>
                </div>
              );
            })()}
          </div>
        </div>
      )}

      {/* 新手引导遮罩层 */}
      {showGuide && (
        <div
          onClick={() => { setShowGuide(false); setGuideStep(1); setGuideReady(true); }}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.55)",
            zIndex: 1001,
          }}
        />
      )}

      {/* 引导提示框（独立于遮罩层，避免裁剪） */}
      {showGuide && guideReady && (
        <div
          onClick={(e) => e.stopPropagation()}
          style={{
            ...guideTooltipStyle,
            width: guideStep === 4 ? 460 : 380,
            background: "var(--color-primary)",
            borderRadius: 8,
            padding: "24px",
            zIndex: 1002,
            boxShadow: "0 8px 24px rgba(0,0,0,0.25)",
          }}
        >
          {/* 向上/向下箭头 */}
          <div style={{
            position: "absolute",
            [guideArrowUp ? "top" : "bottom"]: -8,
            left: "50%",
            transform: "translateX(-50%)",
            width: 0,
            height: 0,
            ...(guideArrowUp
              ? { borderLeft: "10px solid transparent", borderRight: "10px solid transparent", borderBottom: "10px solid var(--color-primary)" }
              : { borderLeft: "10px solid transparent", borderRight: "10px solid transparent", borderTop: "10px solid var(--color-primary)" }
            ),
          }} />

          {/* 头部 */}
          <div style={{
            display: "flex",
            justifyContent: "space-between",
            alignItems: "center",
          }}>
            <span style={{ fontSize: "18px", fontWeight: "bold", color: "#FFFFFF" }}>
              {guideStep === 1 ? t("domain.encryptFile")
                : guideStep === 2 ? t("domain.createInstance")
                : guideStep === 3 ? t("guide.visibleUserList")
                : guideStep === 4 ? t("guide.instanceList")
                : guideStep === 5 ? t("guide.whitelistList")
                : t("guide.exportList")}
            </span>
            <span style={{ fontSize: "14px", color: "#FFFFFF" }}>{guideStep}/6</span>
          </div>

          {/* 正文 */}
          <div style={{
            marginTop: 12,
            fontSize: "14px",
            color: "#FFFFFF",
            lineHeight: 1.6,
          }}>
            {guideStep === 1
              ? t("guide.step1")
              : guideStep === 2
              ? t("guide.step2")
              : guideStep === 3
              ? t("guide.step3")
              : guideStep === 4
              ? <>
                  <div style={{ marginBottom: 16 }}>
                    {t("guide.step4")}
                  </div>
                  <div style={{ fontWeight: "bold", marginBottom: 8 }}>
                    {t("guide.instanceStatusLegend")}
                  </div>
                  <ul style={{ margin: 0, paddingLeft: 20 }}>
                    <li style={{ marginBottom: 4 }}>{t("guide.legendPending")}</li>
                    <li style={{ marginBottom: 4 }}>{t("guide.legendApproved")}</li>
                    <li style={{ marginBottom: 4 }}>{t("guide.legendRunning")}</li>
                    <li style={{ marginBottom: 4 }}>{t("guide.legendRejected")}</li>
                    <li>{t("guide.legendEnded")}</li>
                  </ul>
                </>
              : guideStep === 5
              ? t("guide.step5")
              : t("guide.step6")
            }
          </div>

          {/* 底部 */}
          <div style={{
            marginTop: guideStep === 4 ? 24 : 20,
            display: "flex",
            justifyContent: "space-between",
            alignItems: "center",
          }}>
            <label
              style={{
                display: "flex",
                alignItems: "center",
                gap: 8,
                cursor: "pointer",
                fontSize: "14px",
                color: "#FFFFFF",
                userSelect: "none",
                padding: "4px 8px",
                margin: "-4px -8px",
                borderRadius: 4,
                transition: "background-color 120ms",
              }}
              onMouseEnter={(e) => { e.currentTarget.style.background = "rgba(255,255,255,0.08)"; }}
              onMouseLeave={(e) => { e.currentTarget.style.background = "transparent"; }}
            >
              <input
                type="checkbox"
                checked={guideDontShowAgain}
                onChange={(e) => setGuideDontShowAgain(e.target.checked)}
                style={{
                  width: 16,
                  height: 16,
                  accentColor: "#FFFFFF",
                  cursor: "pointer",
                }}
              />
              {t("guide.dontShowAgain")}
            </label>
            <div style={{ display: "flex", gap: 12 }}>
              {guideStep > 1 && (
                <button
                  onClick={() => {
                    if (guideStep > 1) {
                      setGuideStep(guideStep - 1);
                      setGuideReady(true);
                    }
                  }}
                  style={{
                    height: 32,
                    padding: "6px 16px",
                    borderRadius: 4,
                    background: "transparent",
                    color: "rgba(255,255,255,0.75)",
                    border: "1px solid rgba(255,255,255,0.3)",
                    cursor: "pointer",
                    fontSize: "14px",
                    fontWeight: 500,
                    whiteSpace: "nowrap",
                    transition: "background-color 120ms, border-color 120ms, color 120ms",
                  }}
                  onMouseEnter={(e) => {
                    e.currentTarget.style.background = "rgba(255,255,255,0.08)";
                    e.currentTarget.style.borderColor = "rgba(255,255,255,0.6)";
                    e.currentTarget.style.color = "#FFFFFF";
                  }}
                  onMouseLeave={(e) => {
                    e.currentTarget.style.background = "transparent";
                    e.currentTarget.style.borderColor = "rgba(255,255,255,0.3)";
                    e.currentTarget.style.color = "rgba(255,255,255,0.75)";
                  }}
                  onMouseDown={(e) => { e.currentTarget.style.background = "rgba(255,255,255,0.15)"; }}
                  onMouseUp={(e) => { e.currentTarget.style.background = "rgba(255,255,255,0.08)"; }}
                >{t("guide.prev")}</button>
              )}
              <button
                onClick={() => {
                  if (guideStep < 6) {
                    const next = guideStep + 1;
                    setGuideStep(next);
                    if (next === 4 || next === 5 || next === 6) setGuideReady(false);
                  } else {
                    setShowGuide(false);
                    setGuideStep(1);
                  }
                }}
                style={{
                  height: 32,
                  padding: "6px 16px",
                  borderRadius: 4,
                  background: "#FFFFFF",
                  color: "var(--color-primary)",
                  border: "none",
                  cursor: "pointer",
                  fontSize: "14px",
                  fontWeight: 500,
                  whiteSpace: "nowrap",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.background = "#E8F0FE"; }}
                onMouseLeave={(e) => { e.currentTarget.style.background = "#FFFFFF"; }}
                onMouseDown={(e) => { e.currentTarget.style.background = "#D0E0FA"; }}
                onMouseUp={(e) => { e.currentTarget.style.background = "#E8F0FE"; }}
              >{t("guide.next")}</button>
            </div>
          </div>
        </div>
      )}

      {/* 变更类操作的统一错误出口。接真实接口后每一次变更都可能被后端拒绝
          （权限、状态非法、重名…），必须把 message 显示出来，而不是装作成功。 */}
      <Toast message={actionError} onClose={() => setActionError("")} />
      <Toast message={actionNotice} kind="success" onClose={() => setActionNotice("")} />
    </div>
  );
}
