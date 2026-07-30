// 实时内核拦截事件（对应 dv events）。经 SSE 订阅网关的 /api/events。
// 这些事件正是"用户绕过 dv、直接用原生命令访问域数据被内核拦截"的现场记录。
import { useEffect, useRef, useState } from "react";

import { EVENT_TYPE_TEXT, type KernelEvent } from "../api/client";
import { nextMockKernelEvent } from "../api/mockData";
import { usePreviewMode } from "../state/previewMode";
import { Card, EmptyState } from "../components/ui";

const MAX_EVENTS = 200;
const MOCK_EVENT_INTERVAL_MS = 4000;

export default function EventsPage() {
  const [preview] = usePreviewMode();
  const [events, setEvents] = useState<KernelEvent[]>([]);
  const [connected, setConnected] = useState(false);
  const sourceRef = useRef<EventSource | null>(null);

  useEffect(() => {
    setEvents([]);
    if (preview) {
      // 预览模式没有真实的 dvagent 内核事件可订阅，改为定时“吐”出演示事件。
      setConnected(true);
      const id = setInterval(() => {
        setEvents((prev) => [nextMockKernelEvent(), ...prev].slice(0, MAX_EVENTS));
      }, MOCK_EVENT_INTERVAL_MS);
      return () => clearInterval(id);
    }

    const source = new EventSource("/api/events");
    sourceRef.current = source;
    source.onopen = () => setConnected(true);
    source.onerror = () => setConnected(false);
    source.addEventListener("kernel", (e) => {
      const event = JSON.parse((e as MessageEvent).data) as KernelEvent;
      // 只保留最近若干条，避免长时间挂着把内存吃满。
      setEvents((prev) => [event, ...prev].slice(0, MAX_EVENTS));
    });
    return () => source.close();
  }, [preview]);

  return (
    <>
      <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)" }}>实时事件</h1>
      <Card
        title={`内核拦截事件（${events.length}）`}
        actions={
          <span style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>
            <span style={{
              display: "inline-block", width: 6, height: 6, borderRadius: "50%", marginRight: 6,
              background: connected ? "#00c950" : "#90a1b9",
            }} />
            {connected ? "已连接" : "未连接"}
          </span>
        }
      >
        {events.length === 0
          ? <EmptyState text="正在监听……域内发生拦截时会实时出现在这里" />
          : (
            <div style={{ fontFamily: "Consolas, monospace", fontSize: "var(--font-small)" }}>
              {events.map((e, i) => (
                <div key={i} style={{
                  padding: "8px 0", borderBottom: "1px solid var(--border-separator)",
                }}>
                  <span style={{ color: "var(--text-error)" }}>
                    {EVENT_TYPE_TEXT[e.type] ?? "未知事件"}
                  </span>
                  {"  "}pid={e.pid} 域ID={e.domainId}
                  <div style={{ color: "var(--text-caption)" }}>
                    进程 {e.execPath || "-"}<br />文件 {e.filePath || "-"}
                  </div>
                </div>
              ))}
            </div>
          )}
      </Card>
    </>
  );
}
