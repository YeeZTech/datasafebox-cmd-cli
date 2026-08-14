import { useState } from "react";
import { Modal, Button } from "./ui";
import { errorText } from "../api/useAsyncAction";
import { useT } from "../i18n";

/**
 * "添加可见用户"弹窗，创建安全域页与安全域详情页共用同一份实现。
 * 两处唯一的差异是 onAdd：详情页传入真正落库的 domainApi.addUser，
 * 创建页传入只读校验的 userApi.resolve——UI、校验时机、报错展示、
 * pending 态必须完全一致，不能各写一套。
 */
export function AddVisibleUserModal({
  open,
  existingAccounts,
  currentUserAccount,
  onAdd,
  onClose,
  disableSubmit = false,
  disableSubmitReason,
}: {
  open: boolean;
  /** 已在列表中的账号，用于本地去重提示，不需要打后端。 */
  existingAccounts: string[];
  /** 当前登录用户的账号（典枢号），用于禁止添加自己。 */
  currentUserAccount?: string;
  /** 失败时 throw，错误信息（如"未找到用户: xxx"）会原样显示在弹窗里。 */
  onAdd: (account: string) => Promise<void>;
  onClose: () => void;
  /**
   * 安全域已停用时创建者仍可打开这个弹窗，但"添加"提交按钮要置灰，对应 Qt 端
   * AddVisibleUserDialog.qml 的 domainInactive（PRD 3.3）。创建安全域页新建的
   * 域必然是运行中，不传即可。
   */
  disableSubmit?: boolean;
  disableSubmitReason?: string;
}) {
  const t = useT();
  const [account, setAccount] = useState("");
  const [error, setError] = useState("");
  const [pending, setPending] = useState(false);
  const [focused, setFocused] = useState(false);
  const [hovered, setHovered] = useState(false);

  const close = () => {
    if (pending) return;
    setAccount("");
    setError("");
    onClose();
  };

  const handleAdd = async () => {
    const trimmed = account.trim();
    if (!trimmed || pending) return;
    if (currentUserAccount && trimmed === currentUserAccount) {
      setError(t("visibleUser.cannotAddSelf"));
      return;
    }
    if (existingAccounts.includes(trimmed)) {
      setError(t("visibleUser.alreadyInList"));
      return;
    }
    setError("");
    setPending(true);
    try {
      await onAdd(trimmed);
      setAccount("");
      onClose();
    } catch (e) {
      setError(errorText(e));
    } finally {
      setPending(false);
    }
  };

  return (
    <Modal
      open={open}
      title={t("visibleUser.addTitle")}
      onClose={pending ? undefined : close}
      footer={
        <>
          <Button accent onClick={close} disabled={pending}>{t("common.cancel")}</Button>
          <Button
            variant="primary"
            onClick={() => void handleAdd()}
            disabled={!account.trim() || pending || disableSubmit}
            title={disableSubmit ? disableSubmitReason : undefined}
          >
            {pending ? t("visibleUser.verifying") : t("common.add")}
          </Button>
        </>
      }
    >
      <label style={{ display: "block", fontSize: "14px", color: "var(--text-label)", fontWeight: 500, marginBottom: 8 }}>
        {t("visibleUser.dianshuIdLabel")}
      </label>
      <input
        type="text"
        value={account}
        onChange={(e) => { setAccount(e.target.value); setError(""); }}
        onFocus={() => setFocused(true)}
        onBlur={() => setFocused(false)}
        onMouseEnter={() => setHovered(true)}
        onMouseLeave={() => setHovered(false)}
        placeholder={t("visibleUser.accountPlaceholder")}
        style={{
          width: "100%",
          height: 36,
          padding: "0 12px",
          borderRadius: 8,
          border: error ? "1px solid #c10007" : "1px solid var(--border-field)",
          background: focused || account.length > 0 ? "#FFFFFF" : (hovered ? "#e9eef6" : "#FFFFFF"),
          fontSize: "14px",
          color: "var(--text-label)",
          outline: "none",
          boxSizing: "border-box",
          transition: "background-color 150ms, border-color 180ms",
        }}
      />
      {error && (
        <div style={{ display: "flex", alignItems: "center", gap: 4, marginTop: 8 }}>
          <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="var(--text-error)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
            <circle cx="12" cy="12" r="10" />
            <line x1="12" y1="8" x2="12" y2="12" />
            <line x1="12" y1="16" x2="12.01" y2="16" />
          </svg>
          <span style={{ fontSize: "14px", color: "var(--text-error)" }}>{error}</span>
        </div>
      )}
      <div style={{ display: "flex", alignItems: "center", gap: 4, marginTop: 8 }}>
        <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="var(--text-caption)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
          <circle cx="12" cy="12" r="10" />
          <path d="M12 16v-4" />
          <path d="M12 8h.01" />
        </svg>
        <a
          href="https://help.yeez.tech/docs/dian-shu-hao"
          target="_blank"
          rel="noreferrer"
          style={{ fontSize: "var(--font-caption)", color: "var(--color-primary)", textDecoration: "none", cursor: "pointer", transition: "color 120ms" }}
          onMouseEnter={(e) => { e.currentTarget.style.color = "var(--link-hover)"; e.currentTarget.style.textDecoration = "underline"; }}
          onMouseLeave={(e) => { e.currentTarget.style.color = "var(--color-primary)"; e.currentTarget.style.textDecoration = "none"; }}
        >
          {t("visibleUser.whatIsDianshuId")}
        </a>
      </div>
    </Modal>
  );
}
