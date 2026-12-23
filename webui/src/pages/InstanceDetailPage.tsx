import { useCallback, useEffect, useRef, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";
import { Upload, ExternalLink, Download, Trash2 } from "lucide-react";

import {
  ApiError, auditApi, instanceApi, isInstanceLocallyAvailable, jobApi,
  type AuditInfo, type InstanceInfo, type SessionInfo,
} from "../api/client";
import { userNameOr, warmUserNames } from "../api/userNames";
import { useInstanceStatus, useKernelEvents } from "../api/instanceStatus";
import { jobPercent, useJobStream } from "../api/jobs";
import { errorText } from "../api/useAsyncAction";
import { useT, type TFunc } from "../i18n";
import { formatBytes } from "../utils/format";
import {
  auditStatus, instanceStatus, kernelEventKey, localityReasonKey, useStatusText,
  type Status,
} from "../utils/status";
import { ServerFilePicker } from "../components/FilePicker";
import {
  Button, Card, ConfirmDialog, DIALOG_STATUS_COLORS, EmptyState, GridTable, Modal, Pagination, ProgressBar, Toast,
} from "../components/ui";

// 与安全域详情页的子表格一致。
const PAGE_SIZE = 5;

/** 行数变少（如移除了末页最后一条）时把页码收回到最后一页，不停在空页上。 */
function clampPage(page: number, rowCount: number): number {
  return Math.min(page, Math.max(1, Math.ceil(rowCount / PAGE_SIZE)));
}

/** 详情页里成对出现的「标签 + 值」块。 */
function InfoField({ label, value }: { label: string; value: string }) {
  return (
    <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
      <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{label}</span>
      <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
        {value || "-"}
      </span>
    </div>
  );
}

/**
 * 授权截止时刻（epoch 毫秒）→ 展示文案，0 表示永久。
 *
 * 按 UTC+8 渲染并标注时区：期限以 GMT+8 存储，跟随本机时区会让同一条记录在不同机器上
 * 显示成不同的日期（与 utils::FormatExpireDate 同一口径）。
 */
function formatExpireAt(t: TFunc, expireAt?: number): string {
  if (!expireAt) return t("common.permanent");
  const shifted = new Date(expireAt + 8 * 3600 * 1000);
  const pad = (n: number) => String(n).padStart(2, "0");
  return `${shifted.getUTCFullYear()}-${pad(shifted.getUTCMonth() + 1)}-${pad(shifted.getUTCDate())} ` +
    `${pad(shifted.getUTCHours())}:${pad(shifted.getUTCMinutes())}:${pad(shifted.getUTCSeconds())} (UTC+8)`;
}

/** 距授权到期的剩余天数文案。0 = 永久。 */
function remainingDaysText(t: TFunc, expireAt?: number): string {
  if (!expireAt) return t("common.permanent");
  const days = Math.ceil((expireAt - Date.now()) / (24 * 3600 * 1000));
  return days <= 0 ? t("instance.alreadyExpired") : t("instance.remainingDays", { days });
}


function StatusBadge({ status }: { status: Status }) {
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
        border: `0.65px solid ${c.border}`,
        color: c.text,
        whiteSpace: "nowrap",
      }}
    >
      {statusText(status)}
    </span>
  );
}

function RunningStatusBadge({ status }: { status: Status }) {
  const statusText = useStatusText();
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
        background: "#ECFDF5",
        border: "1px solid #86EFAC",
        color: "#059669",
        whiteSpace: "nowrap",
      }}
    >
      {statusText(status)}
    </span>
  );
}

function PendingStatusBadge({ status }: { status: Status }) {
  const statusText = useStatusText();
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
        background: "#FFF8E1",
        border: "1px solid #FFB347",
        color: "#E67E22",
        whiteSpace: "nowrap",
      }}
    >
      {statusText(status)}
    </span>
  );
}

function EndedStatusBadge({ status }: { status: Status }) {
  const statusText = useStatusText();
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
        background: "#FFFFFF",
        border: "1px solid #CBD5E1",
        color: "#64748B",
        whiteSpace: "nowrap",
      }}
    >
      {statusText(status)}
    </span>
  );
}

function RejectedStatusBadge({ status }: { status: Status }) {
  const statusText = useStatusText();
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
        background: "#FEF2F2",
        color: "#C10007",
        border: "0.65px solid #FFA2A2",
        whiteSpace: "nowrap",
      }}
    >
      {statusText(status)}
    </span>
  );
}

function AuthorizedStatusBadge({ status }: { status: Status }) {
  const statusText = useStatusText();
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
        background: "#e6f4ff",
        border: "1px solid #91caff",
        color: "#1890ff",
        whiteSpace: "nowrap",
      }}
    >
      {statusText(status)}
    </span>
  );
}

/**
 * 删除入口（错误行 + 按钮 + 二次确认），PendingPage 与 EndedPage 共用。
 *
 * 不做 locality 门禁：这两类实例的加密盘从未被 LUKS 初始化过（那发生在首次启动），
 * 删除只动后端记录，不需要盘在本机——与 `dv instance delete` 的判据一致
 * （src/cli/commands/instance/delete_command.cpp:46-52，只有运行中才查 locality）。
 * 运行中/已授权实例的删除另有各自的门禁，不走这里。
 */
function DeleteInstanceSection({ instance, onDeleted }: {
  instance: InstanceInfo;
  onDeleted?: () => void;
}) {
  const t = useT();
  const navigate = useNavigate();
  const [showDeleteConfirm, setShowDeleteConfirm] = useState(false);
  const [deleteError, setDeleteError] = useState("");

  async function handleDelete() {
    setShowDeleteConfirm(false);
    try {
      await instanceApi.remove(instance.instanceCode);
      onDeleted?.();
      navigate("/");
    } catch (e) {
      setDeleteError(errorText(e));
    }
  }

  return (
    <>
      {deleteError && (
        <div style={{ fontSize: "var(--font-body)", color: "#DC2626", textAlign: "center" }}>
          {deleteError}
        </div>
      )}

      <div style={{ display: "flex", justifyContent: "center", marginTop: 16 }}>
        <button
          onClick={() => setShowDeleteConfirm(true)}
          style={{
            height: 36,
            padding: "0 24px",
            borderRadius: "var(--radius-button)",
            background: "transparent",
            color: "#EF4444",
            border: "1px solid #EF4444",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            display: "flex",
            alignItems: "center",
            gap: 8,
            transition: "background-color 120ms, border-color 120ms",
          }}
          onMouseEnter={(e) => {
            e.currentTarget.style.backgroundColor = "#FEF2F2";
            e.currentTarget.style.borderColor = "#DC2626";
          }}
          onMouseLeave={(e) => {
            e.currentTarget.style.backgroundColor = "transparent";
            e.currentTarget.style.borderColor = "#EF4444";
          }}
        >
          <Trash2 size={16} />
          {t("instance.delete")}
        </button>
      </div>

      <ConfirmDialog
        open={showDeleteConfirm}
        title={t("instance.delete")}
        message={t("instance.deleteConfirm")}
        confirmLabel={t("common.delete")}
        danger
        onConfirm={() => { void handleDelete(); }}
        onCancel={() => setShowDeleteConfirm(false)}
      />
    </>
  );
}

function PendingPage({ instance, onDeleted }: { instance: InstanceInfo; onDeleted?: () => void }) {
  const t = useT();
  return (
    <>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName}
        </h1>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 12 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            {/* 1行1列：实例编号，1行2列：名称 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.code")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceCode}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.name")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName}
              </span>
            </div>

            {/* 2行1列：状态，2行2列：磁盘分区 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
              {/* 用后端下发的文案，不写死："待审核"曾经把创建失败的实例也罩了进来。 */}
              <PendingStatusBadge status={instanceStatus(instance)} />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t(instance.storageMode === "directory" ? "instance.directoryRoot" : "instance.diskPartition")}</span>
              <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer", textDecoration: "underline" }}>
                {instance.storageMode === "directory" ? instance.directoryPath : instance.diskPartition}
              </span>
            </div>

            {/* 3行1列：申请时间，3行2列：授权期限 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.appliedAt")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.createdAtText}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.expireAt")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {formatExpireAt(t, instance.expireAt)}
              </span>
            </div>
          </div>
        </Card>

        <DeleteInstanceSection instance={instance} onDeleted={onDeleted} />
      </div>
    </>
  );
}

/**
 * 运行中的实例：导入 / 导出 / 白名单 / 删除，对应
 * `dv instance import|export|add-whitelist|remove-whitelist|delete`。
 *
 * 文件路径一律是**守护进程所在主机**上的绝对路径，经服务端文件选择器取得。
 */
function RunningPage({ instance, refreshVersion = 0, onChanged }: { instance: InstanceInfo; refreshVersion?: number; onChanged?: () => void }) {
  const t = useT();
  const navigate = useNavigate();
  // 提示语的成败由调用方显式声明，不从文案里猜——错误消息里同样可能出现"已"。
  const [toast, setToast] = useState<{ text: string; kind: "success" | "error" }>({ text: "", kind: "error" });
  const notify = (text: string, kind: "success" | "error" = "error") => setToast({ text, kind });

  // ---- 导入（dv instance import）----
  const [showImportModal, setShowImportModal] = useState(false);
  const [importPath, setImportPath] = useState("");
  const [showImportPicker, setShowImportPicker] = useState(false);
  const [importJobId, setImportJobId] = useState<string | null>(null);
  const importJob = useJobStream(importJobId);
  const importing = importJobId !== null && !importJob.done;

  // ---- 导出申请（dv instance export）----
  const [exportApplications, setExportApplications] = useState<
    { id: string; fileCode: string; fileName: string; size: string; status: Status; time: string }[]
  >([]);
  const [exportError, setExportError] = useState("");
  const [showExportFileModal, setShowExportFileModal] = useState(false);
  const [exportPath, setExportPath] = useState("");
  const [exportReason, setExportReason] = useState("");
  const [showExportPicker, setShowExportPicker] = useState(false);
  const [exportSubmitting, setExportSubmitting] = useState(false);

  // ---- 白名单 ----
  const [whitelistApplications, setWhitelistApplications] = useState<
    {
      applyCode: string; fileCode: string; appName: string; path: string; status: Status; time: string;
      applicant: string; expiry: string;
      /** 细粒度条目才有：被授权的完整命令行，以及 exact/prefix 匹配模式。 */
      cmdline?: string; matchMode?: "exact" | "prefix";
      applyReason?: string; rejectReason?: string;
    }[]
  >([]);
  const [whitelistError, setWhitelistError] = useState("");
  const [selectedWhitelistDetail, setSelectedWhitelistDetail] = useState<
    (typeof whitelistApplications)[number] | null
  >(null);
  const [showWhitelistDetailModal, setShowWhitelistDetailModal] = useState(false);
  const [showWhitelistPicker, setShowWhitelistPicker] = useState(false);
  const [whitelistExpire, setWhitelistExpire] = useState("");
  const [showWhitelistModal, setShowWhitelistModal] = useState(false);
  const [whitelistPath, setWhitelistPath] = useState("");
  const [whitelistSubmitting, setWhitelistSubmitting] = useState(false);
  // 提交失败的原因只在弹窗里展示。不能复用 whitelistError：那条渲染在页面上的
  // "应用白名单"卡片里，弹窗开着时正好被遮罩盖住，看起来像提示放错了地方。
  const [whitelistSubmitError, setWhitelistSubmitError] = useState("");
  // 细粒度授权：主程序之后的运行参数。只按可执行文件授权对解释器来说范围过宽
  // ——批了 python3 就等于批了它能跑的任何脚本——给了参数就把授权收紧到这一条
  // 命令行。空数组 = 沿用按路径授权的老语义。
  const [whitelistArgs, setWhitelistArgs] = useState<string[]>([]);
  const [whitelistAllowExtraArgs, setWhitelistAllowExtraArgs] = useState(false);
  const [showWhitelistArgPicker, setShowWhitelistArgPicker] = useState<number | null>(null);
  const [pendingRemoveCode, setPendingRemoveCode] = useState<string | null>(null);
  const [showDeleteConfirm, setShowDeleteConfirm] = useState(false);

  const [whitelistPage, setWhitelistPage] = useState(1);
  const [exportPage, setExportPage] = useState(1);
  // 路由没有按实例编号加 key，在侧边栏切换实例时本组件不会重新挂载。
  useEffect(() => {
    setWhitelistPage(1);
    setExportPage(1);
  }, [instance.instanceCode]);
  const whitelistPageShown = clampPage(whitelistPage, whitelistApplications.length);
  const exportPageShown = clampPage(exportPage, exportApplications.length);

  const mountPath = instance.mountPoint ?? "";
  // applyFiles 是父页面异步刷新的。把其内容纳入依赖，避免新申请最初只显示
  // 主程序名/路径“-”，而父数据到达后列表仍沿用旧快照。
  const whitelistApplyFilesKey = (instance.applyFiles ?? [])
    .map((file) => `${file.fileCode}:${file.filePath}:${file.cmdlineText ?? ""}`)
    .join("|");

  // 数据卷在不在这台机器上。同一账号在多台机器登录时，别的机器上创建的实例也会
  // 同步到本机，但这里既没有那块盘也挂不上——导入/导出/白名单/删除全都做不了，
  // 尤其删除会先删掉后端记录再"尽力而为"地格式化，在没有盘的机器上执行等于把
  // 另一台机器上的加密数据变成孤儿。与 statusText 正交，所以判在页面内部而不是
  // 再加一个状态分支。
  const locallyAvailable = isInstanceLocallyAvailable(instance);
  const canDelete = locallyAvailable || (instance.storageMode === "directory" && !!instance.directoryPath);
  const localityKey = localityReasonKey(instance.locality, instance.storageMode);
  const unavailableReason = localityKey ? t(localityKey) : t("locality.notOnThisMachine");

  // 实时运行态与内核拦截事件，对应 dv instance monitor / dv events --domain。
  const liveStatus = useInstanceStatus(instance.instanceCode);
  const kernelEvents = useKernelEvents(instance.domainId || null, 20);

  /**
   * 应用白名单表格：申请编号/状态/申请时间只有审核记录（auditApi.list("whitelist")）
   * 才有，路径只有已批准列表 applyFiles 才有——两边字段互补，各取所长后按 fileCode
   * 拼在一起。待审核/已拒绝的申请在 applyFiles 里没有对应项，路径显示"-"。
   *
   * 一条申请会展开成多条 AuditInfo（主程序 + 命令行本身 + 被内容锁定的参数文件 +
   * ldd 依赖），这张表要的是「一条申请一行」，所以先按 applyCode 分组：状态、时限、
   * 可移除的 fileCode 取主程序那条，展示主体优先用命令行那条。不分组的话 libc
   * 这类依赖会各占一行，还各带一个「移除」按钮。
   */
  function loadWhitelistApplications() {
    auditApi.list("whitelist", instance.domainCode)
      .then((r) => {
        const pathByFileCode = new Map(
          (instance.applyFiles ?? []).map((f) => [f.fileCode, f.filePath]),
        );
        const groups = new Map<string, AuditInfo[]>();
        r.audits
          .filter((a) => a.instanceCode === instance.instanceCode)
          .forEach((a) => {
            const list = groups.get(a.applyCode);
            if (list) list.push(a);
            else groups.set(a.applyCode, [a]);
          });
        setWhitelistApplications(
          Array.from(groups.values()).map((group) => {
            const head = group.find((a) => a.isMaster) ?? group[0];
            // 细粒度申请里命令行那一条的 fileName 存的就是整条命令行（后端只有
            // 这一列放得下它），网关已经解析好放在 cmdlineText 里。
            const argv = group.find((a) => a.cmdlineText);
            return {
              applyCode: head.applyCode,
              fileCode: head.fileCode,
              appName: argv?.cmdlineText ?? head.fileName,
              cmdline: argv?.cmdlineText,
              matchMode: argv?.matchMode,
              path: pathByFileCode.get(head.fileCode) ?? "-",
              status: auditStatus(head.status),
              time: head.createdAtText,
              applicant: head.applicantUserId,
              // expireAtText 里只有"永久"是中文，日期部分是 yyyy-MM-dd HH:mm:ss (UTC+8)，
              // 语言无关；所以按 expireAt 判永久，其余照用网关渲染好的那串。
              expiry: head.expireAt ? (head.expireAtText || "-") : t("common.permanent"),
              applyReason: head.applyReason?.trim() || group.find((a) => a.applyReason?.trim())?.applyReason?.trim() || "",
              rejectReason: head.rejectReason?.trim() || group.find((a) => a.rejectReason?.trim())?.rejectReason?.trim() || "",
            };
          })
        );
        setWhitelistError("");
      })
      .catch((e: ApiError) => setWhitelistError(e.message));
  }
  useEffect(loadWhitelistApplications, [instance.instanceCode, instance.domainCode, whitelistApplyFilesKey, refreshVersion]);

  async function handleRemoveWhitelist(code: string) {
    setPendingRemoveCode(null);
    setWhitelistError("");
    try {
      await instanceApi.removeWhitelist(instance.instanceCode, code);
      onChanged?.();
      loadWhitelistApplications();
    } catch (e) {
      setWhitelistError(errorText(e));
    }
  }

  async function handleAddWhitelist() {
    if (!whitelistPath.trim()) return;
    setWhitelistSubmitting(true);
    setWhitelistSubmitError("");
    try {
      // 空白参数不提交：argv 里混进一个空串会变成进程实际不会传的那一项，
      // 授权从此永远命中不了。
      const args = whitelistArgs.map((a) => a.trim()).filter((a) => a.length > 0);
      // expireDate 留空 = 永久（与 dv instance add-whitelist 一致）。
      // 给了参数才走细粒度授权：argv[0] 用主程序路径，与 shell 的习惯一致；
      // 哪个参数按内容锁定由网关判定（绝对路径且确实存在的普通文件），与
      // `dv instance add-whitelist -- ...` 共用 bridge::BuildArgvWhitelistSpec。
      await instanceApi.addWhitelist(
        instance.instanceCode,
        whitelistPath.trim(),
        whitelistExpire.trim() || undefined,
        args.length > 0
          ? {
              argv: [whitelistPath.trim(), ...args],
              matchMode: whitelistAllowExtraArgs ? "prefix" : "exact",
            }
          : undefined,
      );
      setShowWhitelistModal(false);
      setWhitelistPath("");
      setWhitelistExpire("");
      setWhitelistArgs([]);
      setWhitelistAllowExtraArgs(false);
      notify(t("whitelist.submitted"), "success");
      setWhitelistPage(1);
      onChanged?.();
      loadWhitelistApplications();
    } catch (e) {
      setWhitelistSubmitError(errorText(e));
    } finally {
      setWhitelistSubmitting(false);
    }
  }

  // 用户改了任何一项，上一次提交的报错就不再对应当前内容，先收起来。
  useEffect(() => {
    setWhitelistSubmitError("");
  }, [whitelistPath, whitelistArgs, whitelistAllowExtraArgs, whitelistExpire]);

  function loadExportApplications() {
    auditApi.list("export", instance.domainCode)
      .then((r) => {
        setExportApplications(
          r.audits
            .filter((a) => a.instanceCode === instance.instanceCode)
            .map((a) => ({
              id: a.applyCode,
              fileCode: a.fileCode,
              fileName: a.fileName,
              size: formatBytes(a.fileSize),
              status: auditStatus(a.status),
              time: a.createdAtText,
            }))
        );
        setExportError("");
      })
      .catch((e: ApiError) => setExportError(e.message));
  }
  useEffect(loadExportApplications, [instance.instanceCode, instance.domainCode, refreshVersion]);

  async function handleStartImport() {
    if (!importPath || importing) return;
    setToast({ text: "", kind: "error" });
    try {
      const result = await jobApi.importFile(instance.instanceCode, importPath);
      setImportJobId(result.jobId);
    } catch (e) {
      notify(errorText(e));
    }
  }

  // 导入完成后刷新实例详情并通知用户。
  useEffect(() => {
    if (!importJob.done) return;
    if (importJob.ok) {
      setShowImportModal(false);
      setImportPath("");
      setImportJobId(null);
      notify(t("instance.imported"), "success");
      onChanged?.();
    }
  }, [importJob.done, importJob.ok, onChanged]);

  async function handleSubmitExport() {
    if (!exportPath.trim() || exportSubmitting) return;
    setExportSubmitting(true);
    setToast({ text: "", kind: "error" });
    try {
      await instanceApi.exportFile(
        instance.instanceCode,
        exportPath.trim(),
        exportReason.trim() || undefined,
      );
      setShowExportFileModal(false);
      setExportPath("");
      setExportReason("");
      notify(t("instance.exportSubmitted"), "success");
      setExportPage(1);
      loadExportApplications();
    } catch (e) {
      notify(errorText(e));
    } finally {
      setExportSubmitting(false);
    }
  }

  async function handleDeleteInstance() {
    setShowDeleteConfirm(false);
    try {
      await instanceApi.remove(instance.instanceCode);
      onChanged?.();
      navigate("/");
    } catch (e) {
      notify(errorText(e));
    }
  }

  return (
    <div style={{ display: "flex", flexDirection: "column", minHeight: "100%" }}>
      <header style={{ marginBottom: 32, display: "flex", justifyContent: "space-between", alignItems: "center" }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName}
        </h1>
        <button
          onClick={() => setShowImportModal(true)}
          disabled={!locallyAvailable}
          title={locallyAvailable ? undefined : unavailableReason}
          style={{
            height: 36,
            padding: "0 20px",
            borderRadius: "var(--radius-button)",
            background: locallyAvailable ? "var(--color-primary)" : "var(--border)",
            color: locallyAvailable ? "var(--color-primary-text)" : "var(--text-caption)",
            border: "none",
            cursor: locallyAvailable ? "pointer" : "not-allowed",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            display: "flex",
            alignItems: "center",
            gap: 8,
            transition: "background-color 120ms",
          }}
          onMouseEnter={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "var(--color-primary-hover)"; }}
          onMouseLeave={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
          onMouseDown={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "var(--color-primary-pressed)"; }}
          onMouseUp={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "var(--color-primary-hover)"; }}
        >
          <Upload size={16} />
          {t("instance.import")}
        </button>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16, flex: 1 }}>
        {!locallyAvailable && (
          <div
            style={{
              padding: "12px 16px",
              borderRadius: "var(--radius-card)",
              background: "#FFF7E6",
              border: "1px solid #FFD591",
              color: "#874D00",
              fontSize: "var(--font-body)",
            }}
          >
            {t("instance.readOnlyRemote", { reason: unavailableReason })}
          </div>
        )}
        <Card>
          <div style={{ display: "grid", gridTemplateColumns: "1fr 1fr", gap: "24px 32px" }}>
            {/* 1行1列：实例编号，1行2列：名称 */}
            <InfoField label={t("instance.code")} value={instance.instanceCode} />
            <InfoField label={t("instance.name")} value={instance.instanceName} />

            {/* 2行1列：状态，2行2列：磁盘分区 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
              <RunningStatusBadge status={instanceStatus(instance)} />
            </div>
            <InfoField label={t(instance.storageMode === "directory" ? "instance.directoryRoot" : "instance.diskPartition")} value={instance.storageMode === "directory" ? instance.directoryPath ?? "" : instance.diskPartition} />

            {/* 3行1列：挂载路径，3行2列：创建时间 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.mountPath")}</span>
              {locallyAvailable ? (
                <span style={{ fontSize: "16px", color: "var(--color-primary)", display: "flex", alignItems: "center", gap: 4, fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace" }}>
                  {mountPath}
                  <ExternalLink size={14} />
                </span>
              ) : (
                // 盘不在本机，本机上并不存在这个路径——照着 /mnt/<编号> 显示只会
                // 让用户去 cd 一个空目录。
                <span style={{ fontSize: "16px", color: "var(--text-caption)" }}>{t("instance.mountNotApplicable")}</span>
              )}
            </div>
            <InfoField label={t("instance.createdAt")} value={instance.createdAtText} />

            {/* 4行1列：授权期限，4行2列：剩余运行时长 */}
            <InfoField label={t("instance.expireAt")} value={formatExpireAt(t, instance.expireAt)} />
            <InfoField label={t("instance.remainingRuntime")} value={remainingDaysText(t, instance.expireAt)} />
          </div>
        </Card>

        {/* 应用白名单：申请编号/状态/申请时间取自审核记录，路径取自已批准列表 applyFiles */}
        <Card>
          <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>
              {t("whitelist.section")}
            </h3>
            <button
              onClick={() => {
                setWhitelistPath("");
                setWhitelistExpire("");
                setWhitelistSubmitError("");
                setShowWhitelistModal(true);
              }}
              disabled={!locallyAvailable}
              title={locallyAvailable ? undefined : unavailableReason}
              style={{
                height: 32,
                padding: "0 16px",
                borderRadius: "var(--radius-button)",
                background: "transparent",
                color: locallyAvailable ? "var(--color-primary)" : "var(--text-caption)",
                border: `1px solid ${locallyAvailable ? "var(--color-primary)" : "var(--border)"}`,
                cursor: locallyAvailable ? "pointer" : "not-allowed",
                fontSize: "var(--font-body)",
                fontWeight: 500,
                transition: "background-color 120ms",
              }}
              onMouseEnter={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
              onMouseLeave={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "transparent"; }}
              onMouseDown={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "#D0E0FA"; }}
              onMouseUp={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
            >
              {t("whitelist.add")}
            </button>
          </div>
          {whitelistApplications.length === 0 ? (
            <EmptyState text={t("whitelist.empty")} />
          ) : (
            <GridTable
              rowKey={(item) => `${item.applyCode}-${item.fileCode}`}
              rows={whitelistApplications.slice((whitelistPageShown - 1) * PAGE_SIZE, whitelistPageShown * PAGE_SIZE)}
              columns={[
                { key: "applyCode", title: t("audit.applyCode"), value: (item) => item.applyCode || "-" },
                // 应用名称是完整命令行（含参数），路径只是其中的可执行文件，前者才是
                // 需要看全的那一列——上限给宽的那个，不要反过来。
                { key: "appName", title: t("whitelist.appName"), width: "320px", value: (item) => item.appName || "-" },
                { key: "path", title: t("common.path"), width: "240px", value: (item) => item.path || "-" },
                { key: "status", title: t("common.status"), render: (item) => <StatusBadge status={item.status} /> },
                { key: "time", title: t("instance.appliedAt"), value: (item) => item.time || "-" },
                {
                  key: "action", title: t("common.actions"), align: "right", render: (item) => (
                    item.status.key === "approved" ? (
                      <span
                        onClick={() => setPendingRemoveCode(item.fileCode)}
                        style={{ color: "#EF4444", cursor: "pointer", fontSize: "14px", transition: "color 120ms" }}
                        onMouseEnter={(e) => { e.currentTarget.style.color = "#c0322c"; e.currentTarget.style.textDecoration = "underline"; }}
                        onMouseLeave={(e) => { e.currentTarget.style.color = "#EF4444"; e.currentTarget.style.textDecoration = "none"; }}
                      >{t("common.remove")}</span>
                    ) : <span style={{ color: "var(--text-caption)", fontSize: "14px" }}>-</span>
                  ),
                },
              ]}
            />
          )}
          <Pagination
            page={whitelistPageShown}
            pageCount={Math.ceil(whitelistApplications.length / PAGE_SIZE)}
            onChange={setWhitelistPage}
          />
          {whitelistError && (
            <div style={{ marginTop: 8, fontSize: "var(--font-body)", color: "#EF4444" }}>{whitelistError}</div>
          )}
        </Card>

        <Card>
          <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>
              {t("instance.exportSection")}
            </h3>
            <button
              onClick={() => { setExportPath(""); setShowExportFileModal(true); }}
              disabled={!locallyAvailable}
              title={locallyAvailable ? undefined : unavailableReason}
              style={{
                height: 32,
                padding: "0 16px",
                borderRadius: "var(--radius-button)",
                background: "transparent",
                color: locallyAvailable ? "var(--color-primary)" : "var(--text-caption)",
                border: `1px solid ${locallyAvailable ? "var(--color-primary)" : "var(--border)"}`,
                cursor: locallyAvailable ? "pointer" : "not-allowed",
                fontSize: "var(--font-body)",
                fontWeight: 500,
                display: "flex",
                alignItems: "center",
                gap: 6,
                transition: "background-color 120ms",
              }}
              onMouseEnter={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
              onMouseLeave={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "transparent"; }}
              onMouseDown={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "#D0E0FA"; }}
              onMouseUp={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
            >
              <Download size={14} />
              {t("instance.exportFile")}
            </button>
          </div>
          {exportApplications.length === 0 ? (
            <EmptyState text={t("instance.exportEmpty")} />
          ) : (
            <GridTable
              rowKey={(item) => `${item.id}-${item.fileCode}`}
              rows={exportApplications.slice((exportPageShown - 1) * PAGE_SIZE, exportPageShown * PAGE_SIZE)}
              columns={[
                { key: "id", title: t("audit.applyCode"), value: (item) => item.id || "-" },
                { key: "fileCode", title: t("audit.fileCode"), value: (item) => item.fileCode || "-" },
                { key: "fileName", title: t("transfer.colFileName"), width: "320px", value: (item) => item.fileName || "-" },
                { key: "size", title: t("audit.fileSize"), value: (item) => item.size || "-" },
                { key: "status", title: t("common.status"), render: (item) => <StatusBadge status={item.status} /> },
                { key: "time", title: t("instance.appliedAt"), value: (item) => item.time || "-" },
              ]}
            />
          )}
          <Pagination
            page={exportPageShown}
            pageCount={Math.ceil(exportApplications.length / PAGE_SIZE)}
            onChange={setExportPage}
          />
          {exportError && (
            <div style={{ marginTop: 8, fontSize: "var(--font-body)", color: "#EF4444" }}>{exportError}</div>
          )}
        </Card>

        {/* 实时运行态 + 内核拦截事件（dv instance monitor / dv events --domain）。
            这里显示的是内核视角的真实状态：即便有人绕开 dv 直接用原生命令访问域内
            数据被拦截，也会出现在这个列表里。 */}
        <Card>
          <div style={{ display: "flex", alignItems: "center", gap: 10, marginBottom: 12 }}>
            <span style={{
              width: 8, height: 8, borderRadius: "50%",
              background: liveStatus?.running ? "#52c41a" : "#d9d9d9",
            }} />
            <span style={{ fontSize: "var(--font-body)", color: "var(--text-caption)" }}>
              {t("instance.liveStatus")}
            </span>
            <span style={{ fontSize: "13px", color: "var(--text-label)" }}>
              {liveStatus ? (liveStatus.running ? t("status.running") : t("instance.stopped")) : t("instance.connecting")}
            </span>
            {liveStatus?.mountPoint && (
              <span style={{ fontSize: "12px", color: "var(--text-caption)", fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace" }}>
                {liveStatus.mountPoint}
              </span>
            )}
          </div>

          <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", marginBottom: 8 }}>
            {t("instance.kernelEvents", { count: kernelEvents.length })}
          </div>
          {kernelEvents.length === 0 ? (
            <div style={{ padding: "20px 0", textAlign: "center", color: "var(--text-caption)", fontSize: "13px" }}>
              {t("instance.noKernelEvents")}
            </div>
          ) : (
            <div style={{
              maxHeight: 220, overflowY: "auto",
              fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace", fontSize: "12px",
            }}>
              {kernelEvents.map((event, i) => (
                <div key={`${event.timestamp}-${i}`} style={{
                  padding: "6px 0", borderBottom: "1px solid var(--border-separator, #f2f2f2)",
                  display: "flex", gap: 12,
                }}>
                  <span style={{ color: "#EF4444", flexShrink: 0 }}>
                    {(() => {
                      const key = kernelEventKey(event.type);
                      return key ? t(key) : t("event.unknown", { type: event.type });
                    })()}
                  </span>
                  <span style={{ color: "var(--text-caption)", flexShrink: 0 }}>pid {event.pid}</span>
                  <span style={{ color: "var(--text-label)", wordBreak: "break-all" }}>
                    {event.execPath} → {event.filePath}
                  </span>
                </div>
              ))}
            </div>
          )}
        </Card>
      </div>

      <div style={{ display: "flex", justifyContent: "center", marginTop: 32 }}>
        <button
          onClick={() => setShowDeleteConfirm(true)}
          // 删除运行中的实例必须卸载并格式化那块加密盘。盘不在本机时执行只会先把
          // 后端记录删掉，另一台机器上的加密数据就此没人管得到。
          disabled={!canDelete}
          title={canDelete ? undefined : unavailableReason}
          style={{
            height: 36,
            padding: "0 24px",
            borderRadius: "var(--radius-button)",
            background: "transparent",
            color: canDelete ? "#EF4444" : "var(--text-caption)",
            border: `1px solid ${canDelete ? "#EF4444" : "var(--border)"}`,
            cursor: canDelete ? "pointer" : "not-allowed",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            display: "flex",
            alignItems: "center",
            gap: 6,
            transition: "background-color 120ms",
          }}
          onMouseEnter={(e) => { if (canDelete) e.currentTarget.style.backgroundColor = "#fff1f0"; }}
          onMouseLeave={(e) => { if (canDelete) e.currentTarget.style.backgroundColor = "transparent"; }}
          onMouseDown={(e) => { if (canDelete) e.currentTarget.style.backgroundColor = "#ffd8d5"; }}
          onMouseUp={(e) => { if (canDelete) e.currentTarget.style.backgroundColor = "#fff1f0"; }}
        >
          <Trash2 size={16} />
          {t("instance.delete")}
        </button>
      </div>

      {/* 导入文件（dv instance import）：.sealed 会先解密，其他文件原样写入挂载目录。 */}
      <Modal
        open={showImportModal}
        title={t("instance.importTitle")}
        width={560}
        onClose={importing ? undefined : () => { setShowImportModal(false); setImportPath(""); setImportJobId(null); }}
        footer={
          <>
            <Button
              disabled={importing}
              onClick={() => { setShowImportModal(false); setImportPath(""); setImportJobId(null); }}
            >{t("common.cancel")}</Button>
            <Button variant="primary" disabled={!importPath || importing} onClick={() => { void handleStartImport(); }}>
              {importing ? t("instance.importing") : t("instance.import")}
            </Button>
          </>
        }
      >
        <div style={{ fontSize: "14px", color: "var(--text-label)", marginBottom: 12 }}>
          <span style={{ color: "#ff4d4f" }}>*</span> {t("instance.pickFileLabel")}
        </div>
        <div style={{ display: "flex", gap: 8 }}>
          <div
            style={{
              flex: 1, height: 40, border: "1px solid #d9d9d9", borderRadius: 6,
              display: "flex", alignItems: "center", padding: "0 12px",
              boxSizing: "border-box", overflow: "hidden",
            }}
            title={importPath}
          >
            <span style={{
              fontSize: "14px", color: importPath ? "var(--text-label)" : "#8c8c8c",
              whiteSpace: "nowrap", overflow: "hidden", textOverflow: "ellipsis",
              textAlign: "left",
            }}>
              {importPath || t("instance.noFileSelected")}
            </span>
          </div>
          <Button disabled={importing} onClick={() => setShowImportPicker(true)}>{t("common.browse")}</Button>
        </div>

        <div style={{ marginTop: 12, fontSize: "12px", color: "var(--text-caption)", lineHeight: 1.6 }}>
          <code>.sealed</code> {t("instance.importHintBefore")} <code>{mountPath}</code>{t("instance.importHintAfter")}
        </div>

        {importing && (
          <div style={{ marginTop: 24 }}>
            <ProgressBar value={jobPercent(importJob)} label={t("instance.importProgress")} />
            <div style={{ marginTop: 12, textAlign: "center", fontSize: "13px", color: "#8c8c8c" }}>
              {importJob.total
                ? `${formatBytes(importJob.processed)} / ${formatBytes(importJob.total)}`
                : t("instance.importingWait")}
            </div>
          </div>
        )}

        {importJob.done && !importJob.ok && (
          <div style={{
            marginTop: 16, padding: "10px 12px", borderRadius: 4,
            background: "var(--bg-error, #fef2f2)", color: "var(--text-error, #b91c1c)", fontSize: "13px",
          }}>
            {t("instance.importFailed", { reason: importJob.message || t("common.unknownError") })}
          </div>
        )}
      </Modal>

      {/* 导出申请（dv instance export） */}
      <Modal
        open={showExportFileModal}
        title={t("instance.exportTitle")}
        width={560}
        onClose={() => { setShowExportFileModal(false); setExportReason(""); }}
        footer={
          <>
            <Button onClick={() => { setShowExportFileModal(false); setExportReason(""); }}>{t("common.cancel")}</Button>
            <Button variant="primary" disabled={!exportPath.trim() || exportSubmitting} onClick={() => { void handleSubmitExport(); }}>
              {exportSubmitting ? t("instanceCreate.submitting") : t("instanceCreate.submit")}
            </Button>
          </>
        }
      >
        <div style={{ fontSize: "14px", color: "var(--text-label)", marginBottom: 12 }}>
          <span style={{ color: "#ff4d4f" }}>*</span> {t("instance.exportFileLabel")}
        </div>
        <div style={{ display: "flex", gap: 8 }}>
          <div
            style={{
              flex: 1, height: 40, border: "1px solid #d9d9d9", borderRadius: 6,
              display: "flex", alignItems: "center", padding: "0 12px",
              boxSizing: "border-box", overflow: "hidden",
            }}
            title={exportPath}
          >
            <span style={{
              fontSize: "14px", color: exportPath ? "var(--text-label)" : "#8c8c8c",
              whiteSpace: "nowrap", overflow: "hidden", textOverflow: "ellipsis",
            }}>
              {exportPath || t("instance.noFileSelected")}
            </span>
          </div>
          <Button onClick={() => setShowExportPicker(true)}>{t("common.browse")}</Button>
        </div>
        <div style={{ marginTop: 16 }}>
          <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 8 }}>
            <span style={{ fontSize: "14px", color: "var(--text-label)" }}>{t("instance.exportReasonLabel")}</span>
            <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>{exportReason.length}/500</span>
          </div>
          <textarea
            value={exportReason}
            onChange={(e) => setExportReason(e.target.value.slice(0, 500))}
            maxLength={500}
            rows={3}
            placeholder={t("instance.exportReasonPlaceholder")}
            style={{
              width: "100%", border: "1px solid #d9d9d9", borderRadius: 6,
              padding: "8px 12px", fontSize: "14px", color: "var(--text-label)",
              resize: "vertical", boxSizing: "border-box", fontFamily: "inherit",
            }}
          />
        </div>
        <div style={{ marginTop: 12, fontSize: "12px", color: "var(--text-caption)", lineHeight: 1.6 }}>
          {t("instance.exportHintBefore")} <code>{mountPath}</code>{t("instance.exportHintAfter")}
        </div>
      </Modal>

      {/* 添加白名单（dv instance add-whitelist） */}
      <Modal
        open={showWhitelistModal}
        title={t("whitelist.addTitle")}
        width={560}
        onClose={() => setShowWhitelistModal(false)}
        footer={
          <>
            <Button onClick={() => setShowWhitelistModal(false)}>{t("common.cancel")}</Button>
            <Button variant="primary" disabled={!whitelistPath.trim() || whitelistSubmitting} onClick={() => { void handleAddWhitelist(); }}>
              {whitelistSubmitting ? t("instanceCreate.submitting") : t("instanceCreate.submit")}
            </Button>
          </>
        }
      >
        <div style={{ fontSize: "14px", color: "var(--text-label)", marginBottom: 12 }}>
          <span style={{ color: "#ff4d4f" }}>*</span> {t("whitelist.mainProgramLabel")}
        </div>
        <div style={{ display: "flex", gap: 8 }}>
          <div
            style={{
              flex: 1, height: 40, border: "1px solid #d9d9d9", borderRadius: 6,
              display: "flex", alignItems: "center", padding: "0 12px",
              boxSizing: "border-box", overflow: "hidden",
            }}
            title={whitelistPath}
          >
            <span style={{
              fontSize: "14px", color: whitelistPath ? "var(--text-label)" : "#8c8c8c",
              whiteSpace: "nowrap", overflow: "hidden", textOverflow: "ellipsis",
            }}>
              {whitelistPath || t("whitelist.noProgramSelected")}
            </span>
          </div>
          <Button onClick={() => setShowWhitelistPicker(true)}>{t("common.browse")}</Button>
        </div>

        {/* 运行参数：给了就把授权收紧到这一条命令行（细粒度），不给就是按路径授权。 */}
        <div style={{ fontSize: "14px", color: "var(--text-label)", margin: "20px 0 8px" }}>
          {t("whitelist.argsLabel")}
          <span style={{ fontSize: "13px", color: "#8c8c8c", marginLeft: 4 }}>
            {t("whitelist.argsOptional")}
          </span>
        </div>
        <div style={{ display: "flex", flexDirection: "column", gap: 8 }}>
          {whitelistArgs.map((arg, index) => (
            <div key={index} style={{ display: "flex", gap: 8, alignItems: "center" }}>
              <span style={{ fontSize: "12px", color: "var(--text-caption)", width: 34 }}>
                {`[${index + 1}]`}
              </span>
              <input
                value={arg}
                onChange={(e) => {
                  const next = [...whitelistArgs];
                  next[index] = e.target.value;
                  setWhitelistArgs(next);
                }}
                placeholder={t("whitelist.argPlaceholder")}
                style={{
                  flex: 1, height: 36, padding: "0 12px", borderRadius: 6,
                  border: "1px solid #d9d9d9", fontSize: "14px", color: "var(--text-label)",
                  outline: "none", boxSizing: "border-box",
                }}
              />
              <Button onClick={() => setShowWhitelistArgPicker(index)}>{t("common.browse")}</Button>
              <Button onClick={() => setWhitelistArgs(whitelistArgs.filter((_, i) => i !== index))}>
                {t("common.remove")}
              </Button>
            </div>
          ))}
          <div>
            <Button onClick={() => setWhitelistArgs([...whitelistArgs, ""])}>
              {t("whitelist.addArg")}
            </Button>
          </div>
        </div>

        {whitelistArgs.length > 0 && (
          <>
            <label style={{ display: "flex", alignItems: "center", gap: 8, marginTop: 12, fontSize: "14px", color: "var(--text-label)" }}>
              <input
                type="checkbox"
                checked={whitelistAllowExtraArgs}
                onChange={(e) => setWhitelistAllowExtraArgs(e.target.checked)}
              />
              {t("whitelist.allowExtraArgs")}
            </label>
            <div style={{ marginTop: 8, fontSize: "12px", color: "var(--text-caption)", lineHeight: 1.6 }}>
              {t("whitelist.argsHint")}
            </div>
          </>
        )}

        <div style={{ fontSize: "14px", color: "var(--text-label)", margin: "20px 0 12px" }}>
          {t("instance.expireAtPlain")}<span style={{ fontSize: "13px", color: "#8c8c8c", marginLeft: 4 }}>{t("whitelist.expireOptional")}</span>
        </div>
        <input
          type="date"
          value={whitelistExpire}
          onChange={(e) => setWhitelistExpire(e.target.value)}
          style={{
            height: 40, padding: "0 12px", borderRadius: 6,
            border: "1px solid #d9d9d9", fontSize: "14px", color: "var(--text-label)",
            outline: "none", boxSizing: "border-box",
          }}
        />

        <div style={{ marginTop: 12, fontSize: "12px", color: "var(--text-caption)", lineHeight: 1.6 }}>
          {t("whitelist.addHint")}
        </div>

        {/* 报错可能针对路径、参数或期限（网关原样透传），所以不挂在某一个字段下，
            而是放在提交按钮正上方——同 AddVisibleUserModal 的样式。 */}
        {whitelistSubmitError && (
          <div style={{ display: "flex", alignItems: "flex-start", gap: 4, marginTop: 12 }}>
            <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="var(--text-error)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" style={{ flexShrink: 0, marginTop: 2 }}>
              <circle cx="12" cy="12" r="10" />
              <line x1="12" y1="8" x2="12" y2="12" />
              <line x1="12" y1="16" x2="12.01" y2="16" />
            </svg>
            <span style={{ fontSize: "14px", color: "var(--text-error)", lineHeight: 1.5, wordBreak: "break-all" }}>
              {whitelistSubmitError}
            </span>
          </div>
        )}
      </Modal>

      <Modal
        open={showWhitelistDetailModal && selectedWhitelistDetail !== null}
        title={t("whitelist.detailTitle")}
        width={620}
        onClose={() => {
          setShowWhitelistDetailModal(false);
          setSelectedWhitelistDetail(null);
        }}
        footer={
          <Button onClick={() => {
            setShowWhitelistDetailModal(false);
            setSelectedWhitelistDetail(null);
          }}>{t("common.close")}</Button>
        }
      >
        {selectedWhitelistDetail && (
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "18px 24px",
          }}>
            <InfoField label={t("audit.applyCode")} value={selectedWhitelistDetail.applyCode} />
            <InfoField label={t("audit.applicant")} value={selectedWhitelistDetail.applicant} />
            {selectedWhitelistDetail.cmdline ? (
              <div style={{ gridColumn: "1 / -1", fontSize: "16px", color: "var(--text-label)", fontWeight: 500, wordBreak: "break-all" }}>
                {selectedWhitelistDetail.appName}
              </div>
            ) : (
              <InfoField label={t("whitelist.appName")} value={selectedWhitelistDetail.appName} />
            )}
            <InfoField label={t("audit.fileCode")} value={selectedWhitelistDetail.fileCode} />
            {selectedWhitelistDetail.matchMode && (
              <InfoField
                label={t("whitelist.matchMode")}
                value={
                  selectedWhitelistDetail.matchMode === "prefix"
                    ? t("whitelist.matchModePrefix")
                    : t("whitelist.matchModeExact")
                }
              />
            )}
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
              <StatusBadge status={selectedWhitelistDetail.status} />
            </div>
            <InfoField label={t("instance.appliedAt")} value={selectedWhitelistDetail.time} />
            <InfoField label={t("instance.expireAt")} value={selectedWhitelistDetail.expiry} />
            <div style={{ display: "flex", flexDirection: "column", gap: 4, gridColumn: "1 / -1" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.path")}</span>
              <span style={{
                fontSize: "16px",
                color: "var(--text-label)",
                fontWeight: 500,
                wordBreak: "break-all",
              }}>
                {selectedWhitelistDetail.path || "-"}
              </span>
            </div>
            {selectedWhitelistDetail.applyReason && (
              <div style={{ display: "flex", flexDirection: "column", gap: 4, gridColumn: "1 / -1" }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.applyReason")}</span>
                <span style={{ fontSize: "14px", color: "var(--text-label)", whiteSpace: "pre-wrap", wordBreak: "break-word" }}>
                  {selectedWhitelistDetail.applyReason}
                </span>
              </div>
            )}
            {selectedWhitelistDetail.rejectReason && (
              <div style={{ display: "flex", flexDirection: "column", gap: 4, gridColumn: "1 / -1" }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("audit.rejectReason")}</span>
                <span style={{ fontSize: "14px", color: "var(--text-label)", whiteSpace: "pre-wrap", wordBreak: "break-word" }}>
                  {selectedWhitelistDetail.rejectReason}
                </span>
              </div>
            )}
          </div>
        )}
      </Modal>

      <ServerFilePicker
        open={showImportPicker}
        mode="file"
        title={t("instance.pickImportFile")}
        confirmLabel={t("common.select")}
        onPick={setImportPath}
        onClose={() => setShowImportPicker(false)}
      />
      <ServerFilePicker
        open={showExportPicker}
        mode="file"
        title={t("instance.pickExportFile")}
        initialPath={mountPath}
        onPick={setExportPath}
        onClose={() => setShowExportPicker(false)}
      />
      <ServerFilePicker
        open={showWhitelistPicker}
        mode="file"
        title={t("instanceCreate.pickMainProgram")}
        initialPath="/usr/bin"
        confirmLabel={t("common.add")}
        onPick={setWhitelistPath}
        onClose={() => setShowWhitelistPicker(false)}
      />
      {/* 参数里的脚本/jar 等文件。走服务端浏览是有意的：只有绝对路径才能被按
          内容锁定，内核侧没有调用方的工作目录去解析相对路径。 */}
      <ServerFilePicker
        open={showWhitelistArgPicker !== null}
        mode="file"
        title={t("whitelist.pickArgFile")}
        initialPath="/"
        confirmLabel={t("common.add")}
        onPick={(picked) => {
          if (showWhitelistArgPicker === null) return;
          const next = [...whitelistArgs];
          next[showWhitelistArgPicker] = picked;
          setWhitelistArgs(next);
        }}
        onClose={() => setShowWhitelistArgPicker(null)}
      />

      <ConfirmDialog
        open={pendingRemoveCode !== null}
        title={t("whitelist.removeTitle")}
        message={t("whitelist.removeConfirm")}
        confirmLabel={t("common.remove")}
        danger
        onConfirm={() => { void handleRemoveWhitelist(pendingRemoveCode!); }}
        onCancel={() => setPendingRemoveCode(null)}
      />
      <ConfirmDialog
        open={showDeleteConfirm}
        title={t("instance.delete")}
        message={
          <>
            {instance.storageMode === "directory" ? t("instance.directoryDelete") : <>
              {t("instance.deleteRunningBefore")}<b>{t("instance.deleteRunningDisk", { disk: instance.diskPartition })}</b>{t("instance.deleteRunningAfter")}
            </>}
            <br />
            {t("instance.deleteRunningConfirm2")}
          </>
        }
        confirmLabel={t("common.delete")}
        danger
        onConfirm={() => { void handleDeleteInstance(); }}
        onCancel={() => setShowDeleteConfirm(false)}
      />
      <Toast message={toast.text} kind={toast.kind} onClose={() => setToast({ text: "", kind: "error" })} />
    </div>
  );
}
/**
 * 终态三兄弟（已结束 / 已暂停 / 已过期）的只读详情页 + 删除入口。
 *
 * 删除入口是必需的：已暂停 = 欠费停服（后端 BillingScheduleTask 把运行中压成 5），
 * 已过期 = 授权到期。没有这颗按钮的话，这类实例在 web 端就永远清不掉——而
 * `dv instance delete` 对它们本来就是放行的。
 */
function EndedPage({ instance, onDeleted }: { instance: InstanceInfo; onDeleted?: () => void }) {
  const t = useT();
  return (
    <>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName}
        </h1>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            {/* 1行1列：实例编号，1行2列：名称 */}
            <InfoField label={t("instance.code")} value={instance.instanceCode} />
            <InfoField label={t("instance.name")} value={instance.instanceName} />

            {/* 2行1列：状态，2行2列：磁盘分区 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
              <EndedStatusBadge status={instanceStatus(instance)} />
            </div>
            <InfoField label={t(instance.storageMode === "directory" ? "instance.directoryRoot" : "instance.diskPartition")} value={instance.storageMode === "directory" ? instance.directoryPath ?? "" : instance.diskPartition} />

            {/* 3行1列：挂载路径，3行2列：创建时间 */}
            <InfoField label={t("instance.mountPath")} value="-" />
            <InfoField label={t("instance.createdAt")} value={instance.createdAtText} />

            {/* 4行1列：授权期限，4行2列：剩余运行时长 */}
            <InfoField label={t("instance.expireAt")} value={formatExpireAt(t, instance.expireAt)} />
            <InfoField label={t("instance.remainingRuntime")} value={remainingDaysText(t, instance.expireAt)} />
          </div>
        </Card>

        <DeleteInstanceSection instance={instance} onDeleted={onDeleted} />
      </div>
    </>
  );
}

function RejectedPage({ instance, creatorName }: { instance: InstanceInfo; creatorName: string }) {
  const t = useT();
  const navigate = useNavigate();

  const handleReapply = () => {
    navigate(`/domains/${instance.domainCode}/instances/create`);
  };

  return (
    <>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName}
        </h1>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.code")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceCode}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.name")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
              <RejectedStatusBadge status={instanceStatus(instance)} />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.path")}</span>
              <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer", display: "flex", alignItems: "center", gap: 4 }}>
                {instance.storageMode === "directory" ? instance.directoryPath : instance.diskPartition}
                <ExternalLink size={14} />
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.domainCreator")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {creatorName}
              </span>
            </div>
            <div></div>
            {/* 同上：没有"拒绝时间"字段，展示申请时间。 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("instance.appliedAt")}</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.createdAtText}
              </span>
            </div>
          </div>
        </Card>

        <div style={{
          padding: "16px 24px",
          background: "#FFFFFF",
          borderRadius: 8,
          border: "1px solid #e8e8e8",
          display: "flex",
          alignItems: "center",
          justifyContent: "center",
        }}>
          <div style={{ fontSize: "17px", color: "#DC2626" }}>{t("instance.rejectedTitle")}</div>
        </div>

        <div style={{
          display: "flex",
          alignItems: "center",
          justifyContent: "center",
          marginTop: 16,
        }}>
          <div
            onClick={handleReapply}
            style={{ fontSize: "14px", color: "var(--color-primary)", textDecoration: "underline", cursor: "pointer", transition: "color 120ms" }}
            onMouseEnter={(e) => { e.currentTarget.style.color = "var(--link-hover)"; }}
            onMouseLeave={(e) => { e.currentTarget.style.color = "var(--color-primary)"; }}
          >
            {t("instance.reapply")}
          </div>
        </div>
      </div>
    </>
  );
}

/**
 * 创建失败的实例：本地建了记录但同步后端失败，编号还是临时的 TMP_I。
 *
 * 后端从不知道它的存在，所以它既不会被审核也永远不会流转到别的状态——唯一能做的
 * 就是删掉重建。删除走的是 CoreLib 里的"只删本地"分支（同创建失败的安全域），
 * 不会发请求给后端，也不碰磁盘：创建阶段只读了块设备的 volume id，加密盘要到
 * start 才初始化。
 */
function CreateFailedPage({ instance, onDeleted }: {
  instance: InstanceInfo;
  onDeleted?: () => void;
}) {
  const t = useT();
  const navigate = useNavigate();
  const [showDeleteConfirm, setShowDeleteConfirm] = useState(false);
  const [deleteError, setDeleteError] = useState("");

  async function handleDelete() {
    setShowDeleteConfirm(false);
    try {
      await instanceApi.remove(instance.instanceCode);
      onDeleted?.();
      navigate("/");
    } catch (e) {
      setDeleteError(errorText(e));
    }
  }

  return (
    <>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName}
        </h1>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16 }}>
        <Card>
          <div style={{ display: "grid", gridTemplateColumns: "1fr 1fr", gap: "24px 32px" }}>
            {/* 1行1列：实例编号，1行2列：名称 */}
            <InfoField label={t("instance.code")} value={instance.instanceCode} />
            <InfoField label={t("instance.name")} value={instance.instanceName} />

            {/* 2行1列：状态，2行2列：磁盘分区 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
              <RejectedStatusBadge status={instanceStatus(instance)} />
            </div>
            <InfoField label={t(instance.storageMode === "directory" ? "instance.directoryRoot" : "instance.diskPartition")} value={instance.storageMode === "directory" ? instance.directoryPath ?? "" : instance.diskPartition} />

            {/* 3行1列：创建时间，3行2列：授权期限 */}
            <InfoField label={t("instance.createdAt")} value={instance.createdAtText} />
            <InfoField label={t("instance.expireAt")} value={formatExpireAt(t, instance.expireAt)} />
          </div>
        </Card>

        <div style={{
          padding: "16px 24px",
          background: "#FFFFFF",
          borderRadius: 8,
          border: "1px solid #e8e8e8",
          display: "flex",
          flexDirection: "column",
          alignItems: "center",
          gap: 8,
        }}>
          <div style={{ fontSize: "17px", color: "#DC2626" }}>{t("instance.createFailedTitle")}</div>
          <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", textAlign: "center" }}>
            {t("instance.createFailedHint")}
          </div>
        </div>

        {deleteError && (
          <div style={{ fontSize: "var(--font-body)", color: "#DC2626", textAlign: "center" }}>
            {deleteError}
          </div>
        )}

        <div style={{ display: "flex", justifyContent: "center", gap: 12 }}>
          <Button variant="danger" onClick={() => setShowDeleteConfirm(true)}>
            <Trash2 size={16} />
            {t("common.delete")}
          </Button>
          <Button variant="secondary" onClick={() => navigate(`/domains/${instance.domainCode}/instances/create`)}>
            {t("instance.recreate")}
          </Button>
        </div>
      </div>

      <ConfirmDialog
        open={showDeleteConfirm}
        title={t("instance.delete")}
        message={
          <>
            {instance.storageMode === "directory" ? t("instance.directoryDelete") : t("instance.deleteCreateFailedHint", { disk: instance.diskPartition })}
            <br />
            {t("instance.deleteConfirmShort")}
          </>
        }
        confirmLabel={t("common.delete")}
        danger
        onConfirm={() => { void handleDelete(); }}
        onCancel={() => setShowDeleteConfirm(false)}
      />
    </>
  );
}

/**
 * 已授权实例：启动（对应 dv instance start）或删除（dv instance delete）。
 *
 * 启动会解锁 LUKS 加密盘并挂载到 /mnt/<实例编号>，是特权操作，全程由 root 守护进程
 * 执行。这里只发起并订阅真实运行态。
 *
 * 原实现是一段纯模拟：setInterval 每 1.8s 推进 1%，跑满后用 `Math.random() > 0.5`
 * 决定成功或失败（失败还给一个写死的"错误码 202"），前面还挂着一整套时长选择 →
 * 付款确认 → 支付成功/失败的弹窗链。proto 里没有任何计费接口，那套流程不收钱也不
 * 记账；展示一个假的支付流程比不展示更糟，故整体移除。
 *
 * 删除不限于运行中实例——CLI 的 `dv instance delete` 对已授权、未启动的实例同样
 * 放行，且不带格式化警告：加密盘要到 start 才初始化，这时候删除还没碰过磁盘。
 */
function AuthorizedPage({ instance, onChanged }: { instance: InstanceInfo; onChanged?: () => void }) {
  const t = useT();
  const navigate = useNavigate();
  const [starting, setStarting] = useState(false);
  const [startError, setStartError] = useState("");
  const [showConfirm, setShowConfirm] = useState(false);
  const [showDeleteConfirm, setShowDeleteConfirm] = useState(false);
  const [deleteError, setDeleteError] = useState("");
  // 启动成功后订阅实例运行态（同 dv instance monitor），真实反映 STOPPED -> RUNNING。
  const [watching, setWatching] = useState(false);
  const status = useInstanceStatus(watching ? instance.instanceCode : null);
  // 数据卷不在本机（多机登录同一账号，记录是从别的机器同步来的）就没法启动。
  const locallyAvailable = isInstanceLocallyAvailable(instance);
  const localityKey = localityReasonKey(instance.locality, instance.storageMode);
  const unavailableReason = localityKey ? t(localityKey) : t("locality.notOnThisMachine");
  const startDisabled = starting || !locallyAvailable;

  useEffect(() => {
    if (status?.running) {
      onChanged?.();
    }
  }, [status?.running, onChanged]);

  const handleStart = async () => {
    setShowConfirm(false);
    setStarting(true);
    setStartError("");
    try {
      await instanceApi.start(instance.instanceCode);
      setWatching(true);
      onChanged?.();
    } catch (e) {
      setStartError(errorText(e));
    } finally {
      setStarting(false);
    }
  };

  async function handleDelete() {
    setShowDeleteConfirm(false);
    try {
      await instanceApi.remove(instance.instanceCode);
      onChanged?.();
      navigate("/");
    } catch (e) {
      setDeleteError(errorText(e));
    }
  }

  return (
    <div style={{ display: "flex", flexDirection: "column", minHeight: "100%" }}>
      <header style={{ marginBottom: 32, display: "flex", justifyContent: "space-between", alignItems: "center" }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName}
        </h1>
        <button
          onClick={() => setShowConfirm(true)}
          // 启动要解锁并挂载这块加密盘。磁盘分区是在创建实例的那台机器上选定的，
          // 同步到别的机器时并不带过来，所以在没有这块盘的机器上启动不了。
          disabled={starting || !locallyAvailable}
          title={locallyAvailable ? undefined : unavailableReason}
          style={{
            height: 36,
            padding: "0 20px",
            borderRadius: "var(--radius-button)",
            background: startDisabled ? "#CAD5E2" : "var(--color-primary)",
            color: "var(--color-primary-text)",
            border: "none",
            cursor: startDisabled ? "not-allowed" : "pointer",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            display: "flex",
            alignItems: "center",
            gap: 8,
            transition: "background-color 120ms",
          }}
          onMouseEnter={(e) => { if (!startDisabled) e.currentTarget.style.backgroundColor = "var(--color-primary-hover)"; }}
          onMouseLeave={(e) => { if (!startDisabled) e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
          onMouseDown={(e) => { if (!startDisabled) e.currentTarget.style.backgroundColor = "var(--color-primary-pressed)"; }}
          onMouseUp={(e) => { if (!startDisabled) e.currentTarget.style.backgroundColor = "var(--color-primary-hover)"; }}
        >
          <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
            <polygon points="5 3 19 12 5 21 5 3" />
          </svg>
          {starting ? t("instance.starting") : t("instance.start")}
        </button>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16 }}>
        {!locallyAvailable && (
          <div
            style={{
              padding: "12px 16px",
              borderRadius: "var(--radius-card)",
              background: "#FFF7E6",
              border: "1px solid #FFD591",
              color: "#874D00",
              fontSize: "var(--font-body)",
            }}
          >
            {t("instance.startRemote", { reason: unavailableReason })}
          </div>
        )}
        <Card>
          <div style={{ display: "grid", gridTemplateColumns: "1fr 1fr", gap: "24px 32px" }}>
            {/* 1行1列：实例编号，1行2列：名称 */}
            <InfoField label={t("instance.code")} value={instance.instanceCode} />
            <InfoField label={t("instance.name")} value={instance.instanceName} />

            {/* 2行1列：状态，2行2列：磁盘分区 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{t("common.status")}</span>
              <AuthorizedStatusBadge status={instanceStatus(instance)} />
            </div>
            <InfoField label={t(instance.storageMode === "directory" ? "instance.directoryRoot" : "instance.diskPartition")} value={instance.storageMode === "directory" ? instance.directoryPath ?? "" : instance.diskPartition} />

            {/* 3行1列：申请时间，3行2列：授权期限 */}
            <InfoField label={t("instance.appliedAt")} value={instance.createdAtText} />
            <InfoField label={t("instance.expireAt")} value={formatExpireAt(t, instance.expireAt)} />
          </div>
        </Card>

        {startError && (
          <div style={{
            padding: "12px 16px", borderRadius: 8,
            background: "var(--bg-error, #fef2f2)", border: "1px solid var(--border-error, #fecaca)",
            color: "var(--text-error, #b91c1c)", fontSize: "14px",
          }}>
            {t("instance.startFailed", { reason: startError })}
          </div>
        )}

        {watching && (
          <Card>
            <div style={{ display: "flex", alignItems: "center", gap: 12 }}>
              <span style={{
                width: 8, height: 8, borderRadius: "50%",
                background: status?.running ? "#52c41a" : "#d9d9d9",
              }} />
              <span style={{ fontSize: "14px", color: "var(--text-label)" }}>
                {status?.running ? t("instance.isRunning") : t("instance.waitingRunning")}
              </span>
              {status?.mountPoint && (instance.storageMode !== "directory" || status.running) && (
                <span style={{ fontSize: "13px", color: "var(--text-caption)", fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace" }}>
                  {t(instance.storageMode === "directory" ? "instance.directoryActiveAt" : "instance.mountedAt", { path: status.mountPoint })}
                </span>
              )}
            </div>
          </Card>
        )}

        <div style={{
          padding: "24px",
          background: "#E8F0FE",
          borderRadius: 8,
          border: "1px solid var(--color-primary)",
          display: "flex",
          alignItems: "center",
          gap: 12,
        }}>
          <svg width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="var(--color-primary)" strokeWidth="1.5" strokeLinecap="round" strokeLinejoin="round">
            <circle cx="12" cy="12" r="10" />
            <line x1="12" y1="16" x2="12" y2="12" />
            <line x1="12" y1="8" x2="12.01" y2="8" />
          </svg>
          <span style={{ fontSize: "14px", color: "var(--text-label)" }}>
            {t("instance.approvedHint")}
          </span>
        </div>

        {deleteError && (
          <div style={{
            padding: "12px 16px", borderRadius: 8,
            background: "var(--bg-error, #fef2f2)", border: "1px solid var(--border-error, #fecaca)",
            color: "var(--text-error, #b91c1c)", fontSize: "14px",
          }}>
            {t("instance.deleteFailed", { reason: deleteError })}
          </div>
        )}
      </div>

      <div style={{ display: "flex", justifyContent: "center", marginTop: 32 }}>
        <button
          onClick={() => setShowDeleteConfirm(true)}
          style={{
            height: 36,
            padding: "0 24px",
            borderRadius: "var(--radius-button)",
            background: "transparent",
            color: "#EF4444",
            border: "1px solid #EF4444",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            display: "flex",
            alignItems: "center",
            gap: 6,
            transition: "background-color 120ms",
          }}
          onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#fff1f0"; }}
          onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "transparent"; }}
          onMouseDown={(e) => { e.currentTarget.style.backgroundColor = "#ffd8d5"; }}
          onMouseUp={(e) => { e.currentTarget.style.backgroundColor = "#fff1f0"; }}
        >
          <Trash2 size={16} />
          {t("instance.delete")}
        </button>
      </div>

      <ConfirmDialog
        open={showConfirm}
        title={t("instance.startTitle")}
        message={
          <>
            {instance.storageMode === "directory" ? t("instance.directoryStart") : <>
              {t("instance.startConfirmBefore")} <b>{instance.diskPartition}</b>{" "}
              {t("instance.startConfirmMiddle")} <b>{instance.mountPoint}</b>{t("instance.startConfirmAfter")}
            </>}
            <br />
            {t("instance.startConfirm2")}
          </>
        }
        confirmLabel={t("instance.start")}
        pending={starting}
        onConfirm={() => { void handleStart(); }}
        onCancel={() => setShowConfirm(false)}
      />
      <ConfirmDialog
        open={showDeleteConfirm}
        title={t("instance.delete")}
        message={
          <>
            {instance.storageMode === "directory" ? t("instance.directoryDelete") : t("instance.deleteApprovedHint", { disk: instance.diskPartition })}
            <br />
            {t("instance.deleteConfirmShort")}
          </>
        }
        confirmLabel={t("common.delete")}
        danger
        onConfirm={() => { void handleDelete(); }}
        onCancel={() => setShowDeleteConfirm(false)}
      />
    </div>
  );
}

export default function InstanceDetailPage({ instances, session, refreshVersion = 0, onUpdateInstance }: {
  instances: InstanceInfo[];
  /** 当前会话：创建方是本人时，认证名只能从这里取（后端不回填）。 */
  session?: SessionInfo | null;
  refreshVersion?: number;
  /** 实例发生变更后通知外壳重新拉取列表。 */
  onUpdateInstance?: () => void;
}) {
  const t = useT();
  const { instanceCode = "" } = useParams();
  const [instance, setInstance] = useState<InstanceInfo | null>(null);
  const [loadError, setLoadError] = useState("");
  const [creatorName, setCreatorName] = useState("");

  // 详情始终以服务端为准：实例状态会因审核、启动、内核事件而变，外壳里那份列表
  // 缓存只用来在首帧避免空白，随后立刻用真实详情覆盖。
  //
  // 外壳每 15s 轮询一次列表（App.tsx），下面的 effect 随之重拉详情——审核通过后
  // 页面就是这样从"待审核"自己切到"已授权"的。既然会周期性地跑，网络抖动这类
  // 失败就不能整页换成错误态：已有这个实例的内容时先留着，下一轮自然恢复。只有
  // code=5（本地已查不到，实例被删了）或首帧就失败，才是确定的结论。
  const instanceRef = useRef<InstanceInfo | null>(null);
  instanceRef.current = instance;
  const reload = useCallback(() => {
    instanceApi.detail(instanceCode)
      .then((d) => {
        setLoadError("");
        setInstance(d);
      })
      .catch((e: ApiError) => {
        if (e.code !== 5 && instanceRef.current?.instanceCode === instanceCode) return;
        setInstance(null);
        setLoadError(e.message || t("instance.notFound"));
      });
  }, [instanceCode]);

  // 换了实例才清错误：若在每轮重拉前都清，已被删除的实例会每 15s 闪一下加载态。
  useEffect(() => { setLoadError(""); }, [instanceCode]);

  useEffect(() => {
    const localInstance = instances.find(i => i.instanceCode === instanceCode);
    if (localInstance) setInstance(localInstance);
    reload();
  }, [instanceCode, instances, refreshVersion, reload]);

  // 把创建者的 auth_user_id 换成用户认证名。先给一个同步值（本人 / 已缓存过的），
  // 问不到再落回 id，与 dv instance show 的「创建者」一列同口径。
  const creatorUserId = instance?.creatorUserId ?? "";
  useEffect(() => {
    const source = { session: session ?? null };
    setCreatorName(userNameOr(creatorUserId, source));
    if (!creatorUserId) return;
    let cancelled = false;
    warmUserNames([creatorUserId], source).then(() => {
      if (!cancelled) setCreatorName(userNameOr(creatorUserId, source));
    });
    return () => { cancelled = true; };
  }, [creatorUserId, session]);

  const handleChanged = useCallback(() => {
    reload();
    onUpdateInstance?.();
  }, [reload, onUpdateInstance]);

  if (loadError) return <EmptyState text={loadError} />;

  if (!instance) return <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)" }}>{t("common.loading")}</div>;

  // 按**数值状态码**分发，不再 switch 网关下发的中文 statusText——那串在英文
  // 界面下一条也匹配不上，整页会集体落到 default。instanceStatus() 已经把
  // "创建失败优先于状态码"的判定算进去了（见 utils/status.ts）。
  const status = instanceStatus(instance);
  if (instance.storageMode === "unknown") return <EmptyState text={t("status.unknown", { code: -1 })} />;
  const content = (() => { switch (status.key) {
    case "pending":
      return <PendingPage instance={instance} onDeleted={onUpdateInstance} />;
    case "running":
      return <RunningPage instance={instance} refreshVersion={refreshVersion} onChanged={handleChanged} />;
    // 终态三兄弟共用只读详情页：EndedPage 直接展示状态徽标，不写死文案。
    // 后端的实例状态是 0-6，4/5/6 分别是已结束/已暂停/已过期——5 是欠费停服
    // （BillingScheduleTask 的 arrearsEnforceJob 把运行中压过来的），6 是授权到期。
    // 三个都必须显式列出，漏一个就会落到 default 上。
    case "ended":
    case "paused":
    case "expired":
      return <EndedPage instance={instance} onDeleted={onUpdateInstance} />;
    case "rejected":
      return <RejectedPage instance={instance} creatorName={creatorName} />;
    case "approved":
      return <AuthorizedPage instance={instance} onChanged={handleChanged} />;
    case "createFailed":
      return (
        <CreateFailedPage
          instance={instance}
          onDeleted={onUpdateInstance}
        />
      );
    default:
      // 兜底不再走 PendingPage：把未知状态显示成"待审核"正是创建失败被误标的那个
      // 老问题。宁可明确说不认识，也不要糊一个看起来正常的状态。
      return <EmptyState text={t("instance.unknownStatus", { code: status.code })} />;
  } })();
  return <>
    {instance.storageMode === "directory" && <Card>
      <h3>{t("instance.directoryRoot")}: {instance.directoryPath || "-"}</h3>
      <p>{t("instance.directoryWarning")}</p>
      <p>{t(instance.directoryAvailable && instance.accessActive ? "instance.directoryActive" : "instance.directoryInactive")}</p>
    </Card>}
    {content}
  </>;
}
