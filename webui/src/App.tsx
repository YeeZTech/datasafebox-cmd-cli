import { useCallback, useEffect, useState } from "react";
import { Route, Routes, useNavigate } from "react-router-dom";
import logosvg from "./assets/数据安全柜icon.png";
import {
  ApiError, arrearsApi, authApi, domainApi, instanceApi, messageApi,
  type ArrearsOverview, type DomainInfo, type InstanceInfo, type SessionInfo,
} from "./api/client";
import { limitStreamRetries } from "./api/sse";
import ArrearsBanner from "./components/ArrearsBanner";
import Sidebar from "./components/Sidebar";
import { useT } from "./i18n";
import { ErrorNotice } from "./components/ui";
import AboutPage from "./pages/AboutPage";
import DomainCreatePage from "./pages/DomainCreatePage";
import DomainDetailPage from "./pages/DomainDetailPage";
import InstanceCreatePage from "./pages/InstanceCreatePage";
import InstanceDetailPage from "./pages/InstanceDetailPage";
import LoginPage from "./pages/LoginPage";
import MessagesPage from "./pages/MessagesPage";
import SettingsPage from "./pages/SettingsPage";
import FileTransferPage from "./pages/FileTransferPage";

export default function App() {
  const t = useT();
  const [session, setSession] = useState<SessionInfo | null>(null);
  const [ready, setReady] = useState(false);
  const [domains, setDomains] = useState<DomainInfo[]>([]);
  const [instances, setInstances] = useState<InstanceInfo[]>([]);
  const [unread, setUnread] = useState(0);
  const [arrears, setArrears] = useState<ArrearsOverview | null>(null);
  const [changeVersion, setChangeVersion] = useState(0);
  const [fatal, setFatal] = useState("");
  const navigate = useNavigate();

  useEffect(() => {
    authApi.session()
      .then(setSession)
      .catch((e: ApiError) => { if (!e.needsLogin) setFatal(e.message); })
      .finally(() => setReady(true));
  }, []);

  // 侧边栏要的三份列表。都只读守护进程的本地库，便宜，可以轮询。
  const refreshLists = useCallback(() => {
    if (!session) return;
    // 传 true 取全量（含归档）：侧边栏自己按 isArchived 拆成「安全域」/「归档」两组，
    // 若只取默认的未归档列表，归档分组会永远是空的。
    domainApi.list(true).then((r) => setDomains(r.domains)).catch(() => undefined);
    instanceApi.list().then((r) => setInstances(r.instances)).catch(() => undefined);
    messageApi.list()
      .then((r) => setUnread(r.messages.filter((m) => m.unread).length))
      .catch(() => undefined);
  }, [session]);

  const refreshShell = useCallback(() => {
    if (!session) return;
    refreshLists();
    // 欠费状态跟着 shell 一起刷。桌面端只在登录那一刻拉一次（main.qml:207），
    // 结果是用户充值后提示条还挂着、要重启客户端才消失；这里搭 refreshShell 的车，
    // 任何一次域/实例变更后都会重新判定。它要打远端后端，所以不跟下面的轮询。
    arrearsApi.overview().then(setArrears).catch(() => undefined);
  }, [session, refreshLists]);

  useEffect(refreshShell, [refreshShell]);

  // 订阅守护进程经 Soketi 推送与后台同步转发的实时变更流，收到事件后立即刷新界面。
  useEffect(() => {
    if (!session) return;
    const source = new EventSource("/api/data-changes");
    source.addEventListener("change", (event) => {
      refreshLists();
      setChangeVersion((v) => v + 1);
      try {
        const payload = JSON.parse((event as MessageEvent).data) as {
          kind?: string;
          eventType?: string;
        };
        const ev = payload.eventType || "";
        if (
          payload.kind === "message" &&
          (ev === "" ||
            ev === "MSG_BALANCE_WARNING" ||
            ev === "MSG_CHARGE_REMINDER" ||
            ev === "MSG_SERVICE_PAUSE" ||
            ev === "MSG_DATA_DESTROY")
        ) {
          arrearsApi.overview().then(setArrears).catch(() => undefined);
        }
      } catch {
        // ignore malformed event payload
      }
    });
    return limitStreamRetries(source);
  }, [session, refreshLists]);

  // 60s 低频兜底轮询（实时变更已由上面的 /api/data-changes SSE 驱动）。
  useEffect(() => {
    if (!session) return;
    const timer = setInterval(refreshLists, 60000);
    return () => clearInterval(timer);
  }, [session, refreshLists]);

  async function logout() {
    await authApi.logout().catch(() => undefined);
    setSession(null);
    setArrears(null);
    navigate("/");
  }

  if (!ready) return null;
  if (!session) {
    // 登录后进首页欢迎页，与数据安全柜（QT）一致：安全域/实例都从左侧边栏
    // 的下拉列表进入，没有单独的"全部安全域"列表页。
    return <LoginPage />;
  }

  return (
    <div style={{ display: "flex", height: "100vh", overflow: "hidden" }}>
      <Sidebar domains={domains} instances={instances} session={session} unread={unread} onLogout={logout} />
      <main style={{ flex: 1, overflowY: "auto", overflowX: "hidden", display: "flex", flexDirection: "column" }}>
        {/* 提示条必须待在下面这层内容容器之外：像创建安全域页那样用负外边距做
            通栏白底的页面会整体上移 32px，同处一个容器就会把提示条压掉一截。
            内容容器自带 32px 内边距（各页面沿用），flex 1 0 auto 让它至少铺满
            剩余高度，内容更长时照常撑开由 main 滚动。 */}
        <ArrearsBanner arrears={arrears} env={session.env} />
        <div style={{ flex: "1 0 auto", padding: 32 }}>
          {fatal && <ErrorNotice message={fatal} />}
          <Routes>
            <Route path="/" element={
              <div style={{ height: "100%", display: "flex", flexDirection: "column", alignItems: "center", justifyContent: "center" }}>
                <img src={logosvg} alt={t("app.title")} style={{ width: 100, height: 100, marginBottom: 16 }} />
                <div style={{ fontSize: "24px", fontWeight: "bold", color: "var(--color-primary)" }}>{t("app.consoleTitle")}</div>
              </div>
            } />
            {/* 创建成功后重新拉取，而不是把前端合成的对象塞进列表：创建者、公钥、
                创建时间等字段都由后端生成。 */}
            <Route path="/domains/create" element={<DomainCreatePage session={session} onDomainCreated={refreshShell} />} />
            {/* @ts-ignore */}
            <Route path="/domains/:code" element={<DomainDetailPage domains={domains} instances={instances} session={session} refreshVersion={changeVersion} onDomainChanged={refreshShell} />} />
            <Route path="/domains/:code/instances/create" element={<InstanceCreatePage domains={domains} onInstanceCreated={refreshShell} />} />
            <Route path="/instances/:instanceCode" element={<InstanceDetailPage instances={instances} session={session} refreshVersion={changeVersion} onUpdateInstance={refreshShell} />} />
            <Route path="/messages" element={<MessagesPage refreshVersion={changeVersion} onMessagesChanged={refreshShell} />} />
            {/* 传输历史（/transfer-history）已移除：系统尚无传输记录的持久化存储，
                该页面只能渲染编造的历史。等后端补上记录能力后再恢复。 */}
            <Route path="/file-transfer" element={<FileTransferPage />} />
            <Route path="/settings" element={<SettingsPage />} />
            <Route path="/about" element={<AboutPage />} />
          </Routes>
        </div>
      </main>
    </div>
  );
}
