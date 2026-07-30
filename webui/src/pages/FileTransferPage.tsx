import { useState, useEffect } from "react";

// 传输任务状态
type TransferStatus = "传输完成" | "待接收" | "传输中" | "传输中断" | "已拒绝";

interface TransferTask {
  id: string;
  receiver: string;
  fileCount: number;
  fileName: string;
  transferTime: string;
  fileSize: string;
  totalSize: string;
  progress: number;
  speed: string;
  remainTime: string;
  status: TransferStatus;
}

const INITIAL_TASKS: TransferTask[] = [
  {
    id: "1",
    receiver: "XXX科技公司",
    fileCount: 1,
    fileName: "文件A.crypt",
    transferTime: "2025-6-7 14:38",
    fileSize: "100MB",
    totalSize: "100 MB",
    progress: 100,
    speed: "--",
    remainTime: "--",
    status: "传输完成",
  },
  {
    id: "2",
    receiver: "XXX科技公司",
    fileCount: 1,
    fileName: "文件B.crypt",
    transferTime: "2025-6-7 14:38",
    fileSize: "922 MB",
    totalSize: "922 MB",
    progress: 0,
    speed: "--",
    remainTime: "--",
    status: "待接收",
  },
  {
    id: "3",
    receiver: "XXX科技公司",
    fileCount: 1,
    fileName: "文件C.crypt",
    transferTime: "2025-6-7 14:38",
    fileSize: "0MB",
    totalSize: "922 MB",
    progress: 0,
    speed: "0 MB/s",
    remainTime: "00:57",
    status: "传输中",
  },
  {
    id: "4",
    receiver: "XXX科技公司",
    fileCount: 1,
    fileName: "文件D.crypt",
    transferTime: "2025-6-7 14:38",
    fileSize: "922 MB",
    totalSize: "922 MB",
    progress: 0,
    speed: "0 MB/s",
    remainTime: "01:00",
    status: "传输中",
  },
  {
    id: "5",
    receiver: "XXX科技公司",
    fileCount: 1,
    fileName: "文件E.crypt",
    transferTime: "2025-6-7 14:38",
    fileSize: "922 MB",
    totalSize: "922 MB",
    progress: 0,
    speed: "--",
    remainTime: "--",
    status: "已拒绝",
  },
];

// 状态颜色映射
const STATUS_STYLE: Record<TransferStatus, { dotColor: string; textColor: string; icon?: "green" | "orange" | "blue" | "red-dot" | "red-x" }> = {
  "传输完成": { dotColor: "#52c41a", textColor: "#52c41a", icon: "green" },
  "待接收": { dotColor: "#fa8c16", textColor: "#fa8c16", icon: "orange" },
  "传输中": { dotColor: "#1890ff", textColor: "#1890ff", icon: "blue" },
  "传输中断": { dotColor: "#ff4d4f", textColor: "#ff4d4f", icon: "red-x" },
  "已拒绝": { dotColor: "#ff4d4f", textColor: "#ff4d4f", icon: "red-dot" },
};

// 每列固定宽度
const COL_WIDTHS = ["28%", "24%", "16%", "32%"];
const COL_HEADERS = ["文件名称", "传输时间", "文件大小", "传输状态"];

function StatusIcon({ status }: { status: TransferStatus }) {
  const style = STATUS_STYLE[status];
  if (status === "传输中断") {
    return (
      <svg width="12" height="12" viewBox="0 0 12 12" fill="none" stroke={style.textColor} strokeWidth="2.5" strokeLinecap="round" strokeLinejoin="round">
        <line x1="2" y1="2" x2="10" y2="10" />
        <line x1="10" y1="2" x2="2" y2="10" />
      </svg>
    );
  }
  return (
    <svg width="10" height="10" viewBox="0 0 10 10" fill={style.dotColor}>
      <circle cx="5" cy="5" r="5" />
    </svg>
  );
}

function CancelIcon() {
  return (
    <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="#ff4d4f" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" style={{ cursor: "pointer", flexShrink: 0 }}>
      <circle cx="12" cy="12" r="10" />
      <line x1="15" y1="9" x2="9" y2="15" />
      <line x1="9" y1="9" x2="15" y2="15" />
    </svg>
  );
}

function TaskCard({ task, dismissed, onDismiss }: { task: TransferTask; dismissed: boolean; onDismiss: (id: string) => void }) {
  const s = STATUS_STYLE[task.status];
  const isDismissed = dismissed && task.status === "传输中断";
  const showCancel = !isDismissed && (task.status === "传输中" || task.status === "传输中断");
  const progressColor = isDismissed
    ? "#e8e8e8"
    : task.status === "传输完成" || task.status === "传输中" || task.status === "传输中断"
    ? "var(--color-primary)" : "#e8e8e8";

  const effectiveProgress = isDismissed ? 0 : task.progress;

  const progressLabel = isDismissed
    ? `-- / ${task.totalSize}`
    : task.status === "传输完成"
      ? `${task.totalSize} / ${task.totalSize}`
      : task.status === "传输中"
        ? `${Math.round(parseFloat(task.totalSize) * task.progress / 100)}MB / ${task.totalSize}`
        : `-- / ${task.totalSize}`;

  return (
    <div
      style={{
        background: "#FFFFFF",
        borderRadius: 8,
        border: "1px solid var(--border)",
        padding: 20,
        display: "flex",
        flexDirection: "column",
        gap: 12,
      }}
    >
      {/* 卡片头部 */}
      <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center" }}>
        <div style={{ fontSize: "15px", color: "var(--text-label)", fontWeight: 500 }}>
          接收方名称：{task.receiver} 共{task.fileCount}个文件
        </div>
        <div style={{ display: "flex", alignItems: "center", gap: 6 }}>
          <StatusIcon status={task.status} />
          <span style={{ fontSize: "13px", color: s.textColor }}>{task.status}</span>
        </div>
      </div>

      {/* 表格头部 */}
      <div style={{ display: "flex", borderBottom: "1px solid #f0f0f0", paddingBottom: 8 }}>
        {COL_HEADERS.map((h, i) => (
          <div key={h} style={{ width: COL_WIDTHS[i], fontSize: "13px", color: "#999" }}>{h}</div>
        ))}
      </div>

      {/* 数据行 */}
      <div style={{ display: "flex", alignItems: "center" }}>
        <div style={{ width: COL_WIDTHS[0], fontSize: "14px", color: "var(--text-label)" }}>{task.fileName}</div>
        <div style={{ width: COL_WIDTHS[1], fontSize: "14px", color: "var(--text-label)" }}>{task.transferTime}</div>
        <div style={{ width: COL_WIDTHS[2], fontSize: "14px", color: "var(--text-label)" }}>{task.totalSize}</div>
        <div style={{ width: COL_WIDTHS[3], display: "flex", alignItems: "center", gap: 12 }}>
          {/* 进度条 */}
          <div style={{ flex: 1 }}>
            {/* 进度数值 */}
            <div style={{ display: "flex", justifyContent: "space-between", fontSize: "12px", color: "#999", marginBottom: 4 }}>
              <span>{progressLabel}</span>
            </div>
            <div style={{ display: "flex", alignItems: "center", gap: showCancel ? 8 : 0 }}>
              <div style={{ flex: 1, height: 14, background: "#f0f0f0", borderRadius: 7, overflow: "hidden", position: "relative" }}>
                <div style={{
                  height: "100%",
                  background: progressColor,
                  borderRadius: 7,
                  width: `${effectiveProgress}%`,
                  transition: "width 300ms",
                }} />
                <div style={{
                  position: "absolute",
                  inset: 0,
                  display: "flex",
                  alignItems: "center",
                  justifyContent: "center",
                  fontSize: "11px",
                  fontWeight: 600,
                  color: effectiveProgress >= 50 ? "#FFFFFF" : "var(--color-primary)",
                }}>
                  {Math.round(effectiveProgress)}%
                </div>
              </div>
              {showCancel && (
                <span onClick={() => onDismiss(task.id)} style={{ display: "flex", lineHeight: 0 }}>
                  <CancelIcon />
                </span>
              )}
            </div>
            <div style={{ display: "flex", justifyContent: "space-between", fontSize: "12px", color: "#999", marginTop: 4 }}>
              <span>预计剩余 {task.remainTime}</span>
              <span>下载速度 {task.speed}</span>
            </div>
          </div>
        </div>
      </div>
    </div>
  );
}

export default function FileTransferPage() {
  const [activeTab, setActiveTab] = useState("send");
  const [tasks, setTasks] = useState<TransferTask[]>(INITIAL_TASKS);
  const [dismissedInterruptions, setDismissedInterruptions] = useState<Set<string>>(new Set());

  // 动画传输中的任务进度
  useEffect(() => {
    const transferringTask = tasks.find(t => t.status === "传输中");
    if (!transferringTask) return;

    const id = setInterval(() => {
      setTasks(prev => prev.map(t => {
        if (t.status !== "传输中") return t;
        const inc = Math.random() * 2 + 0.5;
        const newProgress = Math.min(t.progress + inc, 100);
        const newRemainSec = Math.max(0, Math.round((100 - newProgress) / 100 * 57));
        const newSpeed = `${(Math.random() * 8 + 1).toFixed(1)} MB/s`;

        // 任务 id=4 在 46% 时中断
        if (t.id === "4" && newProgress >= 46) {
          return {
            ...t,
            progress: 46,
            status: "传输中断" as TransferStatus,
            speed: "--",
            remainTime: "--",
          };
        }

        if (newProgress >= 100) {
          return {
            ...t,
            progress: 100,
            status: "传输完成" as TransferStatus,
            speed: "--",
            remainTime: "--",
          };
        }

        return {
          ...t,
          progress: newProgress,
          speed: newSpeed,
          remainTime: `00:${String(newRemainSec).padStart(2, "0")}`,
        };
      }));
    }, 600);

    return () => clearInterval(id);
  }, [tasks.find(t => t.status === "传输中")?.id]);

  return (
    <div style={{ display: "flex", flexDirection: "column", height: "100%" }}>
      {/* 顶部标题 */}
      <h1 style={{ fontSize: "24px", fontWeight: "bold", color: "#000", margin: 0, marginBottom: 24 }}>
        文件传输
      </h1>

      {/* Tab 标签 */}
      <div style={{ display: "flex", marginBottom: 24, borderBottom: "1px solid var(--border)" }}>
        <button
          onClick={() => setActiveTab("send")}
          style={{
            padding: "12px 24px",
            background: "#FFFFFF",
            border: "none",
            borderBottom: activeTab === "send" ? "2px solid var(--color-primary)" : "2px solid transparent",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            fontWeight: activeTab === "send" ? 600 : 400,
            color: activeTab === "send" ? "var(--color-primary)" : "var(--text-caption)",
            transition: "color 120ms",
          }}
        >
          文件发送
        </button>
      </div>

      {/* 拖拽上传区 */}
      <div
        style={{
          border: "2px dashed #c5d5e4",
          borderRadius: 8,
          background: "#f5f8fa",
          height: 460,
          display: "flex",
          flexDirection: "column",
          alignItems: "center",
          justifyContent: "center",
          cursor: "pointer",
          marginBottom: 24,
          transition: "border-color 200ms, background 200ms",
        }}
        onMouseEnter={(e) => {
          (e.currentTarget as HTMLDivElement).style.borderColor = "var(--color-primary)";
          (e.currentTarget as HTMLDivElement).style.background = "#eef5ff";
        }}
        onMouseLeave={(e) => {
          (e.currentTarget as HTMLDivElement).style.borderColor = "#c5d5e4";
          (e.currentTarget as HTMLDivElement).style.background = "#f5f8fa";
        }}
      >
        {/* 带锁的文件夹图标 */}
        <svg width="72" height="72" viewBox="0 0 24 24" fill="none" stroke="#8ca3b8" strokeWidth="1.2" strokeLinecap="round" strokeLinejoin="round" style={{ marginBottom: 24 }}>
          <path d="M22 19a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h5l2 3h9a2 2 0 0 1 2 2z" />
          <rect x="8" y="13" width="8" height="5" rx="1" />
          <path d="M12 13v-1a2 2 0 0 1 4 0v1" />
        </svg>
        <div style={{ fontSize: "15px", color: "#5a7a94", fontWeight: 400 }}>
          拖拽加密文件到此处，或点击选择文件
        </div>
      </div>

      {/* 传输任务列表 */}
      <div style={{ display: "flex", flexDirection: "column", gap: 16 }}>
        {tasks.map((task) => (
          <TaskCard key={task.id} task={task} dismissed={dismissedInterruptions.has(task.id)} onDismiss={(id) => {
            setDismissedInterruptions(prev => new Set(prev).add(id));
            setTasks(prev => prev.map(t => t.id === id && t.status === "传输中" ? {
              ...t,
              progress: 0,
              speed: "--",
              remainTime: "--",
              status: "传输中断",
            } : t));
          }} />
        ))}
      </div>

    </div>
  );
}
