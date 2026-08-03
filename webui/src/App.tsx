import { useCallback, useEffect, useState } from "react";
import { Route, Routes, useNavigate } from "react-router-dom";
import logosvg from "./assets/数据安全柜icon.png";
import { ApiError, authApi, domainApi, instanceApi, messageApi, type DomainInfo, type InstanceInfo, type SessionInfo }
  from "./api/client";
import { MOCK_DOMAINS, MOCK_INSTANCES, MOCK_MESSAGES } from "./api/mockData";
import { usePreviewMode } from "./state/previewMode";
import Sidebar from "./components/Sidebar";
import { ErrorNotice } from "./components/ui";
import AboutPage from "./pages/AboutPage";
import DomainCreatePage from "./pages/DomainCreatePage";
import DomainDetailPage from "./pages/DomainDetailPage";
import InstanceCreatePage from "./pages/InstanceCreatePage";
import InstanceDetailPage from "./pages/InstanceDetailPage";
import LoginPage from "./pages/LoginPage";
import MessagesPage from "./pages/MessagesPage";
import FileTransferPage from "./pages/FileTransferPage";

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
    // 传 true 取全量（含归档）：侧边栏自己按 isArchived 拆成「安全域」/「归档」两组，
    // 若只取默认的未归档列表，归档分组会永远是空的。
    domainApi.list(true).then((r) => setDomains(r.domains)).catch(() => undefined);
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
    // 登录后进首页欢迎页，与数据安全柜控制台（QT）一致：安全域/实例都从左侧边栏
    // 的下拉列表进入，没有单独的"全部安全域"列表页。
    return <LoginPage onLoggedIn={(s) => { setSession(s); navigate("/"); }} />;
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
          {/* 创建成功后重新拉取，而不是把前端合成的对象塞进列表：创建者、公钥、
              创建时间等字段都由后端生成。 */}
          <Route path="/domains/create" element={<DomainCreatePage onDomainCreated={refreshShell} />} />
          {/* @ts-ignore */}
          <Route path="/domains/:code" element={<DomainDetailPage domains={domains} instances={instances} session={session} onDomainChanged={refreshShell} />} />
          <Route path="/domains/:code/instances/create" element={<InstanceCreatePage domains={domains} />} />
          <Route path="/instances/:instanceCode" element={<InstanceDetailPage instances={instances} session={session} onUpdateInstance={refreshShell} />} />
          <Route path="/messages" element={<MessagesPage />} />
          {/* 传输历史（/transfer-history）已移除：系统尚无传输记录的持久化存储，
              该页面只能渲染编造的历史。等后端补上记录能力后再恢复。 */}
          <Route path="/file-transfer" element={<FileTransferPage />} />
          <Route path="/about" element={<AboutPage />} />
        </Routes>
      </main>
    </div>
  );
}
