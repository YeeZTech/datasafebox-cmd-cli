// 基础组件，对应 Qt 端 Components/ 下的 BaseButton / Card / StatusBadge / EmptyState。
// 形状与尺寸取自 Qt：按钮高 36 圆角 8，卡片圆角 14 内边距 24，徽标圆角 6。
import { Fragment, forwardRef, useEffect, useState } from "react";
import type { CSSProperties, MouseEventHandler, ReactNode } from "react";
import { useT } from "../i18n";
import { truncateMiddle } from "../utils/format";
import { useStatusText, type Status, type StatusKey } from "../utils/status";

/**
 * 圆形图标按钮的 hover/pressed 底色。hover 统一使用浅蓝色，pressed 略深。用于弹窗 ×
 * 等图标按钮，行内 style 无法写 :hover，故用 onMouseEnter/Leave/Down/Up
 * 直接改 DOM style（与 Sidebar.tsx 里创建按钮的既有写法一致）。
 */
export function iconButtonHoverHandlers(hoverBg = "#E8F0FE", pressedBg = "#D0E0FA") {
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
  // 内容用 flex 居中：children 为「图标 + 文字」（如删除按钮）时，svg 默认
  // vertical-align: baseline 会和文字错位，纯文字场景下与原来的 text-align:
  // center 视觉上一致。
  display: "inline-flex",
  alignItems: "center",
  justifyContent: "center",
  gap: 6,
};

// 三态背景色，逐值取自 Qt BaseButton.qml 的 color: { ... mouseArea.pressed / containsMouse ... }。
const variantColors: Record<ButtonVariant, { idle: string; hover: string; pressed: string; text: string; border?: string }> = {
  primary: { idle: "var(--color-primary)", hover: "var(--color-primary-hover)", pressed: "var(--color-primary-pressed)", text: "var(--color-primary-text)" },
  secondary: { idle: "var(--btn-secondary-default)", hover: "var(--btn-secondary-hover)", pressed: "var(--btn-secondary-pressed)", text: "var(--text-label)", border: "1px solid var(--border-field)" },
  danger: { idle: "var(--btn-danger)", hover: "var(--btn-danger-hover)", pressed: "var(--btn-danger-pressed)", text: "#fff" },
};

export function Button({ variant = "secondary", accent, disabled, onClick, children, type, title }: {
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
  /** disabled 时的原生 hover 提示，对应 Qt 端置灰按钮的 HintTooltip。 */
  title?: string;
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
      title={title}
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

/**
 * 状态徽标：颜色由 tokens.css 里的 .badge[data-status=...] 提供，与 Qt 色板一致。
 *
 * 收的是 utils/status.ts 的 Status（语义 key + 原始码）而不是中文文案——
 * data-status 要跟着 key 走，否则英文界面下 CSS 一条也匹配不上。
 */
export function StatusBadge({ status }: { status: Status }) {
  const statusText = useStatusText();
  return (
    <span
      className="badge"
      data-status={status.key}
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
      {statusText(status)}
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
 * （24x24，圆角 12，hover 底色浅蓝，hover 文字色变 primary）。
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
        background: hovered ? "#E8F0FE" : "transparent",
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

/**
 * 详情弹窗/表格共用的状态配色：待审核/已授权/已拒绝等，取自 Qt Colors.qml 的
 * statusColors。DomainDetailPage 与 InstanceDetailPage 的审核类表格、详情弹窗
 * 都从这一份取色，保证同一状态在两个页面里颜色一致。
 */
export const DIALOG_STATUS_COLORS: Record<StatusKey, { bg: string; border: string; text: string }> = {
  pending: { bg: "#fef3c6", border: "#fee685", text: "#bb4d00" },
  approved: { bg: "#dcfce7", border: "#b9f8cf", text: "#008236" },
  rejected: { bg: "#ffe2e2", border: "#ffc9c9", text: "#c10007" },
  createFailed: { bg: "#ffe2e2", border: "#ffc9c9", text: "#c10007" },
  normal: { bg: "#dcfce7", border: "#b9f8cf", text: "#008236" },
  running: { bg: "#dcfce7", border: "#b9f8cf", text: "#008236" },
  closed: { bg: "#f1f5f9", border: "#e2e8f0", text: "#314158" },
  suspended: { bg: "#ffe2e2", border: "#ffc9c9", text: "#c10007" },
  ended: { bg: "#f1f5f9", border: "#e2e8f0", text: "#314158" },
  paused: { bg: "#f1f5f9", border: "#e2e8f0", text: "#314158" },
  expired: { bg: "#f1f5f9", border: "#e2e8f0", text: "#314158" },
  // 未知状态码走终态灰。写成 Record<StatusKey, …> 而不是 Record<string, …>：
  // StatusKey 再加一个成员时，tsc 会逼着这里补上配色，不会静默落到兜底色。
  unknown: { bg: "#f1f5f9", border: "#e2e8f0", text: "#314158" },
};
export const DIALOG_INSTANCE_AUTHORIZED_COLOR = { bg: "#dbeafe", border: "#bedbff", text: "#1447e6" };

/** 状态徽标：26px 高、圆角 8、无小圆点，取自 Qt BaseDialog 系弹窗内联样式。 */
export function DialogStatusBadge({ status, instance }: { status: Status; instance?: boolean }) {
  const statusText = useStatusText();
  const c = (instance && status.key === "approved")
    ? DIALOG_INSTANCE_AUTHORIZED_COLOR
    : DIALOG_STATUS_COLORS[status.key];
  return (
    <span style={{
      display: "inline-flex", alignItems: "center", justifyContent: "center",
      height: 26, padding: "0 9px", borderRadius: 8, fontSize: "14px", fontWeight: 500,
      background: c.bg, border: `1px solid ${c.border}`, color: c.text, whiteSpace: "nowrap",
    }}>{statusText(status)}</span>
  );
}

/** 确认弹窗，替代散落各处的 window.confirm。 */
export function ConfirmDialog({ open, title, message, confirmLabel, danger, pending, onConfirm, onCancel }: {
  open: boolean;
  title: string;
  message: ReactNode;
  confirmLabel?: string;
  danger?: boolean;
  pending?: boolean;
  onConfirm: () => void;
  onCancel: () => void;
}) {
  const t = useT();
  // 默认文案不能再写在参数默认值里——那是函数签名，取不到 hook。
  const confirmText = confirmLabel ?? t("common.ok");
  return (
    <Modal
      open={open}
      title={title}
      width={440}
      onClose={pending ? undefined : onCancel}
      footer={
        <>
          <Button onClick={onCancel} disabled={pending}>{t("common.cancel")}</Button>
          <Button variant={danger ? "danger" : "primary"} onClick={onConfirm} disabled={pending}>
            {pending ? t("common.processing") : confirmText}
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
      <div style={{ position: "relative", width: "100%", height, borderRadius: height / 2, background: "#f0f0f0", overflow: "hidden" }}>
        {value === null ? (
          // 总量未知时不知道该填多满——填一段固定长度的色块，让它来回滑动，
          // 才看得出"仍在跑"而不是卡住了（此前是静止的半透明满宽色块，观感等同冻结）。
          <div className="progress-bar-indeterminate" style={{
            position: "absolute",
            top: 0,
            bottom: 0,
            width: "40%",
            borderRadius: height / 2,
            background: "var(--color-primary)",
          }} />
        ) : (
          <div style={{
            width: `${value}%`,
            height: "100%",
            borderRadius: height / 2,
            background: "var(--color-primary)",
            transition: "width 300ms ease-in-out",
          }} />
        )}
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

/** 未声明 width 的列的宽度上限。列宽永远贴合内容，这只是内容特别长时的截断点：
 * 没有这道上限，一条超长的命令行或路径会把本该均分进各道列间隙的空间全抢走，
 * 表头看上去就又是"有的挤成一团、有的隔着半屏"。 */
const DEFAULT_COLUMN_MAX = "240px";

export interface GridTableColumn<T> {
  key: string;
  title: string;
  /** 该列的宽度上限（如 "320px"），内容超出后交给省略号处理；不传则用
   * DEFAULT_COLUMN_MAX。注意这是上限不是列宽：内容短的时候列只占内容那么宽，
   * 富余空间一律进列间隙，见下方函数注释。 */
  width?: string;
  align?: "left" | "center" | "right";
  /** 纯文本列：按列宽自适应省略（装得下就整条显示），悬停可见全文。 */
  value?: (row: T) => string;
  /** 自定义列（徽标、按钮等），原样渲染，不做省略处理。 */
  render?: (row: T) => ReactNode;
}

/**
 * 用 CSS Grid 铺的表格：表头和所有数据行是同一个 grid 容器里的子项，浏览器按
 * "每一列里最宽的那格内容" 统一计算列宽，表头与数据行的列边界因此天然对齐。
 *
 * 轨道尺寸函数一律用 fit-content(上限)，这是同时满足"列间距均衡"和"绝不撑宽页面"
 * 的唯一写法，两个失败过的写法都别再试：
 *   * 纯 max-content（只在单元格上加 max-width 限宽）：某些列的轨道不受上限约束，
 *     一条长路径就能把整个表撑到比容器还宽，页面横向溢出。
 *   * minmax(0, 320px) 这类带定长 max 的轨道：CSS Grid 的 Maximize Tracks 步骤会在
 *     对齐（justify-content）生效前，把任何带定长 max 的轨道抢先撑到那个上限，哪怕
 *     该列内容很短——于是"路径"列固定占满 320px，文字只占前半截，后半截是死白，
 *     抢走的空间也不再进入各列间隙，剩下的列反而挤在一起。
 * fit-content(N) 的增长上限是 min(内容宽, N)：内容短就只占内容那么宽，内容长就在 N
 * 处截断（EllipsisText 出省略号并保留 title），任何情况下都不会超过 N。轨道吃饱之后
 * 剩下的富余空间由 justify-content: space-between 均分进每一道列间隙，而不是分给某
 * 一列内部，各列间距因此天然一致；gap 参数只是这道间隙的下限。
 *
 * 容器装不下时也不会溢出：单元格的 min-width: 0 让轨道基准尺寸为 0，Maximize Tracks
 * 把可用空间"均分"给各轨道、到各自上限即冻结，短列先吃饱、长列分摊余下的，超出部分
 * 走省略号。窄屏下由外层滚动容器承接 minWidth，滚动范围只在表格内部。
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
  // 曾经在每个单元格上用 box-shadow 左右各"复制"一份半个列间距宽的阴影来拼出整
  // 行底色，两处都不成立：(1) 外阴影只画在 border-box 之外（规范要求阴影在元素
  // 自身盒子区域内被裁掉），而单元格本身没有背景色，画面上就只剩每列左右各一条
  // 色带、列内容处反而是白的；(2) justify-content: space-between 会把富余空间摊
  // 进各道列间隙，真实间隙远大于 gap（gap 只是下限），半个 gap 的偏移量根本接不上。
  //
  // 改回"整行一条底色"，但不再用 position:absolute（旧实现的坑：缺省的 auto 结束
  // 边会让背景条铺满全表；abspos 子项还可能引入隐式行把数据行顶下去）。现在底色条
  // 就是一个普通 grid 子项：gridColumn 跨 1 / -1（含被 space-between 撑开的列间隙），
  // 与本行单元格显式落在同一 grid 行，因此天生等高、连续。两个前提必须一起满足：
  //   * 一旦有子项写了显式行号，就得给所有子项都写显式行号——自动放置算法会绕开
  //     已被占用的格子，只给一部分子项定位会把单元格整体挤到下一行；
  //   * 底色条要排在同行单元格之前——网格子项按文档顺序绘制（等同 inline-block 的
  //     Z 轴规则），排在前面才垫在底下，不需要 position/z-index。
  // 空底色条对 max-content 列宽算法没有影响（跨列子项的贡献按 0 摊给各列）。
  const [hoveredRow, setHoveredRow] = useState(-1);
  // 离开时只清掉自己那一行：指针从单元格移到列间隙（底色条）时会先 mouseleave
  // 再 mouseenter，无条件清零会把刚设上的行号又抹掉。
  const hoverProps = (i: number) => ({
    onMouseEnter: () => setHoveredRow(i),
    onMouseLeave: () => setHoveredRow((prev) => (prev === i ? -1 : prev)),
  });
  // 表格自身的左右内边距。底色条和分隔线都用等值负外边距抵消掉它，铺满整个表宽，
  // 文字则保持这段留白——即底色条左右边界与分隔线严丝合缝对齐。
  const padX = 16;
  const fullWidthStyle: CSSProperties = { gridColumn: "1 / -1", marginLeft: -padX, marginRight: -padX };
  const cellStyle = (c: GridTableColumn<T>, gridRow: number): CSSProperties => ({
    gridRow,
    minWidth: 0,
    maxWidth: c.width,
    textAlign: c.align ?? "left",
    padding: "11px 0",
  });
  return (
    <div style={{ maxWidth: "100%", overflowX: "auto" }}>
      <div style={{
        display: "grid",
        gridTemplateColumns: columns
          .map((column) => `fit-content(${column.width ?? DEFAULT_COLUMN_MAX})`)
          .join(" "),
        // 富余空间均分进各道列间隙（而不是塞进某一列内部），见上方函数注释。
        justifyContent: "space-between",
        width: "100%",
        minWidth: "720px",
        columnGap: gap,
        rowGap: 0,
        padding: `0 ${padX}px`,
        boxSizing: "border-box",
        ...style,
      }}>
      {/* 显式行号：表头占第 1 行，表头分隔线第 2 行，第 i 条数据占第 3 + 2i 行、
          它下面的分隔线占第 4 + 2i 行。 */}
      <div style={{ ...fullWidthStyle, gridRow: 1, background: "#f8fafc" }} />
      {columns.map((c, j) => (
        <div key={`h-${c.key}`} style={{ ...cellStyle(c, 1), gridColumn: j + 1, fontSize: "14px", color: "#314158", fontWeight: 550, whiteSpace: "nowrap", overflow: "hidden", textOverflow: "ellipsis" }}>
          {c.title}
        </div>
      ))}
      <div style={{ ...fullWidthStyle, gridRow: 2, height: 1, background: "#e8e8e8" }} />
      {rows.map((row, i) => {
        const gridRow = 3 + 2 * i;
        return (
          <Fragment key={rowKey(row, i)}>
            <div
              style={{
                ...fullWidthStyle,
                gridRow,
                background: hoveredRow === i ? "#f2f7fd" : "transparent",
                transition: "background-color 120ms",
              }}
              {...hoverProps(i)}
            />
            {columns.map((c, j) => (
              <div
                key={c.key}
                style={{ ...cellStyle(c, gridRow), gridColumn: j + 1 }}
                {...hoverProps(i)}
              >
                {c.value
                  ? <EllipsisText value={c.value(row)} style={{ fontSize: "14px", color: "var(--text-label)" }} />
                  : c.render?.(row)}
              </div>
            ))}
            <div style={{ ...fullWidthStyle, gridRow: gridRow + 1, height: 1, background: "#f0f0f0" }} />
          </Fragment>
        );
      })}
      </div>
    </div>
  );
}

/**
 * 页码可见范围：逐值对应 Qt PaginationControl.qml 的 getVisiblePages()。
 * 总页数 <=7 时全部展示；否则按当前页位置截断为「前 5 + … + 末页」/
 * 「首页 + … + 后 5」/「首页 + … + 当前页前后各一 + … + 末页」三种形态之一。
 */
function getVisiblePages(page: number, pageCount: number): (number | "...")[] {
  if (pageCount <= 7) {
    return Array.from({ length: pageCount }, (_, i) => i + 1);
  }
  if (page <= 4) {
    return [1, 2, 3, 4, 5, "...", pageCount];
  }
  if (page >= pageCount - 3) {
    return [1, "...", pageCount - 4, pageCount - 3, pageCount - 2, pageCount - 1, pageCount];
  }
  return [1, "...", page - 1, page, page + 1, "...", pageCount];
}

/**
 * 分页数字：22x22 方块，逐值取自 Qt PaginationControl.qml——选中态白底 + 蓝边
 * （#1b5fa8）+ 蓝字，未选中态白底灰边（#dfe3e8）+ 深灰字（#212b36），
 * hover 态浅蓝底（#e3f2fd）+ 蓝字，按下态蓝底白字。
 */
function PageNumber({ n, current, onChange }: { n: number; current: boolean; onChange: (page: number) => void }) {
  const [state, setState] = useState<"idle" | "hover" | "pressed">("idle");
  const background = state === "pressed" ? "#1b5fa8" : state === "hover" ? "#e3f2fd" : "#ffffff";
  const color = state === "pressed" ? "#ffffff" : current || state === "hover" ? "#1b5fa8" : "#212b36";
  return (
    <span
      onClick={() => onChange(n)}
      onMouseEnter={() => setState("hover")}
      onMouseLeave={() => setState("idle")}
      onMouseDown={() => setState("pressed")}
      onMouseUp={() => setState("hover")}
      style={{
        display: "inline-flex",
        alignItems: "center",
        justifyContent: "center",
        width: 22,
        height: 22,
        borderRadius: 3,
        border: `1px solid ${current ? "#1b5fa8" : "#dfe3e8"}`,
        background,
        color,
        fontSize: 12,
        cursor: "pointer",
        transition: "background-color 120ms, color 120ms",
      }}
    >{n}</span>
  );
}

function PageEllipsis() {
  return (
    <span style={{
      display: "inline-flex", alignItems: "center", justifyContent: "center",
      width: 22, height: 22, fontSize: 12, color: "#212b36",
    }}>...</span>
  );
}

/** 上/下一页箭头：无边框，hover 浅蓝底、按下蓝底白字，到边界时置灰不可点。 */
function PageArrow({ direction, disabled, onClick }: { direction: "prev" | "next"; disabled: boolean; onClick: () => void }) {
  const [state, setState] = useState<"idle" | "hover" | "pressed">("idle");
  const background = !disabled && state === "pressed" ? "#1b5fa8" : !disabled && state === "hover" ? "#e3f2fd" : "transparent";
  const color = disabled ? "#919eab" : state === "pressed" ? "#ffffff" : state === "hover" ? "#1b5fa8" : "#314158";
  return (
    <span
      onClick={() => { if (!disabled) onClick(); }}
      onMouseEnter={() => !disabled && setState("hover")}
      onMouseLeave={() => setState("idle")}
      onMouseDown={() => !disabled && setState("pressed")}
      onMouseUp={() => !disabled && setState("hover")}
      style={{
        display: "inline-flex",
        alignItems: "center",
        justifyContent: "center",
        width: 22,
        height: 22,
        borderRadius: 3,
        background,
        color,
        fontSize: 14,
        cursor: disabled ? "default" : "pointer",
        transition: "background-color 120ms, color 120ms",
      }}
    >{direction === "prev" ? "<" : ">"}</span>
  );
}

/**
 * 分页条。原本在 DomainDetailPage / MessagesPage 里有 4 份完全相同的实现，
 * 现逐值对齐桌面端 PaginationControl.qml：前后箭头 + 智能省略号页码。
 */
export function Pagination({ page, pageCount, onChange }: {
  page: number;
  pageCount: number;
  onChange: (page: number) => void;
}) {
  if (pageCount <= 1) return null;
  const visible = getVisiblePages(page, pageCount);
  return (
    <div style={{ display: "flex", justifyContent: "center", marginTop: 16 }}>
      <div style={{ display: "flex", gap: 6, alignItems: "center" }}>
        <PageArrow direction="prev" disabled={page <= 1} onClick={() => onChange(page - 1)} />
        {visible.map((p, i) => (
          p === "..." ? <PageEllipsis key={`e-${i}`} /> : <PageNumber key={p} n={p} current={page === p} onChange={onChange} />
        ))}
        <PageArrow direction="next" disabled={page >= pageCount} onClick={() => onChange(page + 1)} />
      </div>
    </div>
  );
}

/**
 * 轻量提示条。接真实接口后每个变更都可能失败，必须有地方显示后端返回的 message，
 * 而不是像原来那样只改本地 state、永远"成功"。
 * 对齐 Qt 端 archiveToast（main.qml）：不设手动关闭按钮，展示 2000ms 后自动消失。
 */
export function Toast({ message, kind = "error", onClose }: {
  message: string;
  kind?: "error" | "success";
  onClose?: () => void;
}) {
  useEffect(() => {
    if (!message || !onClose) return;
    const timer = setTimeout(onClose, 2000);
    return () => clearTimeout(timer);
  }, [message, onClose]);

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
    </div>
  );
}
