import { useCallback, useState } from "react";
import { tr } from "../i18n";
import { ApiError } from "./client";

// 变更类操作的统一包装：pending 态 + 错误文案。
//
// 之前每个按钮都是"只改本地 state"，因此根本没有失败这条路径；接真实接口后，
// 每一次变更都可能被后端拒绝（权限、状态非法、重名……），必须有地方把
// {code, message} 里的 message 显示出来，而不是让界面装作改成功了。

export interface AsyncAction<A extends unknown[]> {
  run: (...args: A) => Promise<boolean>;
  pending: boolean;
  error: string;
  clearError: () => void;
}

export function errorText(error: unknown): string {
  if (error instanceof ApiError) return error.message;
  if (error instanceof Error) return error.message;
  return tr("error.actionFailed");
}

/**
 * action 抛错即视为失败。run 返回是否成功，便于调用方决定要不要关弹窗/刷新列表。
 * onSuccess 在成功后调用（通常是重新拉取，而不是就地改本地对象——后端可能还改了
 * 别的字段）。
 */
export function useAsyncAction<A extends unknown[]>(
  action: (...args: A) => Promise<unknown>,
  onSuccess?: () => void | Promise<void>,
): AsyncAction<A> {
  const [pending, setPending] = useState(false);
  const [error, setError] = useState("");

  const run = useCallback(
    async (...args: A) => {
      if (pending) return false;
      setPending(true);
      setError("");
      try {
        await action(...args);
        await onSuccess?.();
        return true;
      } catch (e) {
        setError(errorText(e));
        return false;
      } finally {
        setPending(false);
      }
    },
    [action, onSuccess, pending],
  );

  return { run, pending, error, clearError: useCallback(() => setError(""), []) };
}
