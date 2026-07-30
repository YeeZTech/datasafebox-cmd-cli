import { useCallback, useEffect, useState } from "react";
import { Route, Routes, useNavigate } from "react-router-dom";
import logosvg from "./assets/数据安全柜icon.png";
import { ApiError, authApi, domainApi, messageApi, type DomainInfo, type InstanceInfo, type SessionInfo }
  from "./api/client";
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

const MOCK_DOMAINS: DomainInfo[] = [
  {
    domainCode: "domain-001",
    domainName: "公共数据研究安全域",
    remarks: "用于公共数据研究的安全域",
    payType: 1,
    payerText: "使用方",
    domainType: 1,
    domainStatus: 1,
    statusText: "运行中",
    syncStatus: 0,
    isArchived: false,
    creatorUserId: "user-001",
    creatorUserName: "admin",
    creatorDisplayName: "上海数据科技有限公司",
    visibleUsers: [],
    createdAt: Date.now(),
    createdAtText: "2025-1-15 10:30",
    updatedAtText: "2025-1-15 10:30",
    domainPubKey: "-----BEGIN PUBLIC KEY-----...",
  },
  {
    domainCode: "domain-002",
    domainName: "金融数据分析安全域",
    remarks: "金融数据安全分析",
    payType: 2,
    payerText: "提供方",
    domainType: 1,
    domainStatus: 0,
    statusText: "已关闭",
    syncStatus: 0,
    isArchived: false,
    creatorUserId: "user-001",
    creatorUserName: "admin",
    creatorDisplayName: "上海数据科技有限公司",
    visibleUsers: [],
    createdAt: Date.now(),
    createdAtText: "2025-2-20 14:00",
    updatedAtText: "2025-2-20 14:00",
    domainPubKey: "-----BEGIN PUBLIC KEY-----...",
  },
  {
    domainCode: "domain-003",
    domainName: "医疗数据共享平台",
    remarks: "医疗机构之间共享数据的安全域，遵守HIPAA等医疗数据保护标准",
    payType: 1,
    payerText: "使用方",
    domainType: 1,
    domainStatus: 1,
    statusText: "运行中",
    syncStatus: 0,
    isArchived: false,
    creatorUserId: "user-001",
    creatorUserName: "admin",
    creatorDisplayName: "上海医疗数据科技有限公司",
    visibleUsers: [],
    createdAt: Date.now(),
    createdAtText: "2025-3-20 14:20",
    updatedAtText: "2025-3-20 14:20",
    domainPubKey: "-----BEGIN PUBLIC KEY-----...",
  },
  {
    domainCode: "domain-004",
    domainName: "这是一个非常长的安全域名称用于测试显示效果",
    remarks: "长名称测试",
    payType: 1,
    payerText: "使用方",
    domainType: 1,
    domainStatus: 1,
    statusText: "运行中",
    syncStatus: 0,
    isArchived: false,
    creatorUserId: "user-001",
    creatorUserName: "admin",
    creatorDisplayName: "上海数据科技有限公司",
    visibleUsers: [],
    createdAt: Date.now(),
    createdAtText: "2025-4-10 09:00",
    updatedAtText: "2025-4-10 09:00",
    domainPubKey: "-----BEGIN PUBLIC KEY-----...",
  },
  {
    domainCode: "domain-005",
    domainName: "企业协作数据域",
    remarks: "企业内部协作数据",
    payType: 2,
    payerText: "提供方",
    domainType: 1,
    domainStatus: 1,
    statusText: "运行中",
    syncStatus: 0,
    isArchived: false,
    creatorUserId: "user-001",
    creatorUserName: "admin",
    creatorDisplayName: "上海数据科技有限公司",
    visibleUsers: [],
    createdAt: Date.now(),
    createdAtText: "2025-5-5 16:30",
    updatedAtText: "2025-5-5 16:30",
    domainPubKey: "-----BEGIN PUBLIC KEY-----...",
  },
  {
    domainCode: "domain-006",
    domainName: "测试环境安全域",
    remarks: "测试用安全域",
    payType: 1,
    payerText: "使用方",
    domainType: 1,
    domainStatus: 1,
    statusText: "运行中",
    syncStatus: 0,
    isArchived: false,
    creatorUserId: "user-001",
    creatorUserName: "admin",
    creatorDisplayName: "上海数据科技有限公司",
    visibleUsers: [],
    createdAt: Date.now(),
    createdAtText: "2025-6-1 11:00",
    updatedAtText: "2025-6-1 11:00",
    domainPubKey: "-----BEGIN PUBLIC KEY-----...",
  },
  {
    domainCode: "domain-007",
    domainName: "历史数据归档域",
    remarks: "历史数据归档",
    payType: 2,
    payerText: "提供方",
    domainType: 1,
    domainStatus: 0,
    statusText: "已结束",
    syncStatus: 0,
    isArchived: true,
    creatorUserId: "user-001",
    creatorUserName: "admin",
    creatorDisplayName: "上海数据科技有限公司",
    visibleUsers: [],
    createdAt: Date.now(),
    createdAtText: "2025-7-15 08:00",
    updatedAtText: "2025-7-15 08:00",
    domainPubKey: "-----BEGIN PUBLIC KEY-----...",
  },
  {
    domainCode: "domain-008",
    domainName: "AI模型训练数据域",
    remarks: "AI模型训练数据",
    payType: 1,
    payerText: "使用方",
    domainType: 1,
    domainStatus: 1,
    statusText: "运行中",
    syncStatus: 0,
    isArchived: false,
    creatorUserId: "user-001",
    creatorUserName: "admin",
    creatorDisplayName: "上海数据科技有限公司",
    visibleUsers: [],
    createdAt: Date.now(),
    createdAtText: "2025-8-20 13:45",
    updatedAtText: "2025-8-20 13:45",
    domainPubKey: "-----BEGIN PUBLIC KEY-----...",
  },
  {
    domainCode: "domain-009",
    domainName: "数据分析研究域",
    remarks: "数据分析研究",
    payType: 1,
    payerText: "使用方",
    domainType: 1,
    domainStatus: 1,
    statusText: "运行中",
    syncStatus: 0,
    isArchived: false,
    creatorUserId: "user-001",
    creatorUserName: "admin",
    creatorDisplayName: "上海数据科技有限公司",
    visibleUsers: [],
    createdAt: Date.now(),
    createdAtText: "2025-9-10 10:00",
    updatedAtText: "2025-9-10 10:00",
    domainPubKey: "-----BEGIN PUBLIC KEY-----...",
  },
];

const MOCK_INSTANCES: InstanceInfo[] = [
  {
    instanceCode: "instance-001",
    domainCode: "domain-001",
    instanceName: "公共数据集共享",
    volumnSize: 100,
    diskPartition: "/dev/sda1",
    creatorUserId: "user-002",
    instanceStatus: 1,
    statusText: "运行中",
    domainId: 1,
    createdAtText: "2025-1-20 11:00",
  },
  {
    instanceCode: "instance-002",
    domainCode: "domain-003",
    instanceName: "用户行为分析实例",
    volumnSize: 50,
    diskPartition: "/dev/sda2",
    creatorUserId: "user-002",
    instanceStatus: 0,
    statusText: "待审核",
    domainId: 3,
    createdAtText: "2025-3-25 15:30",
  },
  {
    instanceCode: "instance-003",
    domainCode: "domain-002",
    instanceName: "公共数据集共享",
    volumnSize: 200,
    diskPartition: "本地磁盘D",
    creatorUserId: "熠智科技",
    instanceStatus: 0,
    statusText: "已结束",
    domainId: 2,
    createdAtText: "2025-3-7 14:38",
  },
  {
    instanceCode: "instance-004",
    domainCode: "domain-008",
    instanceName: "图像识别模型训练",
    volumnSize: 500,
    diskPartition: "/dev/sda4",
    creatorUserId: "user-002",
    instanceStatus: 0,
    statusText: "已结束",
    domainId: 8,
    createdAtText: "2025-8-25 14:00",
  },
  {
    instanceCode: "instance-007",
    domainCode: "domain-005",
    instanceName: "企业数据协作实例",
    volumnSize: 150,
    diskPartition: "/dev/sda7",
    creatorUserId: "user-002",
    instanceStatus: 2,
    statusText: "待审核",
    domainId: 5,
    createdAtText: "2025-5-10 11:30",
  },
  {
    instanceCode: "instance-008",
    domainCode: "domain-006",
    instanceName: "测试数据导出实例",
    volumnSize: 80,
    diskPartition: "/dev/sda8",
    creatorUserId: "user-002",
    instanceStatus: 1,
    statusText: "已授权",
    domainId: 6,
    createdAtText: "2025-6-5 09:00",
  },
  {
    instanceCode: "121913213132",
    domainCode: "domain-001",
    instanceName: "公共数据集共享",
    volumnSize: 100,
    diskPartition: "本地磁盘D",
    creatorUserId: "熠智科技",
    instanceStatus: 0,
    statusText: "已拒绝",
    domainId: 1,
    createdAtText: "2025-5-7 14:38",
  },
  {
    instanceCode: "instance-006",
    domainCode: "domain-009",
    instanceName: "自然语言处理研究",
    volumnSize: 300,
    diskPartition: "/dev/sda6",
    creatorUserId: "user-002",
    instanceStatus: 1,
    statusText: "运行中",
    domainId: 9,
    createdAtText: "2025-9-15 16:00",
  },
];

export default function App() {
  const [session, setSession] = useState<SessionInfo | null>(null);
  const [ready, setReady] = useState(false);
  const [domains, setDomains] = useState<DomainInfo[]>(MOCK_DOMAINS);
  const [instances, setInstances] = useState<InstanceInfo[]>(MOCK_INSTANCES);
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
    domainApi.list().then((r) => setDomains(r.domains.length > 0 ? r.domains : MOCK_DOMAINS)).catch(() => undefined);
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
