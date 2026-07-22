import { useCallback, useEffect, useState } from "react";
import { Navigate, Route, Routes, useNavigate } from "react-router-dom";

import { ApiError, authApi, domainApi, messageApi, type DomainInfo, type SessionInfo }
  from "./api/client";
import Sidebar from "./components/Sidebar";
import { ErrorNotice } from "./components/ui";
import AuditsPage from "./pages/AuditsPage";
import DomainDetailPage from "./pages/DomainDetailPage";
import DomainsPage from "./pages/DomainsPage";
import EventsPage from "./pages/EventsPage";
import InstancesPage from "./pages/InstancesPage";
import LoginPage from "./pages/LoginPage";
import MessagesPage from "./pages/MessagesPage";

export default function App() {
  const [session, setSession] = useState<SessionInfo | null>(null);
  const [ready, setReady] = useState(false);
  const [domains, setDomains] = useState<DomainInfo[]>([]);
  const [unread, setUnread] = useState(0);
  const [fatal, setFatal] = useState("");
  const navigate = useNavigate();

  // 启动时确认登录态。code=3 覆盖"未登录 / 已过期 / 会话被其他用户接管"，
  // 三者都应回到登录页——尤其是被接管：继续留在页面上会以他人身份操作。
  useEffect(() => {
    authApi.session()
      .then(setSession)
      .catch((e: ApiError) => { if (!e.needsLogin) setFatal(e.message); })
      .finally(() => setReady(true));
  }, []);

  const refreshShell = useCallback(() => {
    if (!session) return;
    domainApi.list().then((r) => setDomains(r.domains)).catch(() => undefined);
    messageApi.list()
      .then((r) => setUnread(r.messages.filter((m) => m.unread).length))
      .catch(() => undefined);
  }, [session]);

  useEffect(refreshShell, [refreshShell]);

  async function logout() {
    await authApi.logout().catch(() => undefined);
    setSession(null);
    navigate("/");
  }

  if (!ready) return null;
  if (!session) {
    return <LoginPage onLoggedIn={(s) => { setSession(s); navigate("/domains"); }} />;
  }

  return (
    <div style={{ display: "flex", minHeight: "100vh" }}>
      <Sidebar domains={domains} session={session} unread={unread} onLogout={logout} />
      <main style={{ flex: 1, padding: 32, maxWidth: "var(--content-max-width)" }}>
        {fatal && <ErrorNotice message={fatal} />}
        <Routes>
          <Route path="/" element={<Navigate to="/domains" replace />} />
          <Route path="/domains" element={<DomainsPage />} />
          <Route path="/domains/:code" element={<DomainDetailPage />} />
          <Route path="/instances" element={<InstancesPage />} />
          <Route path="/audits" element={<AuditsPage />} />
          <Route path="/messages" element={<MessagesPage />} />
          <Route path="/events" element={<EventsPage />} />
        </Routes>
      </main>
    </div>
  );
}
