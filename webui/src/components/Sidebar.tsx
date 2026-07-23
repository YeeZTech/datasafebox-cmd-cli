import { useState } from "react";
import { NavLink, useNavigate } from "react-router-dom";

import type { DomainInfo, InstanceInfo, SessionInfo } from "../api/client";

const STATUS_COLORS: Record<string, string> = {
  "运行中": "#00c950",
  "正常": "#00c950",
  "待审核": "#f0b100",
  "已授权": "#00c950",
  "已拒绝": "#d4183d",
  "已关闭": "#90a1b9",
  "已结束": "#90a1b9",
  "已停用": "#d4183d",
  "创建失败": "#d4183d",
  "停用": "#d4183d",
};

function getStatusColor(status: string): string {
  return STATUS_COLORS[status] || "#90a1b9";
}

function CollapsibleGroup({
  title,
  icon: Icon,
  children,
  defaultOpen = true,
}: {
  title: string;
  icon?: React.ReactNode;
  children: React.ReactNode;
  defaultOpen?: boolean;
}) {
  const [isOpen, setIsOpen] = useState(defaultOpen);

  return (
    <div>
      <button
        onClick={() => setIsOpen(!isOpen)}
        style={{
          width: "100%",
          display: "flex",
          alignItems: "center",
          gap: 8,
          padding: "6px 10px",
          background: "none",
          border: "none",
          cursor: "pointer",
          color: "var(--text-menu)",
          fontSize: "var(--font-body)",
          fontWeight: 500,
        }}
      >
        <span style={{ transition: "transform 0.2s", transform: isOpen ? "rotate(90deg)" : "rotate(0deg)" }}>
          {isOpen ? "▶" : "▶"}
        </span>
        {Icon}
        {title}
      </button>
      {isOpen && (
        <div style={{ paddingLeft: 24 }}>{children}</div>
      )}
    </div>
  );
}

export default function Sidebar({
  domains,
  instances,
  session,
  onLogout,
}: {
  domains: DomainInfo[];
  instances: InstanceInfo[];
  session: SessionInfo | null;
  // App 仍会传入未读数，供后续在侧栏加消息角标使用；当前未渲染，故不解构。
  unread: number;
  onLogout: () => void;
}) {
  const navigate = useNavigate();

  return (
    <aside style={{
      width: "var(--sidebar-width)",
      flexShrink: 0,
      minHeight: "100vh",
      background: "var(--bg-sidebar)",
      borderRight: "1px solid var(--border)",
      padding: 16,
      display: "flex",
      flexDirection: "column",
    }}>
      <div style={{
        color: "var(--color-primary)",
        fontWeight: 700,
        fontSize: "var(--font-h3)",
        marginBottom: 16,
        textAlign: "center",
      }}>
        数据安全柜
      </div>

      <button
        onClick={() => navigate("/domains")}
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
      >
        创建安全域
      </button>

      <nav style={{ display: "flex", flexDirection: "column", gap: 4, flex: 1, overflowY: "auto" }}>
        <CollapsibleGroup title="安全域">
          {domains.map((d) => (
            <NavLink
              key={d.domainCode}
              to={`/domains/${d.domainCode}`}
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
              <span style={{ overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>
                {d.domainName}
              </span>
            </NavLink>
          ))}
        </CollapsibleGroup>

        <CollapsibleGroup title="安全域实例">
          {instances.map((i) => (
            <NavLink
              key={i.instanceCode}
              to={`/instances/${i.instanceCode}`}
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
              <span style={{ overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>
                {i.instanceName}
              </span>
            </NavLink>
          ))}
        </CollapsibleGroup>
      </nav>

      <div style={{ borderTop: "1px solid var(--border)", paddingTop: 12, marginTop: 12 }}>
        <div style={{ fontSize: "var(--font-body)", color: "var(--text-label)" }}>
          {session?.displayName || session?.userName || "-"}
        </div>
        <div style={{ fontSize: "var(--font-small)", color: "var(--text-caption)", marginBottom: 8 }}>
          环境：{session?.env ?? "-"}
        </div>
        <button
          onClick={onLogout}
          style={{
            background: "none",
            border: "none",
            padding: 0,
            cursor: "pointer",
            color: "var(--text-menu)",
            fontSize: "var(--font-caption)",
          }}
        >
          退出登录
        </button>
      </div>
    </aside>
  );
}
