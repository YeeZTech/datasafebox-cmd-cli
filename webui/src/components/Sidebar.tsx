// 左侧导航，结构照搬 Qt 端 Components/navigation/Sidebar.qml：
// 顶部品牌 + 主操作，中部安全域列表（带状态点），底部用户信息与登出。
import { NavLink } from "react-router-dom";

import type { DomainInfo, SessionInfo } from "../api/client";
import domainIcon from "../assets/icon-security-domain.svg";
import instanceIcon from "../assets/icon-security-instance.svg";
import messageIcon from "../assets/icon-message.svg";

const linkStyle = ({ isActive }: { isActive: boolean }) => ({
  display: "flex", alignItems: "center", gap: 8,
  height: 32, padding: "0 10px", borderRadius: 4,
  color: isActive ? "var(--color-primary)" : "var(--text-menu)",
  background: isActive ? "var(--color-secondary)" : "transparent",
  fontSize: "var(--font-body)", textDecoration: "none",
});

export default function Sidebar({ domains, session, unread, onLogout }: {
  domains: DomainInfo[];
  session: SessionInfo | null;
  unread: number;
  onLogout: () => void;
}) {
  return (
    <aside style={{
      width: "var(--sidebar-width)", flexShrink: 0, minHeight: "100vh",
      background: "var(--bg-sidebar)", borderRight: "1px solid var(--border)",
      padding: 16, display: "flex", flexDirection: "column",
    }}>
      <div style={{
        color: "var(--color-primary)", fontWeight: 700,
        fontSize: "var(--font-h3)", marginBottom: 20, textAlign: "center",
      }}>
        数据安全柜
      </div>

      <nav style={{ display: "flex", flexDirection: "column", gap: 2 }}>
        <NavLink to="/domains" style={linkStyle}>
          <img src={domainIcon} width={16} height={16} alt="" />安全域
        </NavLink>
        <NavLink to="/instances" style={linkStyle}>
          <img src={instanceIcon} width={16} height={16} alt="" />安全域实例
        </NavLink>
        <NavLink to="/audits" style={linkStyle}>审核</NavLink>
        <NavLink to="/messages" style={linkStyle}>
          <img src={messageIcon} width={16} height={16} alt="" />消息
          {unread > 0 && (
            <span style={{
              marginLeft: "auto", background: "var(--notification-red)", color: "#fff",
              borderRadius: 9, fontSize: "var(--font-small)", padding: "1px 6px",
            }}>{unread > 99 ? "99+" : unread}</span>
          )}
        </NavLink>
        <NavLink to="/events" style={linkStyle}>实时事件</NavLink>
      </nav>

      <div style={{
        marginTop: 20, fontSize: "var(--font-caption)",
        color: "var(--text-caption)", textTransform: "uppercase",
      }}>
        我的安全域
      </div>
      <div style={{ flex: 1, overflowY: "auto", marginTop: 6 }}>
        {domains.map((d) => (
          <NavLink key={d.domainCode} to={`/domains/${d.domainCode}`} style={linkStyle}>
            <span style={{
              width: 6, height: 6, borderRadius: "50%", flexShrink: 0,
              background: d.statusText === "运行中" ? "#00c950" : "#90a1b9",
            }} />
            <span style={{
              overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap",
            }}>{d.domainName}</span>
          </NavLink>
        ))}
      </div>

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
            background: "none", border: "none", padding: 0, cursor: "pointer",
            color: "var(--text-menu)", fontSize: "var(--font-caption)",
          }}
        >
          退出登录
        </button>
      </div>
    </aside>
  );
}
