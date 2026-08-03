// 基础组件，对应 Qt 端 Components/ 下的 BaseButton / Card / StatusBadge / EmptyState。
// 形状与尺寸取自 Qt：按钮高 36 圆角 8，卡片圆角 14 内边距 24，徽标圆角 6。
import { Fragment, forwardRef, useState } from "react";
import type { CSSProperties, MouseEventHandler, ReactNode } from "react";
import { truncateMiddle } from "../utils/format";

/**
 * 圆形图标按钮的 hover/pressed 底色：对应 Qt BaseDialog 关闭按钮
 * （radius 12，hover 用 backgroundGray，pressed 略深）。用于弹窗 ×、Toast ×
 * 等图标按钮，行内 style 无法写 :hover，故用 onMouseEnter/Leave/Down/Up
 * 直接改 DOM style（与 Sidebar.tsx 里创建按钮的既有写法一致）。
 */
export function iconButtonHoverHandlers(hoverBg = "var(--bg-gray)", pressedBg = "var(--border)") {
  return {
    onMouseEnter: ((e) => { e.currentTarget.style.backgroundColor = hoverBg; }) as MouseEventHandler<HTMLElement>,
    onMouseLeave: ((e) => { e.currentTarget.style.backgroundColor = "transparent"; }) as MouseEventHandler<HTMLElement>,
    onMouseDown: ((e) => { e.currentTarget.style.backgroundColor = pressedBg; }) as MouseEventHandler<HTMLElement>,
    onMouseUp: ((e) => { e.currentTarget.style.backgroundColor = hoverBg; }) as MouseEventHandler<HTMLElement>,
  };
}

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

// 三态背景色，逐值取自 Qt BaseButton.qml 的 color: { ... mouseArea.pressed / containsMouse ... }。
const variantColors: Record<ButtonVariant, { idle: string; hover: string; pressed: string; text: string; border?: string }> = {
  primary: { idle: "var(--color-primary)", hover: "var(--color-primary-hover)", pressed: "var(--color-primary-pressed)", text: "var(--color-primary-text)" },
  secondary: { idle: "var(--btn-secondary-default)", hover: "var(--btn-secondary-hover)", pressed: "var(--btn-secondary-pressed)", text: "var(--text-label)", border: "1px solid var(--border-field)" },
  danger: { idle: "var(--btn-danger)", hover: "var(--btn-danger-hover)", pressed: "var(--btn-danger-pressed)", text: "#fff" },
};

export function Button({ variant = "secondary", accent, disabled, onClick, children, type }: {
  variant?: ButtonVariant;
  /**
   * 仅对 secondary 生效：次要按钮挨着蓝色主按钮时（弹窗里"取消"配"确定/提交"）
   * 用浅蓝 hover/pressed 而不是灰色，取自 Qt BaseButton.qml 的 accent 属性——
   * 该控件库里"取消"类按钮几乎全部设了 accent: true（AddVisibleUserDialog /
   * UpdateDialog / EncryptFileDialog 等），灰色 hover 只用于不挨着主按钮的
   * 单独次要按钮。
   */
  accent?: boolean;
  disabled?: boolean;
  onClick?: () => void;
  children: ReactNode;
  type?: "button" | "submit";
}) {
  const [state, setState] = useState<"idle" | "hover" | "pressed">("idle");
  const c = variantColors[variant];
  const useAccent = accent && variant === "secondary";
  const hoverBg = useAccent ? "var(--btn-secondary-accent-hover)" : c.hover;
  const pressedBg = useAccent ? "var(--btn-secondary-accent-pressed)" : c.pressed;
  const hoverBorder = useAccent ? "1px solid var(--btn-secondary-accent-border-hover)" : c.border;
  const pressedBorder = useAccent ? "1px solid var(--btn-secondary-accent-border-pressed)" : c.border;
  return (
    <button
      type={type ?? "button"}
      disabled={disabled}
      onClick={onClick}
      onMouseEnter={() => setState("hover")}
      onMouseLeave={() => setState("idle")}
      onMouseDown={() => setState("pressed")}
      onMouseUp={() => setState("hover")}
      style={{
        ...buttonBase,
        background: state === "pressed" ? pressedBg : state === "hover" ? hoverBg : c.idle,
        color: c.text,
        border: (state === "pressed" ? pressedBorder : state === "hover" ? hoverBorder : c.border) ?? "none",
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
            <tr
              key={i}
              style={{ transition: "background-color 120ms" }}
              onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#f2f7fd"; }}
              onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "transparent"; }}
            >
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

// ---- 以下为从各页面提取的复用件。样式逐字取自原有实例，确保零视觉变化。----

/**
 * 弹窗/提示条的圆形 × 关闭按钮。尺寸与 hover 配色取自 Qt BaseDialog.qml 的关闭按钮
 * （24x24，圆角 12，hover 底色 backgroundGray，hover 文字色变 primary）。
 */
export function ModalCloseButton({ onClick, size = 24, fontSize = "var(--font-h2)" }: {
  onClick: () => void;
  size?: number;
  fontSize?: string;
}) {
  const [hovered, setHovered] = useState(false);
  return (
    <button
      onClick={onClick}
      onMouseEnter={() => setHovered(true)}
      onMouseLeave={() => setHovered(false)}
      style={{
        width: size,
        height: size,
        borderRadius: size / 2,
        border: "none",
        background: hovered ? "var(--bg-gray)" : "transparent",
        color: hovered ? "var(--color-primary)" : "var(--text-label)",
        cursor: "pointer",
        fontSize,
        lineHeight: 1,
        display: "flex",
        alignItems: "center",
        justifyContent: "center",
        padding: 0,
        transition: "background-color 120ms, color 120ms",
        flexShrink: 0,
      }}
    >×</button>
  );
}

/**
 * 弹窗外壳。DomainDetailPage / InstanceDetailPage 里 15 个自造弹窗形状完全一致
 * （固定遮罩 + 白卡 + 20px 粗标题 + × + 右对齐底栏），只有宽度不同。
 */
export function Modal({ open, title, width = 550, onClose, footer, children }: {
  open: boolean;
  title: ReactNode;
  width?: number;
  onClose?: () => void;
  footer?: ReactNode;
  children?: ReactNode;
}) {
  if (!open) return null;
  return (
    <div
      onClick={onClose}
      style={{
        position: "fixed",
        inset: 0,
        background: "rgba(0, 0, 0, 0.5)",
        display: "flex",
        alignItems: "center",
        justifyContent: "center",
        zIndex: 1000,
      }}
    >
      <div
        onClick={(e) => e.stopPropagation()}
        style={{
          width,
          maxHeight: "88vh",
          overflowY: "auto",
          background: "#FFFFFF",
          borderRadius: 8,
          padding: 32,
          boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
          boxSizing: "border-box",
        }}
      >
        <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 24 }}>
          <h2 style={{ fontSize: "20px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>{title}</h2>
          {onClose && <ModalCloseButton onClick={onClose} />}
        </div>
        {children}
        {footer && (
          <div style={{ display: "flex", justifyContent: "flex-end", gap: 12, marginTop: 24 }}>
            {footer}
          </div>
        )}
      </div>
    </div>
  );
}

/** 确认弹窗，替代散落各处的 window.confirm。 */
export function ConfirmDialog({ open, title, message, confirmLabel = "确定", danger, pending, onConfirm, onCancel }: {
  open: boolean;
  title: string;
  message: ReactNode;
  confirmLabel?: string;
  danger?: boolean;
  pending?: boolean;
  onConfirm: () => void;
  onCancel: () => void;
}) {
  return (
    <Modal
      open={open}
      title={title}
      width={440}
      onClose={pending ? undefined : onCancel}
      footer={
        <>
          <Button onClick={onCancel} disabled={pending}>取消</Button>
          <Button variant={danger ? "danger" : "primary"} onClick={onConfirm} disabled={pending}>
            {pending ? "处理中…" : confirmLabel}
          </Button>
        </>
      }
    >
      <div style={{ fontSize: "14px", color: "var(--text-label)", lineHeight: 1.7 }}>{message}</div>
    </Modal>
  );
}

/** 进度条。value 为 null 表示总量未知（不确定态）。 */
export function ProgressBar({ value, height = 8, label }: {
  value: number | null;
  height?: number;
  label?: ReactNode;
}) {
  return (
    <div>
      {label !== undefined && (
        <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 8 }}>
          <span style={{ fontSize: "14px", color: "var(--text-label)" }}>{label}</span>
          <span style={{ fontSize: "14px", color: "var(--text-label)" }}>
            {value === null ? "" : `${value}%`}
          </span>
        </div>
      )}
      <div style={{ width: "100%", height, borderRadius: height / 2, background: "#f0f0f0", overflow: "hidden" }}>
        <div style={{
          width: value === null ? "100%" : `${value}%`,
          height: "100%",
          borderRadius: height / 2,
          background: "var(--color-primary)",
          opacity: value === null ? 0.35 : 1,
          transition: "width 300ms ease-in-out",
        }} />
      </div>
    </div>
  );
}

/**
 * 表格单元格省略文本：默认按列的实际渲染宽度自适应省略（内容装得下就整条显示，
 * 装不下才截断），只有显式传了 beforeChars/afterChars 才改用固定字符数从中间截断
 * （如 "A178…0065"，两端各留几位方便辨认同一条 ID——用于列宽再怎么调也放不下
 * 全文的场景）。两种模式都把完整值放进 title，悬停可见全文。
 *
 * minWidth: 0 是必须的：这些格子是 flex 子项，flex 子项默认 min-width: auto，
 * 会按内容撑开、无视 flex-shrink，text-overflow 就永远等不到触发的机会。
 */
export function EllipsisText({ value, beforeChars, afterChars, style }: {
  value: string;
  beforeChars?: number;
  afterChars?: number;
  style?: CSSProperties;
}) {
  const fixed = beforeChars !== undefined && afterChars !== undefined;
  return (
    <div
      title={value}
      style={{
        minWidth: 0,
        overflow: "hidden",
        textOverflow: fixed ? "clip" : "ellipsis",
        whiteSpace: "nowrap",
        ...style,
      }}
    >
      {fixed ? truncateMiddle(value, beforeChars, afterChars) : value}
    </div>
  );
}

export interface GridTableColumn<T> {
  key: string;
  title: string;
  /** 该列内容的最大宽度（如 "320px"），超出后交给省略号处理；不传则不设上限，
   * 贴合本列最宽的那格内容。注意这是单元格上的 max-width，不是 grid 轨道尺寸——
   * 轨道本身恒为 max-content，见下方函数注释。 */
  width?: string;
  align?: "left" | "center" | "right";
  /** 纯文本列：按列宽自适应省略（装得下就整条显示），悬停可见全文。 */
  value?: (row: T) => string;
  /** 自定义列（徽标、按钮等），原样渲染，不做省略处理。 */
  render?: (row: T) => ReactNode;
}

/**
 * 用 CSS Grid 铺的表格：表头和所有数据行是同一个 grid 容器里的子项，浏览器按
 * "每一列里最宽的那格内容" 统一计算列宽，表头与数据行的列边界因此天然对齐；
 * 列间距用 justify-content: space-between 撑开，多出来的空间均分进每一道列
 * 间隙，而不是分给某一列内部；gap 参数只是这道间隙的下限（内容本身已经撑满
 * 时不会挤到一起）。
 *
 * 轨道尺寸函数固定用 max-content，不能按列传 minmax(0, Npx) 之类的显式上限——
 * CSS Grid 的 Maximize Tracks 步骤会在对齐（justify-content）生效前，把任何
 * 带定长 max 的轨道抢先撑到那个上限，哪怕该列实际内容很短，抢走的空间不再进入
 * 各列间隙，导致有上限的列被强行拉宽、其余列反而挤在一起（表头间距肉眼可见不
 * 均，行少或为空时最明显）。要限制某列过长内容（如文件路径）的宽度，改在该列
 * 单元格自身设 max-width——它会正确地把该单元格对 max-content 轨道尺寸的贡献
 * 钳制在上限内，短内容仍贴合自身宽度，长内容按 max-width 截断走省略号，不会
 * 抢占本该分给各列间隙的空间。
 */
export function GridTable<T>({ columns, rows, rowKey, gap = 24, style }: {
  columns: GridTableColumn<T>[];
  rows: T[];
  rowKey: (row: T, index: number) => string | number;
  gap?: number;
  style?: CSSProperties;
}) {
  // 行 hover 底色，对应 Qt 端表格行的 hovered ? "#f2f7fd" : "transparent"。
  //
  // 曾经用一个跨列的 position:absolute 背景条 + 显式 grid-row 行号定位来做"整行
  // 无缝高亮"，结果两次踩坑：(1) 只给 grid-row 起始行、不给结束行时，缺省的
  // auto 结束边会退化成网格容器的内边距边缘，背景条铺满了整张表剩余空间；
  // (2) 即使起止都给了显式行号，浏览器仍可能因为这个 abspos 子项引入新的隐式
  // 行，把后面的数据行整体往下顶出一条空白行。这两个坑都是 CSS Grid 对
  // "绝对定位子项是否参与行/列生成"的实现细节，太不可控。
  //
  // 现在改用 box-shadow 在每个单元格左右各"复制"一份不带模糊、偏移量等于半个
  // 列间距的阴影（如 12px 0 0 color / -12px 0 0 color）：box-shadow 纯属绘制，
  // 完全不参与布局盒尺寸计算，因此不会影响 max-content 列宽算法；偏移量正好是
  // 半个 columnGap，相邻两格各自的阴影在列间距正中点严丝合缝地拼上，看起来和
  // 整行着色一样连续，同时上下不会溢出（未设置纵向偏移/扩散）不会污染相邻行。
  const [hoveredRow, setHoveredRow] = useState(-1);
  const halfGap = gap / 2;
  const cellStyle = (c: GridTableColumn<T>, rowIndex?: number): CSSProperties => {
    const hovered = rowIndex !== undefined && hoveredRow === rowIndex;
    return {
      minWidth: 0,
      maxWidth: c.width,
      textAlign: c.align ?? "left",
      padding: "11px 0",
      boxShadow: hovered ? `${halfGap}px 0 0 #f2f7fd, -${halfGap}px 0 0 #f2f7fd` : "none",
      transition: "box-shadow 120ms",
    };
  };
  return (
    <div style={{
      display: "grid",
      gridTemplateColumns: columns.map(() => "max-content").join(" "),
      justifyContent: "space-between",
      columnGap: gap,
      rowGap: 0,
      padding: "0 16px",
      ...style,
    }}>
      {columns.map((c) => (
        <div key={`h-${c.key}`} style={{ ...cellStyle(c), fontSize: "14px", color: "#314158", fontWeight: 550, whiteSpace: "nowrap", overflow: "hidden", textOverflow: "ellipsis" }}>
          {c.title}
        </div>
      ))}
      <div style={{ gridColumn: "1 / -1", height: 1, background: "#e8e8e8" }} />
      {rows.map((row, i) => (
        <Fragment key={rowKey(row, i)}>
          {columns.map((c) => (
            <div
              key={c.key}
              style={cellStyle(c, i)}
              onMouseEnter={() => setHoveredRow(i)}
              onMouseLeave={() => setHoveredRow(-1)}
            >
              {c.value
                ? <EllipsisText value={c.value(row)} style={{ fontSize: "14px", color: "var(--text-label)" }} />
                : c.render?.(row)}
            </div>
          ))}
          <div style={{ gridColumn: "1 / -1", height: 1, background: "#f0f0f0" }} />
        </Fragment>
      ))}
    </div>
  );
}

/** 分页数字：hover 底色/边框取自 Qt PaginationControl.qml（hover #e3f2fd，选中态边框/hover 态字色 #1b5fa8）。 */
function PageNumber({ n, current, onChange }: { n: number; current: boolean; onChange: (page: number) => void }) {
  const [hovered, setHovered] = useState(false);
  return (
    <span
      onClick={() => onChange(n)}
      onMouseEnter={() => setHovered(true)}
      onMouseLeave={() => setHovered(false)}
      style={{
        padding: "4px 10px",
        background: current ? "var(--color-primary)" : hovered ? "#e3f2fd" : "transparent",
        color: current ? "#fff" : hovered ? "#1b5fa8" : "var(--text-label)",
        borderRadius: 4,
        cursor: "pointer",
        border: current ? "none" : "1px solid #e8e8e8",
        transition: "background-color 120ms, color 120ms",
      }}
    >{n}</span>
  );
}

/** 分页条。原本在 DomainDetailPage / MessagesPage 里有 4 份完全相同的实现。 */
export function Pagination({ page, pageCount, onChange }: {
  page: number;
  pageCount: number;
  onChange: (page: number) => void;
}) {
  if (pageCount <= 1) return null;
  return (
    <div style={{ display: "flex", justifyContent: "center", marginTop: 16 }}>
      <div style={{ display: "flex", gap: 4, fontSize: "14px", alignItems: "center" }}>
        {Array.from({ length: pageCount }, (_, i) => (
          <PageNumber key={i} n={i + 1} current={page === i + 1} onChange={onChange} />
        ))}
      </div>
    </div>
  );
}

/**
 * Toast 的圆形 × 关闭按钮。Qt 端没有 toast 这类组件，故沿用 ModalCloseButton
 * 同款尺寸/交互（24x24 圆角，hover 变底色），底色改用 currentColor 的低透明度叠加，
 * 以适配成功/错误两种提示条各自的文字色。
 */
function ToastCloseButton({ onClick }: { onClick: () => void }) {
  const [hovered, setHovered] = useState(false);
  return (
    <button
      onClick={onClick}
      onMouseEnter={() => setHovered(true)}
      onMouseLeave={() => setHovered(false)}
      style={{
        width: 24,
        height: 24,
        borderRadius: 12,
        border: "none",
        background: hovered ? "rgba(0,0,0,0.08)" : "transparent",
        cursor: "pointer",
        fontSize: "18px",
        color: "inherit",
        lineHeight: 1,
        display: "flex",
        alignItems: "center",
        justifyContent: "center",
        padding: 0,
        transition: "background-color 120ms",
        flexShrink: 0,
      }}
    >×</button>
  );
}

/**
 * 轻量提示条。接真实接口后每个变更都可能失败，必须有地方显示后端返回的 message，
 * 而不是像原来那样只改本地 state、永远"成功"。
 */
export function Toast({ message, kind = "error", onClose }: {
  message: string;
  kind?: "error" | "success";
  onClose?: () => void;
}) {
  if (!message) return null;
  const palette = kind === "success"
    ? { bg: "#f0f9f4", border: "#b7e0c7", text: "#1a7f45" }
    : { bg: "var(--bg-error, #fef2f2)", border: "var(--border-error, #fecaca)", text: "var(--text-error, #b91c1c)" };
  return (
    <div
      style={{
        position: "fixed",
        top: 24,
        left: "50%",
        transform: "translateX(-50%)",
        zIndex: 2000,
        display: "flex",
        alignItems: "center",
        gap: 12,
        maxWidth: 560,
        padding: "12px 16px",
        borderRadius: 8,
        background: palette.bg,
        border: `1px solid ${palette.border}`,
        color: palette.text,
        fontSize: "14px",
        boxShadow: "0 4px 20px rgba(0,0,0,0.10)",
      }}
    >
      <span style={{ flex: 1 }}>{message}</span>
      {onClose && <ToastCloseButton onClick={onClose} />}
    </div>
  );
}
