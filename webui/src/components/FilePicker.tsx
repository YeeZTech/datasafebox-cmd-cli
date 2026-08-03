import { useCallback, useEffect, useState } from "react";
import { DirEntry, DirListing, fsApi } from "../api/client";
import { errorText } from "../api/useAsyncAction";
import { Button, Modal } from "./ui";

// 服务端文件选择器。
//
// 浏览器的 <input type=file> 只拿得到文件名，拿不到路径，而加密/导入/导出/白名单
// 全部按**绝对路径**工作——这正是"点加密就开始加密、且与实际选的文件不符"的根因。
// 这里改为浏览 dvagentd 所在主机的真实目录树，选出的就是那台机器上的绝对路径。

export function ServerFilePicker({
  open,
  mode = "file",
  title,
  filter,
  initialPath,
  confirmLabel = "选择",
  onPick,
  onClose,
}: {
  open: boolean;
  /** file：选文件；directory：选目录（列表里只显示目录）。 */
  mode?: "file" | "directory";
  title?: string;
  /** 后缀过滤，如 ".sealed"。不区分大小写，且对目录不生效。 */
  filter?: string;
  initialPath?: string;
  confirmLabel?: string;
  onPick: (path: string) => void;
  onClose: () => void;
}) {
  const [listing, setListing] = useState<DirListing | null>(null);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState("");
  const [showHidden, setShowHidden] = useState(false);
  const [selected, setSelected] = useState<DirEntry | null>(null);
  // 深层目录逐级点太慢，留一个手输路径的入口。
  const [pathInput, setPathInput] = useState("");

  const load = useCallback(
    async (path?: string) => {
      setLoading(true);
      setError("");
      try {
        const result = await fsApi.list({
          path,
          hidden: showHidden,
          dirsOnly: mode === "directory",
          filter: mode === "directory" ? undefined : filter,
        });
        setListing(result);
        setPathInput(result.path);
        setSelected(null);
      } catch (e) {
        setError(errorText(e));
      } finally {
        setLoading(false);
      }
    },
    [filter, mode, showHidden],
  );

  useEffect(() => {
    if (!open) return;
    void load(initialPath);
    // initialPath 只在打开时生效；之后由用户的浏览操作驱动。
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [open, showHidden]);

  if (!open) return null;

  // 目录模式选的是"当前所在目录"，文件模式选的是"选中的那一行"。
  const confirmPath = mode === "directory" ? (selected?.path ?? listing?.path ?? "") : (selected?.path ?? "");
  const breadcrumb = listing?.path ?? "";

  return (
    <Modal
      open={open}
      title={title ?? (mode === "directory" ? "选择目录" : "选择文件")}
      width={680}
      onClose={onClose}
      footer={
        <>
          <Button onClick={onClose}>取消</Button>
          <Button variant="primary" disabled={!confirmPath} onClick={() => { onPick(confirmPath); onClose(); }}>
            {confirmLabel}
          </Button>
        </>
      }
    >
      {/* 路径栏：既是面包屑也是手输入口 */}
      <div style={{ display: "flex", gap: 8, marginBottom: 12 }}>
        <input
          value={pathInput}
          onChange={(e) => setPathInput(e.target.value)}
          onKeyDown={(e) => { if (e.key === "Enter") void load(pathInput); }}
          placeholder="输入绝对路径后回车"
          style={{
            flex: 1, height: 36, padding: "0 12px", borderRadius: 4,
            border: "1px solid var(--border-field, #d9d9d9)", fontSize: "13px",
            color: "var(--text-label)", outline: "none", boxSizing: "border-box",
            fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace",
          }}
        />
        <Button onClick={() => void load(pathInput)}>跳转</Button>
        <Button onClick={() => void load(listing?.parent || "/")} disabled={!listing?.parent}>上级</Button>
      </div>

      <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 8 }}>
        <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>
          {loading ? "加载中…" : breadcrumb}
        </span>
        <label style={{ fontSize: "12px", color: "var(--text-caption)", display: "flex", alignItems: "center", gap: 6, cursor: "pointer" }}>
          <input type="checkbox" checked={showHidden} onChange={(e) => setShowHidden(e.target.checked)} />
          显示隐藏文件
        </label>
      </div>

      {error && (
        <div style={{
          padding: "10px 12px", marginBottom: 12, borderRadius: 4,
          background: "var(--bg-error, #fef2f2)", color: "var(--text-error, #b91c1c)", fontSize: "13px",
        }}>{error}</div>
      )}

      {/* 截断必须明说，不能让用户以为"这里就这么多文件" */}
      {listing?.truncated && (
        <div style={{
          padding: "8px 12px", marginBottom: 12, borderRadius: 4,
          background: "#fffbe6", color: "#874d00", fontSize: "12px",
        }}>该目录文件过多，仅显示前 2000 项。请用上方路径栏直接定位。</div>
      )}

      <div style={{ height: 360, overflowY: "auto", border: "1px solid var(--border-separator, #e8e8e8)", borderRadius: 4 }}>
        {(listing?.entries.length ?? 0) === 0 && !loading ? (
          <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)", fontSize: "13px" }}>
            该目录下没有可选项
          </div>
        ) : (
          listing?.entries.map((entry) => {
            const isSelected = selected?.path === entry.path;
            return (
              <div
                key={entry.path}
                onClick={() => setSelected(entry)}
                onDoubleClick={() => { if (entry.isDir) void load(entry.path); }}
                style={{
                  display: "flex", alignItems: "center", gap: 10,
                  padding: "8px 12px", cursor: "pointer", fontSize: "13px",
                  background: isSelected ? "#E8F0FE" : "transparent",
                  color: entry.readable ? "var(--text-label)" : "#b0b0b0",
                  borderBottom: "1px solid var(--border-separator, #f2f2f2)",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { if (!isSelected) e.currentTarget.style.backgroundColor = "#f2f7fd"; }}
                onMouseLeave={(e) => { if (!isSelected) e.currentTarget.style.backgroundColor = "transparent"; }}
              >
                <span style={{ width: 18 }}>{entry.isDir ? "📁" : "📄"}</span>
                <span style={{ flex: 1, wordBreak: "break-all" }}>
                  {entry.name}
                  {entry.isSymlink && (
                    <span style={{ marginLeft: 6, fontSize: "11px", color: "var(--text-caption)" }}>软链</span>
                  )}
                </span>
                <span style={{ width: 90, textAlign: "right", color: "var(--text-caption)", fontSize: "12px" }}>
                  {entry.sizeText}
                </span>
                <span style={{ width: 150, textAlign: "right", color: "var(--text-caption)", fontSize: "12px" }}>
                  {entry.modifiedAtText}
                </span>
              </div>
            );
          })
        )}
      </div>

      <div style={{ marginTop: 12, fontSize: "12px", color: "var(--text-caption)", wordBreak: "break-all" }}>
        {mode === "directory" ? "将使用目录：" : "已选择："}
        <span style={{ fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace" }}>
          {confirmPath || "（未选择）"}
        </span>
      </div>
      <div style={{ marginTop: 6, fontSize: "12px", color: "var(--text-caption)" }}>
        双击目录进入{mode === "file" ? "，单击文件选中" : ""}。此处浏览的是数据安全柜服务所在主机上的文件。
      </div>
    </Modal>
  );
}
