import { useEffect, useRef, useState } from "react";
import { tr } from "../i18n";
import { JobEvent } from "./client";
import { limitStreamRetries } from "./sse";

// 长耗时作业的进度订阅。加密 / 导入 / 传输发送共用同一条 SSE 通道
// （GET /api/jobs/{jobId}/events），三处各写一遍 EventSource 只会写出三种收尾语义。
//
// 作业本身跑在网关的后台线程里，断开这条流不会中断它：加密已经在写目标文件，
// 传输的取件码有效期一小时——关掉页面不该杀掉对方正要取的传输。取消是显式的
// jobApi.cancel。

export interface JobState extends JobEvent {
  /** 已收到 done 帧。 */
  done: boolean;
  /** SSE 自身出错（区别于作业失败：后者是 done + ok=false）。 */
  streamError?: string;
}

const INITIAL: JobState = {
  processed: 0,
  total: 0,
  finished: false,
  stage: 0,
  stageText: "",
  done: false,
};

/**
 * 订阅一个作业的进度。jobId 为 null 时不建立连接。
 * 返回的 state 在 jobId 变化时重置，便于同一个弹窗连续跑多次作业。
 */
export function useJobStream(jobId: string | null): JobState {
  const [state, setState] = useState<JobState>(INITIAL);
  const sourceRef = useRef<EventSource | null>(null);

  useEffect(() => {
    setState(INITIAL);
    if (!jobId) return;

    const source = new EventSource(`/api/jobs/${encodeURIComponent(jobId)}/events`);
    sourceRef.current = source;

    const onProgress = (event: MessageEvent) => {
      try {
        const payload = JSON.parse(event.data) as JobEvent;
        // 合并而不是替换：roomCode/fileName 只在部分帧上出现，整体替换会让取件码闪没。
        setState((prev) => ({ ...prev, ...payload, done: false }));
      } catch {
        // 单帧解析失败不该中断整条流，下一帧照常处理。
      }
    };
    const onDone = (event: MessageEvent) => {
      try {
        const payload = JSON.parse(event.data) as JobEvent;
        setState((prev) => ({ ...prev, ...payload, done: true }));
      } catch {
        setState((prev) => ({ ...prev, done: true, ok: false, message: tr("error.jobResultParse") }));
      }
      source.close();
    };

    source.addEventListener("progress", onProgress as EventListener);
    source.addEventListener("done", onDone as EventListener);
    const close = limitStreamRetries(source, {
      onError: () => {
        // done 之后服务端会关闭连接，EventSource 照例报一次 error——那不是故障。
        setState((prev) => (prev.done ? prev : { ...prev, streamError: tr("error.progressStreamLost") }));
      },
    });

    return () => {
      close();
      sourceRef.current = null;
    };
  }, [jobId]);

  return state;
}

/** 进度百分比（0-100）。总量未知时返回 null，供 UI 显示不确定态。 */
export function jobPercent(state: JobState): number | null {
  if (state.done && state.ok) return 100;
  if (!state.total) return null;
  return Math.min(100, Math.floor((state.processed / state.total) * 100));
}

/**
 * 订阅一个**后台传输**的进度。
 *
 * 与 useJobStream 的区别不在协议（同样是 SSE + progress/done），而在语义：
 * 传输归守护进程所有，断开这条流只是"不看了"，传输照跑；因此组件卸载时只关闭
 * EventSource，绝不发取消。中止要显式调 transferApi.cancel。
 */
export function useTransferStream(transferId: string | null): JobState {
  const [state, setState] = useState<JobState>(INITIAL);

  useEffect(() => {
    setState(INITIAL);
    if (!transferId) return;

    const source = new EventSource(
      `/api/transfers/${encodeURIComponent(transferId)}/events`);
    const onProgress = (event: MessageEvent) => {
      try {
        const payload = JSON.parse(event.data) as JobEvent;
        setState((prev) => ({ ...prev, ...payload, done: false }));
      } catch {
        // 单帧解析失败不该中断整条流。
      }
    };
    const onDone = (event: MessageEvent) => {
      try {
        const payload = JSON.parse(event.data) as JobEvent;
        setState((prev) => ({ ...prev, ...payload, done: true }));
      } catch {
        setState((prev) => ({ ...prev, done: true, ok: false, message: tr("error.transferResultParse") }));
      }
      source.close();
    };

    source.addEventListener("progress", onProgress as EventListener);
    source.addEventListener("done", onDone as EventListener);

    return limitStreamRetries(source, {
      onError: () => {
        setState((prev) => (prev.done ? prev : { ...prev, streamError: tr("error.progressStreamLost") }));
      },
    });
  }, [transferId]);

  return state;
}
