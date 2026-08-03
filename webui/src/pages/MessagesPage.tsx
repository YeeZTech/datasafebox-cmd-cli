import { useEffect, useMemo, useState } from "react";

import { ApiError, messageApi, type MessageInfo } from "../api/client";
import { MOCK_MESSAGES } from "../api/mockData";
import { usePreviewMode } from "../state/previewMode";
import { ConfirmDialog, ErrorNotice, Pagination } from "../components/ui";

// 对应桌面端 AppConfig::MESSAGE_CENTER_PAGE_SIZE。
const PAGE_SIZE = 10;

type Filter = "all" | "unread";

// 桌面端消息卡片只显示日期（不含时间），见 MessageCenter.qml 的 formatCreateTime()。
function formatDate(text: string): string {
  const d = new Date(text);
  if (Number.isNaN(d.getTime())) return text.slice(0, 10);
  const pad = (n: number) => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}`;
}

export default function MessagesPage() {
  const [preview] = usePreviewMode();
  const [messages, setMessages] = useState<MessageInfo[]>([]);
  const [error, setError] = useState("");
  const [filter, setFilter] = useState<Filter>("all");
  const [page, setPage] = useState(1);
  const [pendingDelete, setPendingDelete] = useState<string | null>(null);

  function reload() {
    if (preview) {
      setMessages(MOCK_MESSAGES);
      setError("");
      return;
    }
    messageApi.list()
      .then((r) => setMessages(r.messages))
      .catch((e: ApiError) => setError(e.message));
  }
  useEffect(reload, [preview]);

  const filtered = useMemo(
    () => (filter === "unread" ? messages.filter((m) => m.unread) : messages),
    [messages, filter],
  );
  const pageCount = Math.max(1, Math.ceil(filtered.length / PAGE_SIZE));
  const shown = filtered.slice((page - 1) * PAGE_SIZE, page * PAGE_SIZE);

  function changeFilter(f: Filter) {
    setFilter(f);
    setPage(1);
  }

  function markRead(code: string) {
    if (preview) {
      setMessages((prev) => prev.map((m) => m.messageCode === code ? { ...m, unread: false, readStatus: 1 } : m));
      return;
    }
    messageApi.read(code).then(reload);
  }

  function markAllRead() {
    if (preview) {
      setMessages((prev) => prev.map((m) => ({ ...m, unread: false, readStatus: 1 })));
      return;
    }
    messageApi.readAll().then(reload);
  }

  /** 对应 dv message delete。删除不可撤销，故先确认。 */
  function remove(code: string) {
    if (preview) {
      setMessages((prev) => prev.filter((m) => m.messageCode !== code));
      return;
    }
    setPendingDelete(code);
  }

  function confirmDelete() {
    if (!pendingDelete) return;
    messageApi.remove(pendingDelete)
      .then(() => { setPendingDelete(null); reload(); })
      .catch((e: ApiError) => { setPendingDelete(null); setError(e.message); });
  }

  return (
    <>
      <h1 style={{ fontSize: "var(--font-h1)", fontWeight: 500, color: "var(--text-primary)", marginBottom: 24 }}>消息</h1>
      {error && <ErrorNotice message={error} />}

      <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between", marginBottom: 16 }}>
        <div style={{ display: "flex", alignItems: "center", gap: 8 }}>
          <FilterTab label="全部" active={filter === "all"} onClick={() => changeFilter("all")} />
          <span style={{ fontSize: "var(--font-h3)", color: "var(--border)" }}>/</span>
          <FilterTab label="未读" active={filter === "unread"} onClick={() => changeFilter("unread")} />
        </div>
        <MarkAllReadButton onClick={markAllRead} />
      </div>

      {shown.length === 0 ? (
        <div style={{
          height: 200, display: "flex", flexDirection: "column", alignItems: "center", justifyContent: "center",
          gap: 8, color: "var(--text-counter)", fontSize: "var(--font-body)",
        }}>
          {filter === "unread" ? "暂无未读消息" : "暂无消息"}
        </div>
      ) : (
        <div style={{ display: "flex", flexDirection: "column", gap: 12 }}>
          {shown.map((m) => (
            <MessageCard key={m.messageCode} message={m} onRead={() => markRead(m.messageCode)} onDelete={() => remove(m.messageCode)} />
          ))}
        </div>
      )}

      <Pagination page={page} pageCount={pageCount} onChange={setPage} />

      <ConfirmDialog
        open={pendingDelete !== null}
        title="删除消息"
        message="删除后不可恢复，确定删除这条消息吗？"
        confirmLabel="删除"
        danger
        onConfirm={confirmDelete}
        onCancel={() => setPendingDelete(null)}
      />
    </>
  );
}

// 全部/未读筛选标签，对应 MessageCenter.qml 的 filterBar（60x32，选中/悬停同色）。
function FilterTab({ label, active, onClick }: { label: string; active: boolean; onClick: () => void }) {
  const [hovered, setHovered] = useState(false);
  const on = active || hovered;
  return (
    <button
      onClick={onClick}
      onMouseEnter={() => setHovered(true)}
      onMouseLeave={() => setHovered(false)}
      style={{
        height: 32,
        minWidth: 60,
        padding: "0 12px",
        borderRadius: 4,
        border: "none",
        background: on ? "var(--color-secondary)" : "transparent",
        color: on ? "var(--color-primary)" : "var(--text-secondary)",
        fontSize: "var(--font-body)",
        fontWeight: active ? 600 : 400,
        cursor: "pointer",
        transition: "background-color 120ms, color 120ms",
      }}
    >
      {label}
    </button>
  );
}

// 对应 MessageCenter.qml 右上角的"一键已读"按钮（描边 + 图标）。
function MarkAllReadButton({ onClick }: { onClick: () => void }) {
  const [hovered, setHovered] = useState(false);
  return (
    <button
      onClick={onClick}
      onMouseEnter={() => setHovered(true)}
      onMouseLeave={() => setHovered(false)}
      style={{
        height: 37,
        padding: "0 20px",
        borderRadius: 10,
        border: "1px solid var(--color-primary)",
        background: hovered ? "var(--color-secondary)" : "transparent",
        color: "var(--color-primary)",
        fontSize: "var(--font-body)",
        cursor: "pointer",
        display: "flex",
        alignItems: "center",
        gap: 8,
        transition: "background-color 120ms",
      }}
    >
      <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
        <polyline points="18 6 7 17 2 12" />
        <polyline points="22 6 11 17 9 15" />
      </svg>
      全部标记已读
    </button>
  );
}

// 消息卡片：79px 高圆角卡片，未读用左侧 8x8 红点标识（唯一的未读视觉区分，不加粗文字），
// 与 MessageCenter.qml 的卡片布局一一对应；删除按钮仅悬停时出现。
function MessageCard({ message, onRead, onDelete }: { message: MessageInfo; onRead: () => void; onDelete: () => void }) {
  const [hovered, setHovered] = useState(false);
  return (
    <div
      onMouseEnter={() => setHovered(true)}
      onMouseLeave={() => setHovered(false)}
      onClick={() => { if (message.unread) onRead(); }}
      style={{
        position: "relative",
        height: 79,
        boxSizing: "border-box",
        borderRadius: 10,
        padding: "0 17px",
        display: "flex",
        alignItems: "center",
        gap: 12,
        background: hovered ? "var(--color-secondary)" : "var(--bg-gray)",
        border: `1px solid ${hovered ? "var(--color-primary)" : "var(--border)"}`,
        cursor: message.unread ? "pointer" : "default",
        transition: "background-color 120ms, border-color 120ms",
      }}
    >
      {message.unread && (
        <span style={{ width: 8, height: 8, borderRadius: "50%", background: "var(--notification-red)", flexShrink: 0 }} />
      )}
      <div style={{ flex: 1, minWidth: 0, display: "flex", flexDirection: "column", gap: 6 }}>
        <span style={{ fontSize: "var(--font-small)", color: "var(--text-secondary)" }}>
          {formatDate(message.createdAtText)}
        </span>
        <span
          title={message.content}
          style={{ fontSize: "var(--font-h3)", color: "var(--text-primary)", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
        >
          {message.content}
        </span>
      </div>
      {hovered && (
        <button
          onClick={(e) => { e.stopPropagation(); onDelete(); }}
          style={{
            position: "absolute",
            right: 17,
            top: "50%",
            transform: "translateY(-50%)",
            width: 24,
            height: 24,
            borderRadius: 12,
            border: "none",
            background: "transparent",
            color: "var(--text-counter)",
            fontSize: "var(--font-h2)",
            lineHeight: 1,
            cursor: "pointer",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            transition: "background-color 120ms, color 120ms",
          }}
          onMouseEnter={(e) => { e.currentTarget.style.background = "#fee2e2"; e.currentTarget.style.color = "#dc2626"; }}
          onMouseLeave={(e) => { e.currentTarget.style.background = "transparent"; e.currentTarget.style.color = "var(--text-counter)"; }}
        >
          ×
        </button>
      )}
    </div>
  );
}
