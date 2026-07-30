// 全局“预览模式”开关：开启后各页面展示 mockData.ts 中的硬编码假数据，
// 关闭后照常通过 api/client.ts 向 dvwebd（进而到 dvagent）取真实数据。
// 纯前端演示状态，不发向后端，故用 localStorage + 外部 store 实现，
// 而不是接一个真实开关接口。
import { useSyncExternalStore } from "react";

const STORAGE_KEY = "dv-preview-mode";

type Listener = () => void;
const listeners = new Set<Listener>();

function readInitial(): boolean {
  try {
    return localStorage.getItem(STORAGE_KEY) === "1";
  } catch {
    return false;
  }
}

let enabled = readInitial();

export function isPreviewMode(): boolean {
  return enabled;
}

export function setPreviewMode(next: boolean): void {
  if (next === enabled) return;
  enabled = next;
  try {
    localStorage.setItem(STORAGE_KEY, next ? "1" : "0");
  } catch {
    // 隐私模式等场景下 localStorage 可能不可用，退化为仅内存生效。
  }
  listeners.forEach((fn) => fn());
}

function subscribe(fn: Listener): () => void {
  listeners.add(fn);
  return () => listeners.delete(fn);
}

/** React 组件内读取/切换预览模式；跨组件保持同步。 */
export function usePreviewMode(): [boolean, (next: boolean) => void] {
  const value = useSyncExternalStore(subscribe, isPreviewMode, () => false);
  return [value, setPreviewMode];
}
