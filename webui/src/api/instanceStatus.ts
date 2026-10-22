import { useEffect, useState } from "react";
import type { KernelEvent } from "./client";
import { limitStreamRetries } from "./sse";

// 实例运行态订阅，对应 `dv instance monitor`。
//
// 后端是 GET /api/instances/{code}/status-stream（SSE，event: status），由守护进程
// 的 InstanceMonitor 驱动——它反映的是**内核里的实际状态**（设备挂载或目录访问控制是否已启用），
// 而不是数据库里那条记录的字段，因此可以拿来判断"启动到底成没成"。

export interface InstanceStatus {
  instanceCode: string;
  domainId: number;
  mountPoint: string;
  state: number; // 0 stopped, 1 running
  running: boolean;
  lastEventTs: number;
}

/** code 为 null 时不建立连接。 */
export function useInstanceStatus(code: string | null): InstanceStatus | null {
  const [status, setStatus] = useState<InstanceStatus | null>(null);

  useEffect(() => {
    setStatus(null);
    if (!code) return;

    const source = new EventSource(`/api/instances/${encodeURIComponent(code)}/status-stream`);
    const onStatus = (event: MessageEvent) => {
      try {
        setStatus(JSON.parse(event.data) as InstanceStatus);
      } catch {
        // 单帧解析失败不该中断整条流。
      }
    };
    source.addEventListener("status", onStatus as EventListener);

    return limitStreamRetries(source);
  }, [code]);

  return status;
}

/**
 * 某个域的内核拦截事件流，对应 `dv events --domain <域ID>`。
 *
 * domainId 是**数值型内核域 ID**（InstanceInfo.domainId），不是 DOM_xxx 编号。
 * 为 0 或 null 时不建立连接——0 在后端表示"全部域"，实例面板不该越权看别人的事件。
 */
export function useKernelEvents(domainId: number | null, limit = 50): KernelEvent[] {
  const [events, setEvents] = useState<KernelEvent[]>([]);

  useEffect(() => {
    setEvents([]);
    if (!domainId) return;

    const source = new EventSource(`/api/events?domain=${domainId}`);
    const onKernel = (event: MessageEvent) => {
      try {
        const parsed = JSON.parse(event.data) as KernelEvent;
        setEvents((prev) => [parsed, ...prev].slice(0, limit));
      } catch {
        // 同上。
      }
    };
    source.addEventListener("kernel", onKernel as EventListener);

    return limitStreamRetries(source);
  }, [domainId, limit]);

  return events;
}
