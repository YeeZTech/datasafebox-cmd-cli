import { useCallback, useEffect, useState } from "react";

import { recordApi, transferApi, type TransferRecord } from "../api/client";
import { jobPercent, useTransferStream } from "../api/jobs";
import { errorText } from "../api/useAsyncAction";
import { ServerFilePicker } from "../components/FilePicker";
import { Button, Card, ConfirmDialog, EmptyState, ProgressBar, Toast } from "../components/ui";
import { useT } from "../i18n";
import { formatBytes } from "../utils/format";
import { stageKey, transferDirectionKey, transferStatusKey } from "../utils/status";

// 文件传输（发送端）+ 传输记录。
//
// 与控制台的「发送到命令行客户端」同一条链路：守护进程向信令服务申请 6 位取件码，
// 对方执行 `dv transfer recv <取件码>` 取件，文件内容走 WebRTC DataChannel 点对点
// 直传、不经过服务器。取件码 1 小时有效且仅可使用一次。
//
// 后台传输：传输归守护进程所有，关掉页面、刷新、甚至网关重启都不会中断它。进来时
// 先拉一次"进行中的传输"，把还在跑的任务重新接上——这正是"文件后台传输"的意义。
// 中止只能点「取消传输」。

function TransferCard({ transferId, filePath, onFinished, onCancel }: {
  transferId: string;
  filePath: string;
  onFinished: () => void;
  onCancel: (transferId: string) => void;
}) {
  const t = useT();
  const job = useTransferStream(transferId);
  const [copied, setCopied] = useState(false);
  const percent = jobPercent(job);
  const failed = job.done && !job.ok;
  const succeeded = job.done && job.ok;
  const fileName = job.fileName || filePath.split("/").pop() || filePath;
  const recvCommand = job.roomCode ? `dv transfer recv ${job.roomCode}` : "";

  const stage = stageKey(job.stage);
  const statusText = failed
    ? t("transferStatus.failed")
    : succeeded
      ? t("transferStatus.completed")
      : t(stage ?? "stage.creatingRoom");
  const statusColor = failed ? "#ff4d4f" : succeeded ? "#52c41a" : "var(--color-primary)";

  useEffect(() => {
    if (job.done) onFinished();
  }, [job.done, onFinished]);

  return (
    <Card style={{ marginBottom: 16 }}>
      <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 12 }}>
        <div style={{ minWidth: 0 }}>
          <div style={{ fontSize: "16px", fontWeight: 600, color: "var(--text-label)" }}>{fileName}</div>
          <div style={{ fontSize: "12px", color: "var(--text-caption)", marginTop: 2, wordBreak: "break-all" }}>
            {filePath}
          </div>
        </div>
        <span style={{ fontSize: "14px", color: statusColor, whiteSpace: "nowrap", marginLeft: 16 }}>{statusText}</span>
      </div>

      <div style={{
        display: "flex", alignItems: "center", gap: 16,
        padding: "12px 16px", background: "#f8fafc", borderRadius: 8, marginBottom: 12,
      }}>
        <span style={{ fontSize: "13px", color: "var(--text-caption)" }}>{t("transfer.pickupCode")}</span>
        <span style={{
          fontSize: "22px", fontWeight: "bold", letterSpacing: 6,
          fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace",
          color: job.roomCode ? "var(--text-heading)" : "#c0c0c0",
        }}>
          {job.roomCode || "······"}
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
          <span style={{ color: "#FFFFFF" }}> recv {job.roomCode}</span>
        </div>
      )}

      <ProgressBar value={percent} height={10} />
      <div style={{ display: "flex", justifyContent: "space-between", fontSize: "13px", color: "var(--text-caption)", marginTop: 8 }}>
        <span>
          {failed
            ? (job.message || t("transferStatus.failed"))
            : job.total
              ? `${formatBytes(job.processed)} / ${formatBytes(job.total)}`
              : t("stage.waitingPeer")}
        </span>
        <span>{percent === null ? "" : `${percent}%`}</span>
      </div>

      {!job.done && (
        <div style={{ display: "flex", justifyContent: "flex-end", marginTop: 12 }}>
          <Button onClick={() => onCancel(transferId)}>{t("transfer.cancel")}</Button>
        </div>
      )}
    </Card>
  );
}

export default function FileTransferPage() {
  const t = useT();
  const [active, setActive] = useState<{ transferId: string; filePath: string }[]>([]);
  const [records, setRecords] = useState<TransferRecord[]>([]);
  const [showPicker, setShowPicker] = useState(false);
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
      .then((r) => setActive(r.transfers.map((t) => ({ transferId: t.transferId, filePath: t.filePath }))))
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
      setActive((prev) => [{ transferId: result.transferId, filePath: path }, ...prev]);
    } catch (e) {
      setError(errorText(e));
    }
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
        <Button variant="primary" onClick={() => setShowPicker(true)}>{t("transfer.pickAndSend")}</Button>
      </div>

      <Card style={{ marginBottom: 16 }}>
        <div style={{ fontSize: "14px", color: "var(--text-label)", lineHeight: 1.8 }}>
          {t("transfer.introSealed")} <code>.sealed</code> {t("transfer.introPickup")}{" "}
          <code>dv transfer recv &lt;{t("transfer.pickupCodeArg")}&gt;</code> {t("transfer.introRecv")}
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
              transferId={task.transferId}
              filePath={task.filePath}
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
