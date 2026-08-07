import { useCallback, useEffect, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";
import { Upload, ExternalLink, Download, Trash2 } from "lucide-react";

import {
  ApiError, auditApi, EVENT_TYPE_TEXT, instanceApi, isInstanceLocallyAvailable, jobApi,
  type InstanceInfo, type SessionInfo,
} from "../api/client";
import { userNameOr, warmUserNames } from "../api/userNames";
import { useInstanceStatus, useKernelEvents } from "../api/instanceStatus";
import { jobPercent, useJobStream } from "../api/jobs";
import { errorText } from "../api/useAsyncAction";
import { formatBytes } from "../utils/format";
import { ServerFilePicker } from "../components/FilePicker";
import {
  Button, Card, ConfirmDialog, DIALOG_STATUS_COLORS, EmptyState, GridTable, Modal, ProgressBar, Toast,
} from "../components/ui";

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
function formatExpireAt(expireAt?: number): string {
  if (!expireAt) return "永久";
  const shifted = new Date(expireAt + 8 * 3600 * 1000);
  const pad = (n: number) => String(n).padStart(2, "0");
  return `${shifted.getUTCFullYear()}-${pad(shifted.getUTCMonth() + 1)}-${pad(shifted.getUTCDate())} ` +
    `${pad(shifted.getUTCHours())}:${pad(shifted.getUTCMinutes())}:${pad(shifted.getUTCSeconds())} (UTC+8)`;
}

/** 距授权到期的剩余天数文案。0 = 永久。 */
function remainingDaysText(expireAt?: number): string {
  if (!expireAt) return "永久";
  const days = Math.ceil((expireAt - Date.now()) / (24 * 3600 * 1000));
  return days <= 0 ? "已到期" : `${days} 天`;
}


function StatusBadge({ status }: { status: string }) {
  const c = DIALOG_STATUS_COLORS[status] || DIALOG_STATUS_COLORS["已关闭"];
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
      {status}
    </span>
  );
}

function RunningStatusBadge({ status }: { status: string }) {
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
      {status}
    </span>
  );
}

function PendingStatusBadge({ status }: { status: string }) {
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
      {status}
    </span>
  );
}

function EndedStatusBadge({ status }: { status: string }) {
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
      {status}
    </span>
  );
}

function RejectedStatusBadge({ status }: { status: string }) {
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
      {status}
    </span>
  );
}

function AuthorizedStatusBadge({ status }: { status: string }) {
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
      {status}
    </span>
  );
}

function PendingPage({ instance, onDeleted }: { instance: InstanceInfo; onDeleted?: () => void }) {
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

      <div style={{ display: "flex", flexDirection: "column", gap: 12 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            {/* 1行1列：实例编号，1行2列：名称 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>实例编号</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceCode}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>名称</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName}
              </span>
            </div>

            {/* 2行1列：状态，2行2列：磁盘分区 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              {/* 用后端下发的文案，不写死："待审核"曾经把创建失败的实例也罩了进来。 */}
              <PendingStatusBadge status={instance.statusText} />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>磁盘分区</span>
              <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer", textDecoration: "underline" }}>
                {instance.diskPartition}
              </span>
            </div>

            {/* 3行1列：申请时间，3行2列：授权期限 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>申请时间</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.createdAtText}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>授权期限</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {formatExpireAt(instance.expireAt)}
              </span>
            </div>
          </div>
        </Card>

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
            删除安全域实例
          </button>
        </div>
      </div>

      <ConfirmDialog
        open={showDeleteConfirm}
        title="删除安全域实例"
        message="确定要删除该安全域实例吗？此操作不可恢复。"
        confirmLabel="删除"
        danger
        onConfirm={() => { void handleDelete(); }}
        onCancel={() => setShowDeleteConfirm(false)}
      />
    </>
  );
}

/**
 * 运行中的实例：导入 / 导出 / 白名单 / 删除，对应
 * `dv instance import|export|add-whitelist|remove-whitelist|delete`。
 *
 * 文件路径一律是**守护进程所在主机**上的绝对路径，经服务端文件选择器取得。
 */
function RunningPage({ instance, onChanged }: { instance: InstanceInfo; onChanged?: () => void }) {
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
    { id: string; fileCode: string; fileName: string; size: string; status: string; time: string }[]
  >([]);
  const [exportError, setExportError] = useState("");
  const [showExportFileModal, setShowExportFileModal] = useState(false);
  const [exportPath, setExportPath] = useState("");
  const [showExportPicker, setShowExportPicker] = useState(false);
  const [exportSubmitting, setExportSubmitting] = useState(false);

  // ---- 白名单 ----
  const [whitelistApplications, setWhitelistApplications] = useState<
    {
      applyCode: string; fileCode: string; appName: string; path: string; status: string; time: string;
      applicant: string; expiry: string;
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
  const [pendingRemoveCode, setPendingRemoveCode] = useState<string | null>(null);
  const [showDeleteConfirm, setShowDeleteConfirm] = useState(false);

  const mountPath = `/mnt/${instance.instanceCode}`;

  // 数据卷在不在这台机器上。同一账号在多台机器登录时，别的机器上创建的实例也会
  // 同步到本机，但这里既没有那块盘也挂不上——导入/导出/白名单/删除全都做不了，
  // 尤其删除会先删掉后端记录再"尽力而为"地格式化，在没有盘的机器上执行等于把
  // 另一台机器上的加密数据变成孤儿。与 statusText 正交，所以判在页面内部而不是
  // 再加一个状态分支。
  const locallyAvailable = isInstanceLocallyAvailable(instance);
  const unavailableReason = instance.localityReason || "该实例的数据盘不在本机";

  // 实时运行态与内核拦截事件，对应 dv instance monitor / dv events --domain。
  const liveStatus = useInstanceStatus(instance.instanceCode);
  const kernelEvents = useKernelEvents(instance.domainId || null, 20);

  /**
   * 应用白名单表格：申请编号/状态/申请时间只有审核记录（auditApi.list("whitelist")）
   * 才有，路径只有已批准列表 applyFiles 才有——两边字段互补，各取所长后按 fileCode
   * 拼在一起。待审核/已拒绝的申请在 applyFiles 里没有对应项，路径显示"-"。
   */
  function loadWhitelistApplications() {
    auditApi.list("whitelist", instance.domainCode)
      .then((r) => {
        const pathByFileCode = new Map(
          (instance.applyFiles ?? []).map((f) => [f.fileCode, f.filePath]),
        );
        setWhitelistApplications(
          r.audits
            .filter((a) => a.instanceCode === instance.instanceCode)
            .map((a) => ({
              applyCode: a.applyCode,
              fileCode: a.fileCode,
              appName: a.fileName,
              path: pathByFileCode.get(a.fileCode) ?? "-",
              status: a.statusText,
              time: a.createdAtText,
              applicant: a.applicantUserId,
              expiry: a.expireAtText || "永久",
            }))
        );
        setWhitelistError("");
      })
      .catch((e: ApiError) => setWhitelistError(e.message));
  }
  useEffect(loadWhitelistApplications, [instance.instanceCode, instance.domainCode]);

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
    setWhitelistError("");
    try {
      // expireDate 留空 = 永久（与 dv instance add-whitelist 一致）。
      await instanceApi.addWhitelist(
        instance.instanceCode,
        whitelistPath.trim(),
        whitelistExpire.trim() || undefined,
      );
      setShowWhitelistModal(false);
      setWhitelistPath("");
      setWhitelistExpire("");
      notify("白名单申请已提交，等待安全域创建者审核", "success");
      onChanged?.();
      loadWhitelistApplications();
    } catch (e) {
      setWhitelistError(errorText(e));
    } finally {
      setWhitelistSubmitting(false);
    }
  }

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
              status: a.statusText,
              time: a.createdAtText,
            }))
        );
        setExportError("");
      })
      .catch((e: ApiError) => setExportError(e.message));
  }
  useEffect(loadExportApplications, [instance.instanceCode, instance.domainCode]);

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

  // 导入完成：刷新实例详情，并把结果告诉用户。原先这里是伪造一条记录塞进**导出申请**
  // 列表（且 size 存的是文件扩展名）——列表错了，数据也是编的。
  useEffect(() => {
    if (!importJob.done) return;
    if (importJob.ok) {
      setShowImportModal(false);
      setImportPath("");
      setImportJobId(null);
      notify("文件已导入实例", "success");
      onChanged?.();
    }
  }, [importJob.done, importJob.ok, onChanged]);

  async function handleSubmitExport() {
    if (!exportPath.trim() || exportSubmitting) return;
    setExportSubmitting(true);
    setToast({ text: "", kind: "error" });
    try {
      await instanceApi.exportFile(instance.instanceCode, exportPath.trim());
      setShowExportFileModal(false);
      setExportPath("");
      notify("导出申请已提交，等待安全域创建者审核", "success");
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
    <div style={{ display: "flex", flexDirection: "column", minHeight: "calc(100vh - 64px)" }}>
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
          导入文件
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
            {unavailableReason}。本页仅供查看，导入/导出/白名单/删除均需在持有该数据盘的机器上操作。
          </div>
        )}
        <Card>
          <div style={{ display: "grid", gridTemplateColumns: "1fr 1fr", gap: "24px 32px" }}>
            {/* 1行1列：实例编号，1行2列：名称 */}
            <InfoField label="实例编号" value={instance.instanceCode} />
            <InfoField label="名称" value={instance.instanceName} />

            {/* 2行1列：状态，2行2列：磁盘分区 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <RunningStatusBadge status={instance.statusText} />
            </div>
            <InfoField label="磁盘分区" value={instance.diskPartition} />

            {/* 3行1列：挂载路径，3行2列：创建时间 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>挂载路径</span>
              {locallyAvailable ? (
                <span style={{ fontSize: "16px", color: "var(--color-primary)", display: "flex", alignItems: "center", gap: 4, fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace" }}>
                  {mountPath}
                  <ExternalLink size={14} />
                </span>
              ) : (
                // 盘不在本机，本机上并不存在这个路径——照着 /mnt/<编号> 显示只会
                // 让用户去 cd 一个空目录。
                <span style={{ fontSize: "16px", color: "var(--text-caption)" }}>不适用（数据盘不在本机）</span>
              )}
            </div>
            <InfoField label="创建时间" value={instance.createdAtText} />

            {/* 4行1列：授权期限，4行2列：剩余运行时长 */}
            <InfoField label="授权期限" value={formatExpireAt(instance.expireAt)} />
            <InfoField label="剩余运行时长" value={remainingDaysText(instance.expireAt)} />
          </div>
        </Card>

        {/* 应用白名单：申请编号/状态/申请时间取自审核记录，路径取自已批准列表 applyFiles */}
        <Card>
          <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>
              应用白名单
            </h3>
            <button
              onClick={() => { setWhitelistPath(""); setWhitelistExpire(""); setShowWhitelistModal(true); }}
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
              添加白名单
            </button>
          </div>
          {whitelistApplications.length === 0 ? (
            <EmptyState text="暂无应用白名单申请" />
          ) : (
            <GridTable
              rowKey={(item) => `${item.applyCode}-${item.fileCode}`}
              rows={whitelistApplications}
              columns={[
                { key: "applyCode", title: "申请编号", value: (item) => item.applyCode || "-" },
                { key: "appName", title: "应用名称", width: "220px", value: (item) => item.appName || "-" },
                { key: "path", title: "路径", width: "320px", value: (item) => item.path || "-" },
                { key: "status", title: "状态", render: (item) => <StatusBadge status={item.status} /> },
                { key: "time", title: "申请时间", value: (item) => item.time || "-" },
                {
                  key: "action", title: "操作", align: "right", render: (item) => (
                    item.status === "已授权" ? (
                      <span
                        onClick={() => setPendingRemoveCode(item.fileCode)}
                        style={{ color: "#EF4444", cursor: "pointer", fontSize: "14px", transition: "color 120ms" }}
                        onMouseEnter={(e) => { e.currentTarget.style.color = "#c0322c"; e.currentTarget.style.textDecoration = "underline"; }}
                        onMouseLeave={(e) => { e.currentTarget.style.color = "#EF4444"; e.currentTarget.style.textDecoration = "none"; }}
                      >移除</span>
                    ) : <span style={{ color: "var(--text-caption)", fontSize: "14px" }}>-</span>
                  ),
                },
              ]}
            />
          )}
          {whitelistError && (
            <div style={{ marginTop: 8, fontSize: "var(--font-body)", color: "#EF4444" }}>{whitelistError}</div>
          )}
        </Card>

        <Card>
          <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>
              文件导出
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
              导出文件
            </button>
          </div>
          {exportApplications.length === 0 ? (
            <EmptyState text="暂无文件导出申请" />
          ) : (
            <GridTable
              rowKey={(item) => `${item.id}-${item.fileCode}`}
              rows={exportApplications}
              columns={[
                { key: "id", title: "申请编号", value: (item) => item.id || "-" },
                { key: "fileCode", title: "文件编号", value: (item) => item.fileCode || "-" },
                { key: "fileName", title: "文件名称", width: "320px", value: (item) => item.fileName || "-" },
                { key: "size", title: "文件大小", value: (item) => item.size || "-" },
                { key: "status", title: "状态", render: (item) => <StatusBadge status={item.status} /> },
                { key: "time", title: "申请时间", value: (item) => item.time || "-" },
              ]}
            />
          )}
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
              实时运行态
            </span>
            <span style={{ fontSize: "13px", color: "var(--text-label)" }}>
              {liveStatus ? (liveStatus.running ? "运行中" : "已停止") : "连接中…"}
            </span>
            {liveStatus?.mountPoint && (
              <span style={{ fontSize: "12px", color: "var(--text-caption)", fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace" }}>
                {liveStatus.mountPoint}
              </span>
            )}
          </div>

          <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", marginBottom: 8 }}>
            最近的内核拦截事件（{kernelEvents.length}）
          </div>
          {kernelEvents.length === 0 ? (
            <div style={{ padding: "20px 0", textAlign: "center", color: "var(--text-caption)", fontSize: "13px" }}>
              暂无拦截事件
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
                    {EVENT_TYPE_TEXT[event.type] ?? `类型 ${event.type}`}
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
          disabled={!locallyAvailable}
          title={locallyAvailable ? undefined : unavailableReason}
          style={{
            height: 36,
            padding: "0 24px",
            borderRadius: "var(--radius-button)",
            background: "transparent",
            color: locallyAvailable ? "#EF4444" : "var(--text-caption)",
            border: `1px solid ${locallyAvailable ? "#EF4444" : "var(--border)"}`,
            cursor: locallyAvailable ? "pointer" : "not-allowed",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            display: "flex",
            alignItems: "center",
            gap: 6,
            transition: "background-color 120ms",
          }}
          onMouseEnter={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "#fff1f0"; }}
          onMouseLeave={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "transparent"; }}
          onMouseDown={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "#ffd8d5"; }}
          onMouseUp={(e) => { if (locallyAvailable) e.currentTarget.style.backgroundColor = "#fff1f0"; }}
        >
          <Trash2 size={16} />
          删除安全域实例
        </button>
      </div>

      {/* 导入文件（dv instance import）：.sealed 会用安全域私钥解密后写入挂载目录 */}
      <Modal
        open={showImportModal}
        title="导入文件到实例"
        width={560}
        onClose={importing ? undefined : () => { setShowImportModal(false); setImportPath(""); setImportJobId(null); }}
        footer={
          <>
            <Button
              disabled={importing}
              onClick={() => { setShowImportModal(false); setImportPath(""); setImportJobId(null); }}
            >取消</Button>
            <Button variant="primary" disabled={!importPath || importing} onClick={() => { void handleStartImport(); }}>
              {importing ? "导入中…" : "导入"}
            </Button>
          </>
        }
      >
        <div style={{ fontSize: "14px", color: "var(--text-label)", marginBottom: 12 }}>
          <span style={{ color: "#ff4d4f" }}>*</span> 选择文件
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
              {importPath || "未选择文件"}
            </span>
          </div>
          <Button disabled={importing} onClick={() => setShowImportPicker(true)}>浏览</Button>
        </div>

        <div style={{ marginTop: 12, fontSize: "12px", color: "var(--text-caption)", lineHeight: 1.6 }}>
          <code>.sealed</code> 文件会用安全域私钥自动解密后写入 <code>{mountPath}</code>。
        </div>

        {importing && (
          <div style={{ marginTop: 24 }}>
            <ProgressBar value={jobPercent(importJob)} label="导入进度" />
            <div style={{ marginTop: 12, textAlign: "center", fontSize: "13px", color: "#8c8c8c" }}>
              {importJob.total
                ? `${formatBytes(importJob.processed)} / ${formatBytes(importJob.total)}`
                : "正在导入，请稍候…"}
            </div>
          </div>
        )}

        {importJob.done && !importJob.ok && (
          <div style={{
            marginTop: 16, padding: "10px 12px", borderRadius: 4,
            background: "var(--bg-error, #fef2f2)", color: "var(--text-error, #b91c1c)", fontSize: "13px",
          }}>
            导入失败：{importJob.message || "未知错误"}
          </div>
        )}
      </Modal>

      {/* 导出申请（dv instance export）。
          刻意不提供「导出原因」输入框：ExportRequest 里没有该字段，
          dv instance export --reason 也在校验后被丢弃——一个内容会被静默丢掉的
          输入框，正是本次要消灭的那类问题。 */}
      <Modal
        open={showExportFileModal}
        title="申请导出文件"
        width={560}
        onClose={() => setShowExportFileModal(false)}
        footer={
          <>
            <Button onClick={() => setShowExportFileModal(false)}>取消</Button>
            <Button variant="primary" disabled={!exportPath.trim() || exportSubmitting} onClick={() => { void handleSubmitExport(); }}>
              {exportSubmitting ? "提交中…" : "提交申请"}
            </Button>
          </>
        }
      >
        <div style={{ fontSize: "14px", color: "var(--text-label)", marginBottom: 12 }}>
          <span style={{ color: "#ff4d4f" }}>*</span> 待导出文件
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
              {exportPath || "未选择文件"}
            </span>
          </div>
          <Button onClick={() => setShowExportPicker(true)}>浏览</Button>
        </div>
        <div style={{ marginTop: 12, fontSize: "12px", color: "var(--text-caption)", lineHeight: 1.6 }}>
          文件须位于实例挂载目录 <code>{mountPath}</code> 内。提交后需安全域创建者审核；
          导出申请没有期限，审核通过后永久有效。
        </div>
      </Modal>

      {/* 添加白名单（dv instance add-whitelist） */}
      <Modal
        open={showWhitelistModal}
        title="添加应用白名单"
        width={560}
        onClose={() => setShowWhitelistModal(false)}
        footer={
          <>
            <Button onClick={() => setShowWhitelistModal(false)}>取消</Button>
            <Button variant="primary" disabled={!whitelistPath.trim() || whitelistSubmitting} onClick={() => { void handleAddWhitelist(); }}>
              {whitelistSubmitting ? "提交中…" : "提交申请"}
            </Button>
          </>
        }
      >
        <div style={{ fontSize: "14px", color: "var(--text-label)", marginBottom: 12 }}>
          <span style={{ color: "#ff4d4f" }}>*</span> 主程序路径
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
              {whitelistPath || "未选择程序"}
            </span>
          </div>
          <Button onClick={() => setShowWhitelistPicker(true)}>浏览</Button>
        </div>

        <div style={{ fontSize: "14px", color: "var(--text-label)", margin: "20px 0 12px" }}>
          授权期限<span style={{ fontSize: "13px", color: "#8c8c8c", marginLeft: 4 }}>（可选，留空为永久）</span>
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
          系统会自动解析该程序的动态库依赖一并提交。提交后需安全域创建者审核。
        </div>
      </Modal>

      <Modal
        open={showWhitelistDetailModal && selectedWhitelistDetail !== null}
        title="应用白名单申请详情"
        width={620}
        onClose={() => {
          setShowWhitelistDetailModal(false);
          setSelectedWhitelistDetail(null);
        }}
        footer={
          <Button onClick={() => {
            setShowWhitelistDetailModal(false);
            setSelectedWhitelistDetail(null);
          }}>关闭</Button>
        }
      >
        {selectedWhitelistDetail && (
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "18px 24px",
          }}>
            <InfoField label="申请编号" value={selectedWhitelistDetail.applyCode} />
            <InfoField label="申请人" value={selectedWhitelistDetail.applicant} />
            <InfoField label="应用名称" value={selectedWhitelistDetail.appName} />
            <InfoField label="文件编号" value={selectedWhitelistDetail.fileCode} />
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <StatusBadge status={selectedWhitelistDetail.status} />
            </div>
            <InfoField label="申请时间" value={selectedWhitelistDetail.time} />
            <InfoField label="授权期限" value={selectedWhitelistDetail.expiry} />
            <div style={{ display: "flex", flexDirection: "column", gap: 4, gridColumn: "1 / -1" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>路径</span>
              <span style={{
                fontSize: "16px",
                color: "var(--text-label)",
                fontWeight: 500,
                wordBreak: "break-all",
              }}>
                {selectedWhitelistDetail.path || "-"}
              </span>
            </div>
          </div>
        )}
      </Modal>

      <ServerFilePicker
        open={showImportPicker}
        mode="file"
        title="选择要导入的文件"
        filter=".sealed"
        confirmLabel="选择"
        onPick={setImportPath}
        onClose={() => setShowImportPicker(false)}
      />
      <ServerFilePicker
        open={showExportPicker}
        mode="file"
        title="选择要导出的文件"
        initialPath={mountPath}
        onPick={setExportPath}
        onClose={() => setShowExportPicker(false)}
      />
      <ServerFilePicker
        open={showWhitelistPicker}
        mode="file"
        title="选择白名单主程序"
        initialPath="/usr/bin"
        confirmLabel="添加"
        onPick={setWhitelistPath}
        onClose={() => setShowWhitelistPicker(false)}
      />

      <ConfirmDialog
        open={pendingRemoveCode !== null}
        title="移除白名单"
        message="移除后该程序将无法再访问实例中的数据，同时会同步移除内核白名单。确定移除吗？"
        confirmLabel="移除"
        danger
        onConfirm={() => { void handleRemoveWhitelist(pendingRemoveCode!); }}
        onCancel={() => setPendingRemoveCode(null)}
      />
      <ConfirmDialog
        open={showDeleteConfirm}
        title="删除安全域实例"
        message={
          <>
            删除将卸载并<b>格式化加密盘 {instance.diskPartition}</b>，实例中的数据不可恢复。
            <br />
            确定删除该实例吗？
          </>
        }
        confirmLabel="删除"
        danger
        onConfirm={() => { void handleDeleteInstance(); }}
        onCancel={() => setShowDeleteConfirm(false)}
      />
      <Toast message={toast.text} kind={toast.kind} onClose={() => setToast({ text: "", kind: "error" })} />
    </div>
  );
}
function EndedPage({ instance, creatorName }: { instance: InstanceInfo; creatorName: string }) {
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
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>实例编号</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceCode}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>名称</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <EndedStatusBadge status="已结束" />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>路径</span>
              <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer", display: "flex", alignItems: "center", gap: 4 }}>
                {instance.diskPartition}
                <ExternalLink size={14} />
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域创建方</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {creatorName}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>创建时间</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.createdAtText}
              </span>
            </div>
            {/* 实例记录里没有"结束时间"字段（proto 的 InstanceInfo 只有 created_at
                与 expire_at），故此处展示授权期限，而不是编一个结束时刻。 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>授权期限</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {formatExpireAt(instance.expireAt)}
              </span>
            </div>
          </div>
        </Card>

        <div style={{
          padding: "16px 24px",
          background: "#f5f7fa",
          borderRadius: "var(--radius-button)",
          border: "1px solid #e8e8e8",
          display: "flex",
          alignItems: "center",
          gap: 12,
        }}>
          <div style={{
            width: 28,
            height: 28,
            borderRadius: "50%",
            border: "1.5px solid #909090",
            color: "#909090",
            fontSize: "14px",
            fontWeight: 600,
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            flexShrink: 0,
          }}>
            !
          </div>
          <span style={{ fontSize: "var(--font-body)", color: "#666666" }}>
            此安全域实例已到期结束，相关数据已被清理。
          </span>
        </div>
      </div>
    </>
  );
}

function RejectedPage({ instance, creatorName }: { instance: InstanceInfo; creatorName: string }) {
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
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>实例编号</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceCode}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>名称</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <RejectedStatusBadge status="已拒绝" />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>路径</span>
              <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer", display: "flex", alignItems: "center", gap: 4 }}>
                {instance.diskPartition}
                <ExternalLink size={14} />
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域创建方</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {creatorName}
              </span>
            </div>
            <div></div>
            {/* 同上：没有"拒绝时间"字段，展示申请时间。 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>申请时间</span>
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
          <div style={{ fontSize: "17px", color: "#DC2626" }}>申请被拒绝</div>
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
            重新申请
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
            <InfoField label="实例编号" value={instance.instanceCode} />
            <InfoField label="名称" value={instance.instanceName} />

            {/* 2行1列：状态，2行2列：磁盘分区 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <RejectedStatusBadge status={instance.statusText} />
            </div>
            <InfoField label="磁盘分区" value={instance.diskPartition} />

            {/* 3行1列：创建时间，3行2列：授权期限 */}
            <InfoField label="创建时间" value={instance.createdAtText} />
            <InfoField label="授权期限" value={formatExpireAt(instance.expireAt)} />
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
          <div style={{ fontSize: "17px", color: "#DC2626" }}>实例创建失败</div>
          <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", textAlign: "center" }}>
            这条记录只存在于本机，未同步到服务端，无法审核或启动。删除后可重新创建。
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
            删除
          </Button>
          <Button variant="secondary" onClick={() => navigate(`/domains/${instance.domainCode}/instances/create`)}>
            重新创建
          </Button>
        </div>
      </div>

      <ConfirmDialog
        open={showDeleteConfirm}
        title="删除安全域实例"
        message={
          <>
            该实例未同步到服务端，删除只会清理本机记录，不影响磁盘 {instance.diskPartition} 上的数据。
            <br />
            确定删除吗？
          </>
        }
        confirmLabel="删除"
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
  const unavailableReason = instance.localityReason || "该实例的数据盘不在本机";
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
    <div style={{ display: "flex", flexDirection: "column", minHeight: "calc(100vh - 64px)" }}>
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
          {starting ? "启动中…" : "启动实例"}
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
            {unavailableReason}。请在持有该数据盘的机器上启动本实例。
          </div>
        )}
        <Card>
          <div style={{ display: "grid", gridTemplateColumns: "1fr 1fr", gap: "24px 32px" }}>
            {/* 1行1列：实例编号，1行2列：名称 */}
            <InfoField label="实例编号" value={instance.instanceCode} />
            <InfoField label="名称" value={instance.instanceName} />

            {/* 2行1列：状态，2行2列：磁盘分区 */}
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <AuthorizedStatusBadge status={instance.statusText} />
            </div>
            <InfoField label="磁盘分区" value={instance.diskPartition} />

            {/* 3行1列：申请时间，3行2列：授权期限 */}
            <InfoField label="申请时间" value={instance.createdAtText} />
            <InfoField label="授权期限" value={formatExpireAt(instance.expireAt)} />
          </div>
        </Card>

        {startError && (
          <div style={{
            padding: "12px 16px", borderRadius: 8,
            background: "var(--bg-error, #fef2f2)", border: "1px solid var(--border-error, #fecaca)",
            color: "var(--text-error, #b91c1c)", fontSize: "14px",
          }}>
            启动失败：{startError}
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
                {status?.running ? "实例已运行" : "等待实例进入运行状态…"}
              </span>
              {status?.mountPoint && (
                <span style={{ fontSize: "13px", color: "var(--text-caption)", fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace" }}>
                  挂载于 {status.mountPoint}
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
            此安全域实例化申请已被授权通过，点击「启动实例」即可解锁加密盘并挂载使用。
          </span>
        </div>

        {deleteError && (
          <div style={{
            padding: "12px 16px", borderRadius: 8,
            background: "var(--bg-error, #fef2f2)", border: "1px solid var(--border-error, #fecaca)",
            color: "var(--text-error, #b91c1c)", fontSize: "14px",
          }}>
            删除失败：{deleteError}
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
          删除安全域实例
        </button>
      </div>

      <ConfirmDialog
        open={showConfirm}
        title="启动安全域实例"
        message={
          <>
            启动将解锁磁盘分区 <b>{instance.diskPartition}</b> 并挂载到{" "}
            <b>/mnt/{instance.instanceCode}</b>。
            <br />
            确定要启动该实例吗？
          </>
        }
        confirmLabel="启动"
        pending={starting}
        onConfirm={() => { void handleStart(); }}
        onCancel={() => setShowConfirm(false)}
      />
      <ConfirmDialog
        open={showDeleteConfirm}
        title="删除安全域实例"
        message={
          <>
            该实例尚未启动，加密盘还未初始化，删除不会影响磁盘 {instance.diskPartition} 上的数据。
            <br />
            确定删除吗？
          </>
        }
        confirmLabel="删除"
        danger
        onConfirm={() => { void handleDelete(); }}
        onCancel={() => setShowDeleteConfirm(false)}
      />
    </div>
  );
}

export default function InstanceDetailPage({ instances, session, onUpdateInstance }: {
  instances: InstanceInfo[];
  /** 当前会话：创建方是本人时，认证名只能从这里取（后端不回填）。 */
  session?: SessionInfo | null;
  /** 实例发生变更后通知外壳重新拉取列表。 */
  onUpdateInstance?: () => void;
}) {
  const { instanceCode = "" } = useParams();
  const [instance, setInstance] = useState<InstanceInfo | null>(null);
  const [loadError, setLoadError] = useState("");
  const [creatorName, setCreatorName] = useState("");

  // 详情始终以服务端为准：实例状态会因审核、启动、内核事件而变，外壳里那份列表
  // 缓存只用来在首帧避免空白，随后立刻用真实详情覆盖。
  const reload = useCallback(() => {
    setLoadError("");
    instanceApi.detail(instanceCode)
      .then(setInstance)
      .catch((e: ApiError) => {
        setInstance(null);
        setLoadError(e.message || "未找到该实例");
      });
  }, [instanceCode]);

  useEffect(() => {
    const localInstance = instances.find(i => i.instanceCode === instanceCode);
    if (localInstance) setInstance(localInstance);
    reload();
  }, [instanceCode, instances, reload]);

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

  if (!instance) return <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)" }}>加载中…</div>;

  switch (instance.statusText) {
    case "待审核":
      return <PendingPage instance={instance} onDeleted={onUpdateInstance} />;
    case "运行中":
      return <RunningPage instance={instance} onChanged={handleChanged} />;
    case "已结束":
      return <EndedPage instance={instance} creatorName={creatorName} />;
    case "已拒绝":
      return <RejectedPage instance={instance} creatorName={creatorName} />;
    case "已授权":
      return <AuthorizedPage instance={instance} onChanged={handleChanged} />;
    case "创建失败":
      return (
        <CreateFailedPage
          instance={instance}
          onDeleted={onUpdateInstance}
        />
      );
    default:
      // 兜底不再走 PendingPage：把未知状态显示成"待审核"正是创建失败被误标的那个
      // 老问题。宁可明确说不认识，也不要糊一个看起来正常的状态。
      return <EmptyState text={`未知的实例状态：${instance.statusText}`} />;
  }
}
