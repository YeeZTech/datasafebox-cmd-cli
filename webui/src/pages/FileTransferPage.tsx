import { useCallback, useEffect, useRef, useState } from "react";

import {
  instanceApi,
  jobApi,
  recordApi,
  transferApi,
  TRANSFER_DIRECTION,
  type InstanceInfo,
  type TransferRecord,
} from "../api/client";
import { jobPercent, useJobStream, useTransferStream } from "../api/jobs";
import { errorText } from "../api/useAsyncAction";
import { ServerFilePicker } from "../components/FilePicker";
import { Button, Card, ConfirmDialog, EmptyState, Modal, ProgressBar, Toast } from "../components/ui";
import { useT } from "../i18n";
import { formatBytes } from "../utils/format";
import { instanceStatus, stageKey, transferDirectionKey, transferStatusKey } from "../utils/status";

// 文件传输（发送 + 取件）+ 传输记录。
//
// 与控制台的「发送到命令行客户端」同一条链路：守护进程向信令服务申请 6 位取件码，
// 对方凭码取件，文件内容走 WebRTC DataChannel 点对点直传、不经过服务器。取件码
// 1 小时有效且仅可使用一次。
//
// 取件这一侧有两个入口，区别只在**由谁落盘**：命令行的 `dv transfer recv` 在 dv
// 自己的进程内直连，文件属调用用户；本页这条由守护进程代收，文件属 root。Web 端
// 没有第三条路——浏览器自己做 WebRTC 会把文件收到浏览器所在的机器上，而不是安全柜
// 主机，收完没法导入本机实例。
//
// 后台传输：传输归守护进程所有，关掉页面、刷新、甚至网关重启都不会中断它。进来时
// 先拉一次"进行中的传输"，把还在跑的任务重新接上——这正是"文件后台传输"的意义。
// 中止只能点「取消传输」。

/** 页面上一张卡片对应的传输。发送与取件共用，靠 direction 分叉。 */
interface ActiveTask {
  transferId: string;
  direction: number;
  /** 发送：待发文件的绝对路径。取件：落盘目录（真正的落盘路径要等 done 帧）。 */
  filePath: string;
  /** 取件：用户输入的取件码，在守护进程回帧之前先顶上，免得码位空着。 */
  roomCode?: string;
}

const kOutputDirKey = "dv.transfer.outputDir";
const kImportIntentPrefix = "dv.transfer.import.";

// 取件的两个"下次还想要"：上次的保存目录，以及"收完导入哪个实例"的意向。
//
// 后者存起来是因为传输可能跑上几分钟，中途刷新页面时卡片会由 /api/transfers/active
// 重建——那份快照里没有这个纯前端的意向，不落盘的话用户会遇到"我明明选了导入、
// 收完却什么也没发生"。隐私模式/禁用存储时访问会抛异常，一律吞掉：这两样东西都
// 只是顺手，丢了不影响传输本身。
function readStored(key: string): string {
  try {
    return window.localStorage.getItem(key) ?? "";
  } catch {
    return "";
  }
}

function writeStored(key: string, value: string) {
  try {
    if (value) window.localStorage.setItem(key, value);
    else window.localStorage.removeItem(key);
  } catch {
    // 存不下就算了。
  }
}

/** 取件码归一化。与守护进程的 NormalizeRoomCode 同一条规则：只留字母数字。 */
function normalizeRoomCode(raw: string): string {
  return raw.replace(/[^0-9a-zA-Z]/g, "").toUpperCase();
}

function TransferCard({ task, onFinished, onCancel }: {
  task: ActiveTask;
  onFinished: () => void;
  onCancel: (transferId: string) => void;
}) {
  const t = useT();
  const job = useTransferStream(task.transferId);
  const [copied, setCopied] = useState(false);
  const [importJobId, setImportJobId] = useState<string | null>(null);
  const [importError, setImportError] = useState("");
  const importStarted = useRef(false);
  const importJob = useJobStream(importJobId);

  const percent = jobPercent(job);
  const failed = job.done && !job.ok;
  const succeeded = job.done && job.ok;
  // direction 每一帧都带，但首帧到达之前只能信发起时记下的那个。
  const receiving = (job.direction ?? task.direction) === TRANSFER_DIRECTION.receive;
  const roomCode = job.roomCode || task.roomCode || "";
  // 取件的落盘路径只有 done 帧知道（同名文件会被追加 " (1)"），在那之前显示目录。
  const landedPath = job.filePath || "";
  const shownPath = receiving ? (landedPath || task.filePath) : task.filePath;
  const fileName = job.fileName || (receiving ? "" : task.filePath.split("/").pop() || task.filePath);
  const recvCommand = !receiving && roomCode ? `dv transfer recv ${roomCode}` : "";

  const stage = stageKey(job.stage);
  const statusText = failed
    ? t("transferStatus.failed")
    : succeeded
      ? t("transferStatus.completed")
      : t(stage ?? (receiving ? "stage.connecting" : "stage.creatingRoom"));
  const statusColor = failed ? "#ff4d4f" : succeeded ? "#52c41a" : "var(--color-primary)";

  useEffect(() => {
    if (job.done) onFinished();
  }, [job.done, onFinished]);

  // 收完接着导入。放在卡片里而不是页面层：导入要用 done 帧带回来的**实际**落盘
  // 路径，而只有这张卡片订阅着那条流。
  useEffect(() => {
    if (!receiving || !succeeded || !landedPath || importStarted.current) return;
    const target = readStored(kImportIntentPrefix + task.transferId);
    if (!target) return;
    importStarted.current = true;
    writeStored(kImportIntentPrefix + task.transferId, "");
    jobApi.importFile(target, landedPath)
      .then((result) => setImportJobId(result.jobId))
      .catch((e) => setImportError(errorText(e)));
  }, [receiving, succeeded, landedPath, task.transferId]);

  const importing = importJobId !== null && !importJob.done;
  const importPercent = jobPercent(importJob);

  return (
    <Card style={{ marginBottom: 16 }}>
      <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 12 }}>
        <div style={{ minWidth: 0 }}>
          <div style={{ fontSize: "16px", fontWeight: 600, color: "var(--text-label)" }}>
            {fileName || t("transfer.awaitingFileInfo")}
          </div>
          <div style={{ fontSize: "12px", color: "var(--text-caption)", marginTop: 2, wordBreak: "break-all" }}>
            {receiving && !landedPath ? `${t("transfer.saveDir")}: ${shownPath}` : shownPath}
          </div>
        </div>
        <span style={{ fontSize: "14px", color: statusColor, whiteSpace: "nowrap", marginLeft: 16 }}>
          {t(transferDirectionKey(receiving ? TRANSFER_DIRECTION.receive : TRANSFER_DIRECTION.send))}
          {" · "}
          {statusText}
        </span>
      </div>

      <div style={{
        display: "flex", alignItems: "center", gap: 16,
        padding: "12px 16px", background: "#f8fafc", borderRadius: 8, marginBottom: 12,
      }}>
        <span style={{ fontSize: "13px", color: "var(--text-caption)" }}>{t("transfer.pickupCode")}</span>
        <span style={{
          fontSize: "22px", fontWeight: "bold", letterSpacing: 6,
          fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace",
          color: roomCode ? "var(--text-heading)" : "#c0c0c0",
        }}>
          {roomCode || "······"}
        </span>
        {recvCommand && (
          <button
            onClick={() => {
              navigator.clipboard.writeText(recvCommand).then(() => {
                setCopied(true);
                setTimeout(() => setCopied(false), 2000);
              });
            }}
            style={{
              marginLeft: "auto", height: 30, padding: "0 12px", borderRadius: 4,
              border: "1px solid var(--color-primary)", background: "#FFFFFF",
              color: "var(--color-primary)", cursor: "pointer", fontSize: "13px",
              transition: "background-color 120ms",
            }}
            onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F8FF"; }}
            onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
            onMouseDown={(e) => { e.currentTarget.style.backgroundColor = "#BEDBFF"; }}
            onMouseUp={(e) => { e.currentTarget.style.backgroundColor = "#E8F8FF"; }}
          >{copied ? t("common.copied") : t("transfer.copyRecvCommand")}</button>
        )}
      </div>

      {recvCommand && (
        <div style={{
          background: "#1e293b", borderRadius: 8, padding: "10px 14px", marginBottom: 12,
          fontSize: "13px", fontFamily: "monospace",
        }}>
          <span style={{ color: "#22c55e" }}>dv</span>
          <span style={{ color: "#eab308" }}> transfer</span>
          <span style={{ color: "#FFFFFF" }}> recv {roomCode}</span>
        </div>
      )}

      <ProgressBar value={percent} height={10} />
      <div style={{ display: "flex", justifyContent: "space-between", fontSize: "13px", color: "var(--text-caption)", marginTop: 8 }}>
        <span>
          {failed
            ? (job.message || t("transferStatus.failed"))
            : job.total
              ? `${formatBytes(job.processed)} / ${formatBytes(job.total)}`
              : t(receiving ? "stage.connecting" : "stage.waitingPeer")}
        </span>
        <span>{percent === null ? "" : `${percent}%`}</span>
      </div>

      {(importing || importJob.done || importError) && (
        <div style={{ marginTop: 16, paddingTop: 16, borderTop: "1px solid var(--border-separator)" }}>
          <ProgressBar value={importPercent} label={t("transfer.importProgress")} />
          <div style={{ marginTop: 8, fontSize: "13px", color: importError || (importJob.done && !importJob.ok) ? "#ff4d4f" : "var(--text-caption)" }}>
            {importError
              || (importJob.done
                ? (importJob.ok ? t("transfer.imported") : (importJob.message || t("transfer.importFailed")))
                : (importJob.total
                    ? `${formatBytes(importJob.processed)} / ${formatBytes(importJob.total)}`
                    : t("transfer.importing")))}
          </div>
        </div>
      )}

      {!job.done && (
        <div style={{ display: "flex", justifyContent: "flex-end", marginTop: 12 }}>
          <Button onClick={() => onCancel(task.transferId)}>{t("transfer.cancel")}</Button>
        </div>
      )}
    </Card>
  );
}

/** 取件弹窗：输入取件码，选落盘目录，可选收完直接导入某个实例。 */
function ReceiveDialog({ open, onClose, onStarted }: {
  open: boolean;
  onClose: () => void;
  onStarted: (task: ActiveTask, importInstance: string) => void;
}) {
  const t = useT();
  const [code, setCode] = useState("");
  const [outputDir, setOutputDir] = useState("");
  const [importInstance, setImportInstance] = useState("");
  const [instances, setInstances] = useState<InstanceInfo[]>([]);
  const [showPicker, setShowPicker] = useState(false);
  const [error, setError] = useState("");
  const [submitting, setSubmitting] = useState(false);

  useEffect(() => {
    if (!open) return;
    setCode("");
    setError("");
    setSubmitting(false);
    setImportInstance("");
    setOutputDir(readStored(kOutputDirKey));
    // 拉实例只为填「收完导入哪里」这个下拉；拉不到就退化成"只收不导"。
    instanceApi.list()
      .then((r) => setInstances(r.instances))
      .catch(() => setInstances([]));
  }, [open]);

  const submit = async () => {
    const normalized = normalizeRoomCode(code);
    if (!normalized || submitting) return;
    setSubmitting(true);
    setError("");
    try {
      const result = await transferApi.recv(normalized, outputDir || undefined);
      writeStored(kOutputDirKey, outputDir);
      onStarted(
        {
          transferId: result.transferId,
          direction: TRANSFER_DIRECTION.receive,
          filePath: outputDir,
          roomCode: normalized,
        },
        importInstance,
      );
      onClose();
    } catch (e) {
      setError(errorText(e));
    } finally {
      setSubmitting(false);
    }
  };

  return (
    <>
      <Modal
        open={open}
        title={t("transfer.receiveTitle")}
        width={560}
        onClose={submitting ? undefined : onClose}
        footer={
          <>
            <Button disabled={submitting} onClick={onClose}>{t("common.cancel")}</Button>
            <Button
              variant="primary"
              disabled={!normalizeRoomCode(code) || submitting}
              onClick={() => { void submit(); }}
            >{submitting ? t("transfer.receiveStarting") : t("transfer.receiveStart")}</Button>
          </>
        }
      >
        <div style={{ fontSize: "14px", color: "var(--text-label)", marginBottom: 8 }}>
          <span style={{ color: "#ff4d4f" }}>*</span> {t("transfer.pickupCode")}
        </div>
        <input
          value={code}
          autoFocus
          maxLength={16}
          placeholder={t("transfer.pickupCodePlaceholder")}
          onChange={(e) => setCode(normalizeRoomCode(e.target.value))}
          onKeyDown={(e) => { if (e.key === "Enter") void submit(); }}
          style={{
            width: "100%", height: 44, boxSizing: "border-box", padding: "0 14px",
            border: "1px solid #d9d9d9", borderRadius: 6, outline: "none",
            fontSize: "20px", letterSpacing: 6, fontWeight: 600,
            fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace",
          }}
        />

        <div style={{ fontSize: "14px", color: "var(--text-label)", margin: "20px 0 8px" }}>
          {t("transfer.saveDir")}
        </div>
        <div style={{ display: "flex", gap: 8 }}>
          <div
            title={outputDir}
            style={{
              flex: 1, height: 40, border: "1px solid #d9d9d9", borderRadius: 6,
              display: "flex", alignItems: "center", padding: "0 12px",
              boxSizing: "border-box", overflow: "hidden",
            }}
          >
            <span style={{
              fontSize: "14px", color: outputDir ? "var(--text-label)" : "#8c8c8c",
              whiteSpace: "nowrap", overflow: "hidden", textOverflow: "ellipsis",
            }}>
              {outputDir || t("transfer.saveDirDefault")}
            </span>
          </div>
          <Button disabled={submitting} onClick={() => setShowPicker(true)}>{t("common.browse")}</Button>
        </div>

        <div style={{ fontSize: "14px", color: "var(--text-label)", margin: "20px 0 8px" }}>
          {t("transfer.importAfter")}
        </div>
        <select
          value={importInstance}
          disabled={submitting}
          onChange={(e) => setImportInstance(e.target.value)}
          style={{
            width: "100%", height: 40, boxSizing: "border-box", padding: "0 10px",
            border: "1px solid #d9d9d9", borderRadius: 6, fontSize: "14px",
            background: "#FFFFFF", color: "var(--text-label)",
          }}
        >
          <option value="">{t("transfer.importAfterNone")}</option>
          {instances.map((instance) => {
            const status = instanceStatus(instance);
            return (
              <option
                key={instance.instanceCode}
                value={instance.instanceCode}
                // 只有运行中的实例能接收导入（同 `dv transfer recv --import` 的前置检查）。
                disabled={status.key !== "running"}
              >
                {instance.instanceName}
                {status.key === "running" ? "" : ` (${t(`status.${status.key}`)})`}
              </option>
            );
          })}
        </select>

        <div style={{ marginTop: 16, fontSize: "12px", color: "var(--text-caption)", lineHeight: 1.7 }}>
          {t("transfer.receiveHint")}
        </div>

        {error && (
          <div style={{
            marginTop: 16, padding: "10px 12px", borderRadius: 4,
            background: "var(--bg-error, #fef2f2)", color: "var(--text-error, #b91c1c)", fontSize: "13px",
          }}>{error}</div>
        )}
      </Modal>

      <ServerFilePicker
        open={showPicker}
        mode="directory"
        title={t("transfer.saveDirTitle")}
        initialPath={outputDir || undefined}
        onPick={(path) => setOutputDir(path)}
        onClose={() => setShowPicker(false)}
      />
    </>
  );
}

export default function FileTransferPage() {
  const t = useT();
  const [active, setActive] = useState<ActiveTask[]>([]);
  const [records, setRecords] = useState<TransferRecord[]>([]);
  const [showPicker, setShowPicker] = useState(false);
  const [showReceive, setShowReceive] = useState(false);
  const [error, setError] = useState("");
  const [pendingDelete, setPendingDelete] = useState<number | null>(null);

  const reloadRecords = useCallback(() => {
    recordApi.transfer(100)
      .then((r) => setRecords(r.records))
      .catch((e) => setError(errorText(e)));
  }, []);

  // 进来先接上仍在进行中的传输：刷新页面不该让一个正在等对方取件的任务从界面上消失。
  const reloadActive = useCallback(() => {
    transferApi.active()
      .then((r) => setActive(r.transfers.map((task) => ({
        transferId: task.transferId,
        direction: task.direction,
        // 取件任务在收完之前没有落盘路径，卡片上先显示目录。
        filePath: task.filePath || task.outputDir,
        roomCode: task.roomCode,
      }))))
      .catch(() => undefined);
  }, []);

  useEffect(() => {
    reloadActive();
    reloadRecords();
  }, [reloadActive, reloadRecords]);

  const startSend = async (path: string) => {
    setError("");
    try {
      const result = await transferApi.send(path);
      setActive((prev) => [
        { transferId: result.transferId, direction: TRANSFER_DIRECTION.send, filePath: path },
        ...prev,
      ]);
    } catch (e) {
      setError(errorText(e));
    }
  };

  const startReceive = (task: ActiveTask, importInstance: string) => {
    writeStored(kImportIntentPrefix + task.transferId, importInstance);
    setActive((prev) => [task, ...prev]);
  };

  const cancel = (transferId: string) => {
    transferApi.cancel(transferId).catch((e) => setError(errorText(e)));
  };

  const confirmDelete = () => {
    if (pendingDelete === null) return;
    recordApi.removeTransfer(pendingDelete)
      .then(() => { setPendingDelete(null); reloadRecords(); })
      .catch((e) => { setPendingDelete(null); setError(errorText(e)); });
  };

  return (
    <>
      <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center" }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)" }}>{t("nav.fileTransfer")}</h1>
        <div style={{ display: "flex", gap: 12 }}>
          <Button onClick={() => setShowReceive(true)}>{t("transfer.receiveByCode")}</Button>
          <Button variant="primary" onClick={() => setShowPicker(true)}>{t("transfer.pickAndSend")}</Button>
        </div>
      </div>

      <Card style={{ marginBottom: 16 }}>
        <div style={{ fontSize: "14px", color: "var(--text-label)", lineHeight: 1.8 }}>
          {t("transfer.introSealed")} <code>.sealed</code> {t("transfer.introPickup")}{" "}
          <code>dv transfer recv &lt;{t("transfer.pickupCodeArg")}&gt;</code> {t("transfer.introRecv")}
          <br />
          {t("transfer.introReceiveHere")}
          <br />
          {t("transfer.introP2p")}
          <br />
          {t("transfer.introBackground")}
        </div>
      </Card>

      <h2 style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", marginBottom: 12 }}>
        {t("transfer.activeHeading", { count: active.length })}
      </h2>
      {active.length === 0
        ? <Card style={{ marginBottom: 16 }}><EmptyState text={t("transfer.noActive")} /></Card>
        : active.map((task) => (
            <TransferCard
              key={task.transferId}
              task={task}
              onFinished={reloadRecords}
              onCancel={cancel}
            />
          ))}

      <h2 style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", margin: "24px 0 12px" }}>
        {t("transfer.recordsHeading", { count: records.length })}
      </h2>
      <Card>
        {records.length === 0 ? (
          <EmptyState text={t("transfer.noRecords")} />
        ) : (
          <div style={{ overflowX: "auto" }}>
            <table style={{ width: "100%", borderCollapse: "collapse", fontSize: "var(--font-body)" }}>
              <thead>
                <tr>
                  {([
                    "transfer.colDirection", "transfer.colFileName", "common.size", "transfer.pickupCode",
                    "common.status", "transfer.colStartedAt", "common.actions",
                  ] as const).map((key) => (
                    <th key={key} style={{
                      textAlign: "left", padding: "10px 12px", whiteSpace: "nowrap",
                      color: "var(--text-caption)", fontSize: "var(--font-caption)", fontWeight: 500,
                      borderBottom: "1px solid var(--border-separator)",
                    }}>{t(key)}</th>
                  ))}
                </tr>
              </thead>
              <tbody>
                {records.map((record) => (
                  <tr
                    key={record.id}
                    style={{ transition: "background-color 120ms" }}
                    onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#f2f7fd"; }}
                    onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "transparent"; }}
                  >
                    <td style={{ padding: 12, borderBottom: "1px solid var(--border-separator)", color: "var(--text-label)" }}>
                      {t(transferDirectionKey(record.direction))}
                    </td>
                    <td style={{ padding: 12, borderBottom: "1px solid var(--border-separator)", color: "var(--text-label)" }}
                        title={record.filePath}>
                      {record.fileName || record.filePath.split("/").pop() || "-"}
                    </td>
                    <td style={{ padding: 12, borderBottom: "1px solid var(--border-separator)", color: "var(--text-label)" }}>
                      {record.sizeText}
                    </td>
                    <td style={{ padding: 12, borderBottom: "1px solid var(--border-separator)", color: "var(--text-caption)", fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace" }}>
                      {record.roomCode || "-"}
                    </td>
                    <td style={{ padding: 12, borderBottom: "1px solid var(--border-separator)",
                                 color: record.status === 1 ? "#1a7f45" : record.status === 0 ? "var(--color-primary)" : "#b45309" }}
                        title={record.error}>
                      {t(transferStatusKey(record.status))}
                    </td>
                    <td style={{ padding: 12, borderBottom: "1px solid var(--border-separator)", color: "var(--text-label)", whiteSpace: "nowrap" }}>
                      {record.startedAtText}
                    </td>
                    <td style={{ padding: 12, borderBottom: "1px solid var(--border-separator)" }}>
                      <Button variant="danger" onClick={() => setPendingDelete(record.id)}>{t("common.delete")}</Button>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </Card>

      <ServerFilePicker
        open={showPicker}
        mode="file"
        title={t("transfer.pickTitle")}
        filter=".sealed"
        confirmLabel={t("transferDirection.send")}
        onPick={(path) => { void startSend(path); }}
        onClose={() => setShowPicker(false)}
      />
      <ReceiveDialog
        open={showReceive}
        onClose={() => setShowReceive(false)}
        onStarted={startReceive}
      />
      <ConfirmDialog
        open={pendingDelete !== null}
        title={t("transfer.deleteRecordTitle")}
        message={t("transfer.deleteRecordConfirm")}
        confirmLabel={t("common.delete")}
        danger
        onConfirm={confirmDelete}
        onCancel={() => setPendingDelete(null)}
      />
      <Toast message={error} onClose={() => setError("")} />
    </>
  );
}
