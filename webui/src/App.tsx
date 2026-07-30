import { useCallback, useEffect, useState } from "react";
import { Route, Routes, useNavigate } from "react-router-dom";
import logosvg from "./assets/数据安全柜icon.png";
import { ApiError, authApi, domainApi, instanceApi, messageApi, type DomainInfo, type InstanceInfo, type SessionInfo }
  from "./api/client";
import { MOCK_DOMAINS, MOCK_INSTANCES, MOCK_MESSAGES } from "./api/mockData";
import { usePreviewMode } from "./state/previewMode";
import Sidebar from "./components/Sidebar";
import { ErrorNotice } from "./components/ui";
import AuditsPage from "./pages/AuditsPage";
import AboutPage from "./pages/AboutPage";
import DomainCreatePage from "./pages/DomainCreatePage";
import DomainDetailPage from "./pages/DomainDetailPage";
import DomainsPage from "./pages/DomainsPage";
import EventsPage from "./pages/EventsPage";
import InstanceCreatePage from "./pages/InstanceCreatePage";
import InstanceDetailPage from "./pages/InstanceDetailPage";
import InstancesPage from "./pages/InstancesPage";
import LoginPage from "./pages/LoginPage";
import MessagesPage from "./pages/MessagesPage";
import FileTransferPage from "./pages/FileTransferPage";
import TransferHistoryPage from "./pages/TransferHistoryPage";

export default function App() {
  const [session, setSession] = useState<SessionInfo | null>(null);
  const [ready, setReady] = useState(false);
  const [preview] = usePreviewMode();
  const [domains, setDomains] = useState<DomainInfo[]>([]);
  const [instances, setInstances] = useState<InstanceInfo[]>([]);
  const [unread, setUnread] = useState(0);
  const [fatal, setFatal] = useState("");
  const navigate = useNavigate();

  useEffect(() => {
    authApi.session()
      .then(setSession)
      .catch((e: ApiError) => { if (!e.needsLogin) setFatal(e.message); })
      .finally(() => setReady(true));
  }, []);

  const refreshShell = useCallback(() => {
    if (!session) return;
    if (preview) {
      setDomains(MOCK_DOMAINS);
      setInstances(MOCK_INSTANCES);
      setUnread(MOCK_MESSAGES.filter((m) => m.unread).length);
      return;
    }
    domainApi.list().then((r) => setDomains(r.domains)).catch(() => undefined);
    instanceApi.list().then((r) => setInstances(r.instances)).catch(() => undefined);
    messageApi.list()
      .then((r) => setUnread(r.messages.filter((m) => m.unread).length))
      .catch(() => undefined);
  }, [session, preview]);

  useEffect(refreshShell, [refreshShell]);

  async function logout() {
    await authApi.logout().catch(() => undefined);
    setSession(null);
    navigate("/");
  }

  if (!ready) return null;
  if (!session) {
    return <LoginPage onLoggedIn={(s) => { setSession(s); navigate("/domains/domain-003"); }} />;
  }

  return (
    <div style={{ display: "flex", height: "100vh", overflow: "hidden" }}>
      <Sidebar domains={domains} instances={instances} session={session} unread={unread} onLogout={logout} />
      <main style={{ flex: 1, padding: 32, overflowY: "auto", overflowX: "hidden" }}>
        {fatal && <ErrorNotice message={fatal} />}
        <Routes>
          <Route path="/" element={
            <div style={{ height: "100%", display: "flex", flexDirection: "column", alignItems: "center", justifyContent: "center" }}>
              <img src={logosvg} alt="数据安全柜" style={{ width: 100, height: 100, marginBottom: 16 }} />
              <div style={{ fontSize: "24px", fontWeight: "bold", color: "var(--color-primary)" }}>数据安全柜控制台</div>
            </div>
          } />
          <Route path="/domains" element={<DomainsPage />} />
          <Route path="/domains/create" element={<DomainCreatePage onDomainCreated={(d) => {
            setDomains(prev => [...prev, d]);
          }} />} />
          {/* @ts-ignore */}
          <Route path="/domains/:code" element={<DomainDetailPage domains={domains} instances={instances} onUpdateDomain={(d: DomainInfo) => {
            setDomains(prev => prev.map(item => item.domainCode === d.domainCode ? d : item));
          }} onDeleteDomain={(code: string) => {
            setDomains(prev => prev.filter(item => item.domainCode !== code));
          }} />} />
          <Route path="/domains/:code/instances/create" element={<InstanceCreatePage domains={domains} onSubmit={(inst) => setInstances(prev => [...prev, inst])} />} />
          <Route path="/instances/:instanceCode" element={<InstanceDetailPage instances={instances} onUpdateInstance={(updated) => {
            setInstances(prev => prev.map(i => i.instanceCode === updated.instanceCode ? updated : i));
          }} />} />
          <Route path="/instances" element={<InstancesPage />} />
          <Route path="/audits" element={<AuditsPage />} />
          <Route path="/messages" element={<MessagesPage />} />
          <Route path="/events" element={<EventsPage />} />
          <Route path="/file-transfer" element={<FileTransferPage />} />
          <Route path="/transfer-history" element={<TransferHistoryPage />} />
          <Route path="/about" element={<AboutPage />} />
        </Routes>
      </main>
    </div>
  );
}
