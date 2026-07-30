// 基础组件，对应 Qt 端 Components/ 下的 BaseButton / Card / StatusBadge / EmptyState。
// 形状与尺寸取自 Qt：按钮高 36 圆角 8，卡片圆角 14 内边距 24，徽标圆角 6。
import { forwardRef } from "react";
import type { CSSProperties, ReactNode } from "react";

export const Card = forwardRef<HTMLElement, {
  title?: ReactNode;
  actions?: ReactNode;
  children?: ReactNode;
  style?: CSSProperties;
}>(({ title, actions, children, style }, ref) => {
  return (
    <section ref={ref} style={{
      background: "var(--bg-white)",
      border: "1px solid var(--border)",
      borderRadius: "var(--radius-card)",
      padding: "var(--card-padding)",
      marginBottom: "var(--card-gap)",
      ...style,
    }}>
      {(title || actions) && (
        <header style={{
          display: "flex", alignItems: "center", justifyContent: "space-between",
          marginBottom: 16,
        }}>
          <h2 style={{ margin: 0, fontSize: "var(--font-h2)", color: "var(--text-title)" }}>{title}</h2>
          <div style={{ display: "flex", gap: 8 }}>{actions}</div>
        </header>
      )}
      {children}
    </section>
  );
});
Card.displayName = "Card";

type ButtonVariant = "primary" | "secondary" | "danger";

const buttonBase: CSSProperties = {
  height: "var(--button-height)",
  minWidth: 88,
  padding: "0 16px",
  borderRadius: "var(--radius-button)",
  fontSize: "var(--font-body)",
  letterSpacing: "-0.15px",
  cursor: "pointer",
  transition: "background-color 120ms, border-color 120ms",
};

const variantStyle: Record<ButtonVariant, CSSProperties> = {
  primary: { background: "var(--color-primary)", color: "var(--color-primary-text)", border: "none" },
  secondary: {
    background: "var(--btn-secondary-default)", color: "var(--text-label)",
    border: "1px solid var(--border-field)",
  },
  danger: { background: "var(--btn-danger)", color: "#fff", border: "none" },
};

export function Button({ variant = "secondary", disabled, onClick, children, type }: {
  variant?: ButtonVariant;
  disabled?: boolean;
  onClick?: () => void;
  children: ReactNode;
  type?: "button" | "submit";
}) {
  return (
    <button
      type={type ?? "button"}
      disabled={disabled}
      onClick={onClick}
      style={{
        ...buttonBase,
        ...variantStyle[variant],
        ...(disabled
          ? { background: "var(--btn-disabled)", color: "var(--btn-text-disabled)",
              border: "none", cursor: "not-allowed" }
          : {}),
      }}
    >
      {children}
    </button>
  );
}

/** 状态徽标：颜色由 tokens.css 里的 .badge[data-status=...] 提供，与 Qt 色板一致。 */
export function StatusBadge({ status }: { status: string }) {
  return (
    <span
      className="badge"
      data-status={status}
      style={{
        display: "inline-flex", alignItems: "center", gap: 6, height: 24, paddingLeft: 8, paddingRight: 8, paddingTop: 0, paddingBottom: 0,
        borderRadius: "var(--radius-badge)", fontSize: "var(--font-small)",
        background: "var(--badge-bg, #f1f5f9)",
        border: "1px solid var(--badge-border, #e2e8f0)",
        color: "var(--badge-text, #314158)",
      }}
    >
      <span style={{
        width: 6, height: 6, borderRadius: "50%",
        background: "var(--badge-dot, #90a1b9)",
      }} />
      {status}
    </span>
  );
}

export function EmptyState({ text }: { text: string }) {
  return (
    <div style={{
      padding: "40px 0", textAlign: "center",
      color: "var(--text-caption)", fontSize: "var(--font-body)",
    }}>
      {text}
    </div>
  );
}

export function ErrorNotice({ message }: { message: string }) {
  return (
    <div style={{
      padding: "12px 16px", marginBottom: 16,
      background: "#ffe2e2", border: "1px solid #ffc9c9",
      borderRadius: "var(--radius-button)", color: "var(--text-error)",
      fontSize: "var(--font-body)",
    }}>
      {message}
    </div>
  );
}

export function DataTable<T>({ columns, rows, empty }: {
  columns: { key: string; title: string; render: (row: T) => ReactNode; width?: string }[];
  rows: T[];
  empty: string;
}) {
  if (rows.length === 0) return <EmptyState text={empty} />;
  return (
    <div style={{ overflowX: "auto" }}>
      <table style={{ width: "100%", borderCollapse: "collapse", fontSize: "var(--font-body)" }}>
        <thead>
          <tr>
            {columns.map((c) => (
              <th key={c.key} style={{
                textAlign: "left", padding: "10px 12px", width: c.width,
                color: "var(--text-caption)", fontSize: "var(--font-caption)",
                fontWeight: 500, borderBottom: "1px solid var(--border-separator)",
                whiteSpace: "nowrap",
              }}>{c.title}</th>
            ))}
          </tr>
        </thead>
        <tbody>
          {rows.map((row, i) => (
            <tr key={i}>
              {columns.map((c) => (
                <td key={c.key} style={{
                  padding: "12px", borderBottom: "1px solid var(--border-separator)",
                  color: "var(--text-label)",
                }}>{c.render(row)}</td>
              ))}
            </tr>
          ))}
        </tbody>
      </table>
    </div>
  );
}
