import { useEffect, useState } from "react";

import { ApiError, messageApi, type MessageInfo } from "../api/client";
import { MOCK_MESSAGES } from "../api/mockData";
import { usePreviewMode } from "../state/previewMode";
import { Button, Card, ConfirmDialog, DataTable, ErrorNotice } from "../components/ui";

export default function MessagesPage() {
  const [preview] = usePreviewMode();
  const [messages, setMessages] = useState<MessageInfo[]>([]);
  const [error, setError] = useState("");
  const [page, setPage] = useState(0);
  const [pendingDelete, setPendingDelete] = useState<string | null>(null);
  const pageSize = 20;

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

  const pages = Math.max(1, Math.ceil(messages.length / pageSize));
  const shown = messages.slice(page * pageSize, (page + 1) * pageSize);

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
      <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)" }}>消息</h1>
      {error && <ErrorNotice message={error} />}
      <Card
        title={`共 ${messages.length} 条（未读 ${messages.filter((m) => m.unread).length}）`}
        actions={<Button onClick={markAllRead}>全部标记已读</Button>}
      >
        <DataTable<MessageInfo>
          rows={shown}
          empty="暂无消息"
          columns={[
            { key: "unread", title: "", width: "24px", render: (m) => m.unread
              ? <span style={{ display: "inline-block", width: 8, height: 8, borderRadius: "50%",
                               background: "var(--notification-red)" }} />
              : null },
            { key: "content", title: "内容", render: (m) => m.content },
            { key: "time", title: "时间", width: "170px", render: (m) => m.createdAtText },
            { key: "act", title: "操作", width: "200px", render: (m) => (
              <div style={{ display: "flex", gap: 8 }}>
                {m.unread && <Button onClick={() => markRead(m.messageCode)}>标记已读</Button>}
                <Button variant="danger" onClick={() => remove(m.messageCode)}>删除</Button>
              </div>
            ) },
          ]}
        />
        {pages > 1 && (
          <div style={{ display: "flex", gap: 8, alignItems: "center", marginTop: 16 }}>
            <Button disabled={page === 0} onClick={() => setPage((p) => p - 1)}>上一页</Button>
            <span style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>
              {page + 1} / {pages}
            </span>
            <Button disabled={page >= pages - 1} onClick={() => setPage((p) => p + 1)}>下一页</Button>
          </div>
        )}
      </Card>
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
