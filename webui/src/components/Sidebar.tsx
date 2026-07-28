import { useState } from "react";
import { NavLink, useNavigate } from "react-router-dom";

import type { DomainInfo, InstanceInfo, SessionInfo } from "../api/client";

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
        <div style={{ paddingLeft: 24, maxHeight: 288, overflowY: "auto" }}>{children}</div>
      )}
    </div>
  );
}

export default function Sidebar({
  domains,
  instances,
  onLogout,
}: {
  domains: DomainInfo[];
  instances: InstanceInfo[];
  // App 仍会传入 session/未读数，供后续在侧栏加用户信息/消息角标使用；当前未渲染，故不解构。
  session: SessionInfo | null;
  unread: number;
  onLogout: () => void;
}) {
  const navigate = useNavigate();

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
        color: "var(--color-primary)",
        fontWeight: 700,
        fontSize: "var(--font-h3)",
        marginBottom: 16,
        textAlign: "center",
      }}>
        数据安全柜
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

        <CollapsibleGroup title="文件传输">
          <NavLink
            to="/file-transfer"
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
            <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
              <path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4" />
              <polyline points="7 10 12 15 17 10" />
              <line x1="12" y1="15" x2="12" y2="3" />
            </svg>
            文件传输
          </NavLink>
        </CollapsibleGroup>
      </nav>

      <div style={{ borderTop: "1px solid var(--border)", paddingTop: 12, marginTop: 12 }}>
        <div style={{ display: "flex", alignItems: "center", gap: 10, marginBottom: 8 }}>
          <div style={{
            width: 36,
            height: 36,
            borderRadius: "50%",
            background: "#E8F0FE",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
          }}>
            <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="var(--color-primary)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
              <path d="M20 21v-2a4 4 0 0 0-4-4H8a4 4 0 0 0-4 4v2" />
              <circle cx="12" cy="7" r="4" />
            </svg>
          </div>
          <div style={{ flex: 1 }}>
            <div style={{ fontSize: "var(--font-body)", color: "var(--text-label)", fontWeight: 500 }}>
              leons zhao
            </div>
          </div>
          <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="#999999" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
            <polyline points="6 9 12 15 18 9" />
          </svg>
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
