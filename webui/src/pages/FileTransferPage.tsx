import { useState } from "react";

import { jobApi } from "../api/client";
import { jobPercent, useJobStream } from "../api/jobs";
import { errorText } from "../api/useAsyncAction";
import { ServerFilePicker } from "../components/FilePicker";
import { Button, Card, EmptyState, ProgressBar, Toast } from "../components/ui";
import { formatBytes } from "../utils/format";

// 文件传输（发送端）。
//
// 与控制台的「发送到命令行客户端」同一条链路：守护进程向信令服务申请 6 位取件码，
// 对方执行 `dv transfer recv <取件码>` 取件，文件内容走 WebRTC DataChannel 点对点
// 直传、不经过服务器。取件码 1 小时有效且仅可使用一次。
//
// 关闭页面不会中断已在进行的传输——作业跑在网关的后台线程里，取消只能点「取消传输」。

/** 本次会话内发起过的发送任务。跨会话的传输历史需要后端存储，目前尚不存在。 */
interface SendTask {
  jobId: string;
  path: string;
}

function TaskCard({ task, onCancel }: { task: SendTask; onCancel: (jobId: string) => void }) {
  const job = useJobStream(task.jobId);
  const [copied, setCopied] = useState(false);
  const percent = jobPercent(job);
  const failed = job.done && !job.ok;
  const succeeded = job.done && job.ok;
  const fileName = job.fileName || task.path.split("/").pop() || task.path;
  const recvCommand = job.roomCode ? `dv transfer recv ${job.roomCode}` : "";

  const statusText = failed ? "传输失败" : succeeded ? "传输完成" : (job.stageText || "申请取件码中");
  const statusColor = failed ? "#ff4d4f" : succeeded ? "#52c41a" : "var(--color-primary)";

  return (
    <Card style={{ marginBottom: 16 }}>
      <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 12 }}>
        <div style={{ minWidth: 0 }}>
          <div style={{ fontSize: "16px", fontWeight: 600, color: "var(--text-label)" }}>{fileName}</div>
          <div style={{ fontSize: "12px", color: "var(--text-caption)", marginTop: 2, wordBreak: "break-all" }}>
            {task.path}
          </div>
        </div>
        <span style={{ fontSize: "14px", color: statusColor, whiteSpace: "nowrap", marginLeft: 16 }}>{statusText}</span>
      </div>

      {/* 取件码：由守护进程从信令服务取回的真码 */}
      <div style={{
        display: "flex", alignItems: "center", gap: 16,
        padding: "12px 16px", background: "#f8fafc", borderRadius: 8, marginBottom: 12,
      }}>
        <span style={{ fontSize: "13px", color: "var(--text-caption)" }}>取件码</span>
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
            }}
          >{copied ? "已复制" : "复制接收命令"}</button>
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
            ? (job.message || "传输失败")
            : job.total
              ? `${formatBytes(job.processed)} / ${formatBytes(job.total)}`
              : "等待对方取件"}
        </span>
        <span>{percent === null ? "" : `${percent}%`}</span>
      </div>

      {!job.done && (
        <div style={{ display: "flex", justifyContent: "flex-end", marginTop: 12 }}>
          <Button onClick={() => onCancel(task.jobId)}>取消传输</Button>
        </div>
      )}
    </Card>
  );
}

export default function FileTransferPage() {
  const [tasks, setTasks] = useState<SendTask[]>([]);
  const [showPicker, setShowPicker] = useState(false);
  const [error, setError] = useState("");

  const startSend = async (path: string) => {
    setError("");
    try {
      const result = await jobApi.transferSend(path);
      setTasks((prev) => [{ jobId: result.jobId, path }, ...prev]);
    } catch (e) {
      setError(errorText(e));
    }
  };

  const cancel = (jobId: string) => {
    jobApi.cancel(jobId).catch((e) => setError(errorText(e)));
  };

  return (
    <>
      <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center" }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)" }}>文件传输</h1>
        <Button variant="primary" onClick={() => setShowPicker(true)}>选择文件并发送</Button>
      </div>

      <Card style={{ marginBottom: 16 }}>
        <div style={{ fontSize: "14px", color: "var(--text-label)", lineHeight: 1.8 }}>
          选择本机（数据安全柜服务所在主机）上的 <code>.sealed</code> 加密文件后，系统会生成一个
          6 位取件码；接收方在自己的机器上执行 <code>dv transfer recv &lt;取件码&gt;</code> 即可取件。
          <br />
          文件内容通过点对点直传，不经过服务器。取件码 1 小时内有效，且仅可使用一次。
        </div>
      </Card>

      {tasks.length === 0
        ? <Card><EmptyState text="暂无发送任务。点击右上角「选择文件并发送」开始。" /></Card>
        : tasks.map((task) => <TaskCard key={task.jobId} task={task} onCancel={cancel} />)}

      <div style={{ fontSize: "12px", color: "var(--text-caption)", textAlign: "center", marginTop: 8 }}>
        仅显示本次会话内发起的传输；跨会话的传输记录尚未支持。
      </div>

      <ServerFilePicker
        open={showPicker}
        mode="file"
        title="选择要发送的加密文件"
        filter=".sealed"
        confirmLabel="发送"
        onPick={(path) => { void startSend(path); }}
        onClose={() => setShowPicker(false)}
      />
      <Toast message={error} onClose={() => setError("")} />
    </>
  );
}
