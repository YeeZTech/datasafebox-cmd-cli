import { useEffect, useRef, useState } from "react";
import { NavLink, useLocation, useNavigate } from "react-router-dom";

import type { DomainInfo, InstanceInfo, SessionInfo } from "../api/client";
import { usePreviewMode } from "../state/previewMode";

// 菜单项图标组件
function MenuIcon({ icon }: { icon: string }) {
  const props = { width: 16, height: 16, fill: "none", stroke: "currentColor", strokeWidth: 2, strokeLinecap: "round" as const, strokeLinejoin: "round" as const };
  switch (icon) {
    case "user":
      return <svg {...props} viewBox="0 0 24 24"><path d="M20 21v-2a4 4 0 0 0-4-4H8a4 4 0 0 0-4 4v2" /><circle cx="12" cy="7" r="4" /></svg>;
    case "message":
      return <svg {...props} viewBox="0 0 24 24"><path d="M18 8A6 6 0 0 0 6 8c0 7-3 9-3 9h18s-3-2-3-9" /><path d="M13.73 21a2 2 0 0 1-3.46 0" /></svg>;
    case "setting":
      return <svg {...props} viewBox="0 0 24 24"><circle cx="12" cy="12" r="3" /><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 0 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 0 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 0 1-2.83-2.83l.06-.06A1.65 1.65 0 0 0 4.68 15a1.65 1.65 0 0 0-1.51-1H3a2 2 0 0 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 0 1 2.83-2.83l.06.06A1.65 1.65 0 0 0 9 4.68a1.65 1.65 0 0 0 1-1.51V3a2 2 0 0 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 0 1 2.83 2.83l-.06.06A1.65 1.65 0 0 0 19.4 9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 0 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z" /></svg>;
    case "question":
      return <svg {...props} viewBox="0 0 24 24"><circle cx="12" cy="12" r="10" /><path d="M9.09 9a3 3 0 0 1 5.83 1c0 2-3 3-3 3" /><line x1="12" y1="17" x2="12.01" y2="17" /></svg>;
    case "file":
      return <svg {...props} viewBox="0 0 24 24"><path d="M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z" /><polyline points="14 2 14 8 20 8" /><line x1="16" y1="13" x2="8" y2="13" /><line x1="16" y1="17" x2="8" y2="17" /><polyline points="10 9 9 9 8 9" /></svg>;
    case "logout":
      return <svg {...props} viewBox="0 0 24 24"><path d="M9 21H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h4" /><polyline points="16 17 21 12 16 7" /><line x1="21" y1="12" x2="9" y2="12" /></svg>;
    case "transfer":
      return <svg {...props} viewBox="0 0 24 24"><polyline points="17 1 21 5 17 9" /><path d="M3 11V9a4 4 0 0 1 4-4h14" /><polyline points="7 23 3 19 7 15" /><path d="M21 13v2a4 4 0 0 1-4 4H3" /></svg>;
    default:
      return null;
  }
}

// 菜单项组件
function MenuItem({ icon, label, active, to, onClick, onClose }: { icon: string; label: string; active?: boolean; to?: string; onClick?: () => void; onClose?: () => void }) {
  const navigate = useNavigate();
  const content = (
    <div
      onClick={() => {
        if (onClick) onClick();
        else if (to) navigate(to);
        onClose?.();
      }}
      style={{
        display: "flex",
        alignItems: "center",
        gap: 10,
        height: 36,
        padding: "0 16px",
        cursor: "pointer",
        fontSize: "14px",
        color: active ? "var(--color-primary)" : "var(--text-label)",
        fontWeight: active ? 600 : 400,
        background: active ? "#E8F0FE" : "transparent",
        transition: "background-color 120ms",
      }}
      onMouseEnter={(e) => { if (!active) e.currentTarget.style.backgroundColor = "var(--color-secondary)"; }}
      onMouseLeave={(e) => { if (!active) e.currentTarget.style.backgroundColor = "transparent"; }}
    >
      <span style={{ color: active ? "var(--color-primary)" : "#999", display: "flex" }}>
        <MenuIcon icon={icon} />
      </span>
      {label}
    </div>
  );
  return content;
}

const STATUS_COLORS: Record<string, string> = {
  "运行中": "#00c950",
  "正常": "#00c950",
  "待审核": "#f0b100",
  "已授权": "#0f4c81",
  "已拒绝": "#d4183d",
  "已关闭": "#90a1b9",
  "已结束": "#90a1b9",
  "已停用": "#90a1b9",
  "创建失败": "#d4183d",
  "停用": "#d4183d",
};

function getStatusColor(status: string): string {
  return STATUS_COLORS[status] || "#90a1b9";
}

// 按创建时间由近及远排序（最新的排在最前）。createdAtText 在真实数据和预览
// 演示数据里格式不完全一致（"yyyy-MM-dd HH:mm:ss" vs "yyyy-M-d HH:mm"），
// 但都能被 Date 正确解析，直接比较文本时间戳即可，不依赖各自的数值字段。
function byCreatedAtDesc(a: { createdAtText: string }, b: { createdAtText: string }): number {
  return new Date(b.createdAtText).getTime() - new Date(a.createdAtText).getTime();
}

// 预览模式开关：开启后各页面展示内置演示数据，关闭后从 dvagent 取真实数据。
function PreviewToggle() {
  const [enabled, setEnabled] = usePreviewMode();
  const [hovered, setHovered] = useState(false);
  return (
    <button
      onClick={() => setEnabled(!enabled)}
      onMouseEnter={() => setHovered(true)}
      onMouseLeave={() => setHovered(false)}
      title={enabled ? "预览模式已开启：当前展示演示数据，点击关闭以显示真实环境数据" : "点击开启预览模式，展示内置的演示数据"}
      style={{
        display: "flex",
        alignItems: "center",
        gap: 6,
        border: "none",
        background: hovered ? "#eaf2fb" : "transparent",
        cursor: "pointer",
        padding: "4px 6px",
        margin: "-4px -6px",
        borderRadius: 6,
        transition: "background-color 120ms",
        flexShrink: 0,
      }}
    >
      <span style={{ fontSize: "var(--font-small)", color: enabled ? "var(--color-primary)" : "#999999" }}>
        预览
      </span>
      <span
        style={{
          position: "relative",
          width: 32,
          height: 18,
          borderRadius: 9,
          background: enabled ? "var(--color-primary)" : "#d9d9d9",
          transition: "background-color 150ms",
          flexShrink: 0,
        }}
      >
        <span
          style={{
            position: "absolute",
            top: 2,
            left: enabled ? 16 : 2,
            width: 14,
            height: 14,
            borderRadius: "50%",
            background: "#ffffff",
            transition: "left 150ms",
            boxShadow: "0 1px 2px rgba(0,0,0,0.2)",
          }}
        />
      </span>
    </button>
  );
}

function CollapsibleGroup({
  title,
  icon: Icon,
  children,
  defaultOpen = true,
  scrollable = true,
}: {
  title: string;
  icon?: React.ReactNode;
  children: React.ReactNode;
  defaultOpen?: boolean;
  // 嵌套的子分组（如「归档」）不单独滚动，避免和外层分组的滚动条叠在一起，
  // 显示成两条滚动条；它的内容仍在外层分组的滚动区域内，照样会被裁剪。
  scrollable?: boolean;
}) {
  const [isOpen, setIsOpen] = useState(defaultOpen);
  const [hovered, setHovered] = useState(false);

  return (
    <div>
      <button
        onClick={() => setIsOpen(!isOpen)}
        onMouseEnter={() => setHovered(true)}
        onMouseLeave={() => setHovered(false)}
        style={{
          width: "100%",
          display: "flex",
          alignItems: "center",
          gap: 8,
          padding: "6px 10px",
          background: hovered ? "#eaf2fb" : "none",
          border: "none",
          borderRadius: 4,
          cursor: "pointer",
          color: "var(--text-menu)",
          fontSize: "var(--font-body)",
          fontWeight: 700,
          transition: "background-color 120ms",
        }}
      >
        <span style={{ transition: "transform 0.2s", transform: isOpen ? "rotate(90deg)" : "rotate(0deg)", display: "flex" }}>
          <svg width="10" height="10" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2.5" strokeLinecap="round" strokeLinejoin="round">
            <polyline points="9 18 15 12 9 6" />
          </svg>
        </span>
        {Icon}
        {title}
      </button>
      {isOpen && (
        <div
          className={scrollable ? "thin-scrollbar" : undefined}
          style={{ paddingLeft: 24, ...(scrollable ? { maxHeight: 288, overflowY: "auto" as const } : {}) }}
        >
          {children}
        </div>
      )}
    </div>
  );
}

export default function Sidebar({
  domains,
  instances,
  onLogout,
  session,
  unread,
}: {
  domains: DomainInfo[];
  instances: InstanceInfo[];
  session: SessionInfo | null;
  unread: number;
  onLogout: () => void;
}) {
  const navigate = useNavigate();
  const location = useLocation();
  const [isMenuOpen, setIsMenuOpen] = useState(false);
  const menuRef = useRef<HTMLDivElement>(null);

  // 点击外部关闭下拉菜单
  useEffect(() => {
    if (!isMenuOpen) return;
    function handleClick(e: MouseEvent) {
      if (menuRef.current && !menuRef.current.contains(e.target as Node)) {
        setIsMenuOpen(false);
      }
    }
    document.addEventListener("mousedown", handleClick);
    return () => document.removeEventListener("mousedown", handleClick);
  }, [isMenuOpen]);

  return (
    <aside style={{
      width: "var(--sidebar-width)",
      flexShrink: 0,
      height: "100vh",
      background: "var(--bg-sidebar)",
      borderRight: "1px solid var(--border)",
      padding: 16,
      display: "flex",
      flexDirection: "column",
    }}>
      <div style={{
        display: "flex",
        alignItems: "center",
        justifyContent: "space-between",
        marginBottom: 16,
      }}>
        <div style={{
          color: "var(--color-primary)",
          fontWeight: 700,
          fontSize: "var(--font-h3)",
        }}>
          数据安全柜
        </div>
        <PreviewToggle />
      </div>

      <button
        onClick={() => navigate("/domains/create")}
        style={{
          width: "100%",
          height: 36,
          borderRadius: "var(--radius-button)",
          background: "var(--color-primary)",
          color: "var(--color-primary-text)",
          border: "none",
          cursor: "pointer",
          fontSize: "var(--font-body)",
          fontWeight: 500,
          marginBottom: 16,
          transition: "background-color 120ms",
        }}
        onMouseEnter={(e) => {
          e.currentTarget.style.backgroundColor = "#2A6A9A";
        }}
        onMouseLeave={(e) => {
          e.currentTarget.style.backgroundColor = "var(--color-primary)";
        }}
        onMouseDown={(e) => {
          e.currentTarget.style.backgroundColor = "#063367";
        }}
        onMouseUp={(e) => {
          e.currentTarget.style.backgroundColor = "var(--color-primary)";
        }}
      >
        创建安全域
      </button>

      <nav className="thin-scrollbar" style={{ display: "flex", flexDirection: "column", gap: 4, flex: 1, overflowY: "auto" }}>
        <CollapsibleGroup title="安全域">
          {domains.filter((d) => !d.isArchived).sort(byCreatedAtDesc).map((d) => (
            <NavLink
              key={d.domainCode}
              to={`/domains/${d.domainCode}`}
              className={({ isActive }) => `sidebar-nav-item${isActive ? " active" : ""}`}
              style={({ isActive }) => ({
                display: "flex",
                alignItems: "center",
                gap: 8,
                height: 32,
                padding: "0 10px",
                borderRadius: 4,
                color: isActive ? "var(--color-primary)" : "var(--text-menu)",
                background: isActive ? "var(--color-secondary)" : "transparent",
                fontSize: "var(--font-body)",
                textDecoration: "none",
                fontWeight: isActive ? 600 : 400,
                overflow: "hidden",
                textOverflow: "ellipsis",
                whiteSpace: "nowrap",
              })}
            >
              <span
                style={{
                  width: 6,
                  height: 6,
                  borderRadius: "50%",
                  flexShrink: 0,
                  background: getStatusColor(d.statusText),
                }}
              />
              <span title={d.domainName} style={{ overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>
                {d.domainName}
              </span>
            </NavLink>
          ))}

          {/* 归档子分组 - 仅当有归档时显示 */}
          {domains.filter((d) => d.isArchived).length > 0 && (
            <CollapsibleGroup title="归档" defaultOpen={false} scrollable={false}>
              {domains.filter((d) => d.isArchived).sort(byCreatedAtDesc).map((d) => (
                <NavLink
                  key={d.domainCode}
                  to={`/domains/${d.domainCode}`}
                  className={({ isActive }) => `sidebar-nav-item${isActive ? " active" : ""}`}
                  style={({ isActive }) => ({
                    display: "flex",
                    alignItems: "center",
                    gap: 8,
                    height: 32,
                    padding: "0 10px",
                    borderRadius: 4,
                    color: isActive ? "var(--color-primary)" : "var(--text-menu)",
                    background: isActive ? "var(--color-secondary)" : "transparent",
                    fontSize: "var(--font-body)",
                    textDecoration: "none",
                    fontWeight: isActive ? 600 : 400,
                    overflow: "hidden",
                    textOverflow: "ellipsis",
                    whiteSpace: "nowrap",
                  })}
                >
                  <span
                    style={{
                      width: 6,
                      height: 6,
                      borderRadius: "50%",
                      flexShrink: 0,
                      background: getStatusColor(d.statusText),
                    }}
                  />
                  <span title={d.domainName} style={{ overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>
                    {d.domainName}
                  </span>
                </NavLink>
              ))}
            </CollapsibleGroup>
          )}
        </CollapsibleGroup>

        <CollapsibleGroup title="安全域实例">
          {instances.slice().sort(byCreatedAtDesc).map((i) => (
            <NavLink
              key={i.instanceCode}
              to={`/instances/${i.instanceCode}`}
              className={({ isActive }) => `sidebar-nav-item${isActive ? " active" : ""}`}
              style={({ isActive }) => ({
                display: "flex",
                alignItems: "center",
                gap: 8,
                height: 32,
                padding: "0 10px",
                borderRadius: 4,
                color: isActive ? "var(--color-primary)" : "var(--text-menu)",
                background: isActive ? "var(--color-secondary)" : "transparent",
                fontSize: "var(--font-body)",
                textDecoration: "none",
                fontWeight: isActive ? 600 : 400,
                overflow: "hidden",
                textOverflow: "ellipsis",
                whiteSpace: "nowrap",
              })}
            >
              <span
                style={{
                  width: 6,
                  height: 6,
                  borderRadius: "50%",
                  flexShrink: 0,
                  background: getStatusColor(i.statusText),
                }}
              />
              <span title={i.instanceName} style={{ overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>
                {i.instanceName}
              </span>
            </NavLink>
          ))}
        </CollapsibleGroup>

        <NavLink
          to="/file-transfer"
          className={({ isActive }) => `sidebar-nav-item${isActive ? " active" : ""}`}
          style={({ isActive }) => ({
            display: "flex",
            alignItems: "center",
            gap: 8,
            height: 32,
            padding: "0 10px",
            borderRadius: 4,
            color: isActive ? "var(--color-primary)" : "var(--text-menu)",
            background: isActive ? "var(--color-secondary)" : "transparent",
            fontSize: "var(--font-body)",
            textDecoration: "none",
            fontWeight: 700,
          })}
        >
          <span style={{ color: "inherit", display: "flex" }}>
            <svg width="10" height="10" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
              <polyline points="17 1 21 5 17 9" />
              <path d="M3 11V9a4 4 0 0 1 4-4h14" />
              <polyline points="7 23 3 19 7 15" />
              <path d="M21 13v2a4 4 0 0 1-4 4H3" />
            </svg>
          </span>
          文件传输
        </NavLink>
      </nav>

      {/* 底部用户栏 */}
      <div ref={menuRef} style={{ borderTop: "1px solid var(--border)", paddingTop: 12, marginTop: 12, position: "relative" }}>
        {/* 用户头像 + 名称 + 下拉箭头 */}
        <div
          onClick={() => setIsMenuOpen(!isMenuOpen)}
          style={{
            display: "flex",
            alignItems: "center",
            gap: 10,
            cursor: "pointer",
            padding: "4px 0",
            borderRadius: 4,
            userSelect: "none",
          }}
        >
          <div style={{
            width: 36,
            height: 36,
            borderRadius: "50%",
            background: "#E8F0FE",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            flexShrink: 0,
          }}>
            <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="var(--color-primary)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
              <path d="M20 21v-2a4 4 0 0 0-4-4H8a4 4 0 0 0-4 4v2" />
              <circle cx="12" cy="7" r="4" />
            </svg>
          </div>
          <div style={{ flex: 1, minWidth: 0 }}>
            <div style={{ fontSize: "var(--font-body)", color: "var(--text-label)", fontWeight: 500, overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}
              title={session?.userName ?? ""}>
              {session?.displayName || session?.userName || "未登录"}
            </div>
          </div>
          <svg
            width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="#999999" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round"
            style={{ transition: "transform 0.2s", transform: isMenuOpen ? "rotate(180deg)" : "rotate(0deg)", flexShrink: 0 }}
          >
            <polyline points="6 9 12 15 18 9" />
          </svg>
        </div>

        {/* 下拉菜单 */}
        {isMenuOpen && (
          <div
            style={{
              position: "absolute",
              bottom: "100%",
              left: 0,
              right: 0,
              marginBottom: 8,
              background: "#FFFFFF",
              borderRadius: 8,
              boxShadow: "0 4px 16px rgba(0,0,0,0.12)",
              border: "1px solid #e8e8e8",
              padding: "4px 0",
              zIndex: 100,
            }}
          >
            {/* 菜单项。「用户信息」「设置」暂无对应页面，故不列出——放一个点了没反应
                的入口，和放一份假数据是同一类问题。 */}
            <MenuItem icon="message" label={unread > 0 ? `消息 (${unread})` : "消息"}
              active={location.pathname === "/messages"} to="/messages" onClose={() => setIsMenuOpen(false)} />
            <MenuItem icon="file" label="关于" active={location.pathname === "/about"} to="/about" onClose={() => setIsMenuOpen(false)} />

            {/* 分割线 + 退出登入 */}
            <div style={{ borderTop: "1px solid #f0f0f0", margin: "4px 0" }} />
            <MenuItem icon="logout" label="退出登入" onClick={onLogout} onClose={() => setIsMenuOpen(false)} />
          </div>
        )}
      </div>
    </aside>
  );
}
