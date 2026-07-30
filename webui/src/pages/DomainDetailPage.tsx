import { useEffect, useRef, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";

import { ApiError, auditApi, domainApi, instanceApi, type AuditInfo, type DomainInfo, type InstanceInfo } from "../api/client";
import { MOCK_DOMAIN_EXPORTS_TABLE, MOCK_DOMAIN_INSTANCES_TABLE, MOCK_DOMAIN_WHITELIST_TABLE } from "../api/mockData";
import { usePreviewMode } from "../state/previewMode";
import { Card, ErrorNotice } from "../components/ui";

function StatusBadge({ status }: { status: string }) {
  const isDeactivated = status === "已停用";
  return (
    <span
      style={{
        display: "inline-flex",
        alignItems: "center",
        height: 24,
        paddingLeft: 8,
        paddingRight: 8,
        borderRadius: "var(--radius-badge)",
        fontSize: "var(--font-small)",
        background: isDeactivated ? "#f5f5f5" : "#ECFDF5",
        border: isDeactivated ? "1px solid #d9d9d9" : "1px solid #86EFAC",
        color: isDeactivated ? "#999" : "#059669",
        whiteSpace: "nowrap",
      }}
    >
      {status}
    </span>
  );
}

export default function DomainDetailPage({
  domains,
  instances,
  onUpdateDomain,
  onDeleteDomain,
  onUpdateInstance,
}: {
  domains: DomainInfo[];
  instances?: InstanceInfo[];
  onUpdateDomain?: (domain: DomainInfo) => void;
  onDeleteDomain?: (domainCode: string) => void;
  onUpdateInstance?: (instance: InstanceInfo) => void;
}) {
  const { code = "" } = useParams();
  const navigate = useNavigate();
  const [domain, setDomain] = useState<DomainInfo | null>(null);
  const [error, setError] = useState("");
  const [showTooltip, setShowTooltip] = useState(false);
  const [showUserModal, setShowUserModal] = useState(false);
  const [newAccount, setNewAccount] = useState("");
  const [editingDescription, setEditingDescription] = useState(false);
  const [editDescriptionText, setEditDescriptionText] = useState("");
  const [showInstanceModal, setShowInstanceModal] = useState(false);
  const [selectedInstance, setSelectedInstance] = useState<{
    applicant: string;
    name: string;
    created: string;
    expiry: string;
    status: string;
    instanceCode: string;
    size: string;
    fee: string;
  } | null>(null);

  const [showWhitelistModal, setShowWhitelistModal] = useState(false);
  const [selectedWhitelist, setSelectedWhitelist] = useState<{
    applyId: string;
    applicant: string;
    instance: string;
    app: string;
    created: string;
    expiry: string;
    status: string;
    files: number;
    dependencyFiles: { name: string; hash: string }[];
    // 真实模式下用于回传给 auditApi.decide 的申请编号；预览模式的假数据没有这个字段。
    applyCode?: string;
  } | null>(null);

  const [showExportModal, setShowExportModal] = useState(false);
  const [selectedExport, setSelectedExport] = useState<{
    applyId: string;
    applicant: string;
    instance: string;
    fileSize: string;
    created: string;
    status: string;
    files: number;
    fileName: string;
    // 真实模式下用于回传给 auditApi.decide 的申请编号/文件编号；预览模式的假数据没有这两个字段。
    applyCode?: string;
    fileCode?: string;
  } | null>(null);

  const [showEncryptModal, setShowEncryptModal] = useState(false);
  const [selectedFileName, setSelectedFileName] = useState("");
  const [isEncrypting, setIsEncrypting] = useState(false);
  const [encryptProgress, setEncryptProgress] = useState(0);
  const [outputPath, setOutputPath] = useState("");

  const [showEncryptSuccessModal, setShowEncryptSuccessModal] = useState(false);
  const [showGuide, setShowGuide] = useState(false);
  const [guideStep, setGuideStep] = useState(1);
  const [guideDontShowAgain, setGuideDontShowAgain] = useState(false);
  const encryptBtnRef = useRef<HTMLButtonElement>(null);
  const createInstanceBtnRef = useRef<HTMLButtonElement>(null);
  const visibleUsersRef = useRef<HTMLDivElement>(null);
  const instancesCardRef = useRef<HTMLElement>(null);
  const whitelistCardRef = useRef<HTMLElement>(null);
  const exportCardRef = useRef<HTMLElement>(null);
  const [guideTooltipStyle, setGuideTooltipStyle] = useState<React.CSSProperties>({});
  const [guideArrowUp, setGuideArrowUp] = useState(true);
  const [guideReady, setGuideReady] = useState(true);
  const [showRemoveConfirmModal, setShowRemoveConfirmModal] = useState(false);
  const [showTransferModal, setShowTransferModal] = useState(false);
  const [transferStatus, setTransferStatus] = useState("待接收");
  const [transferEndStatus, setTransferEndStatus] = useState("传输完成");
  const [animProgress, setAnimProgress] = useState(0);
  const [animRemainingSec, setAnimRemainingSec] = useState(0);
  const [animSpeed, setAnimSpeed] = useState("");
  const [encryptedFiles, setEncryptedFiles] = useState([
    { name: "data_export.crypt", path: "本地磁盘D:\\加密存储\\公共数据研究安全域\\exports", time: "2025-5-7 14:38", size: "250MB", status: "已拒绝" },
    { name: "analysis_result.crypt", path: "本地磁盘D:\\加密存储\\公共数据研究安全域\\analysis", time: "2025-4-20 09:15", size: "180MB", status: "传输中断" },
  ]);
  const [copiedPickupCode, setCopiedPickupCode] = useState(false);
  const [copiedCommand, setCopiedCommand] = useState(false);

  useEffect(() => {
    if (transferStatus === "传输中") {
      setAnimProgress(0);
      setAnimRemainingSec(32 * 60 + 15);
      setAnimSpeed("2.3 MB/s");
      const id = setInterval(() => {
        setAnimProgress(prev => {
          const inc = Math.random() * 2 + 0.5;
          return Math.min(prev + inc, 100);
        });
        setAnimRemainingSec(prev => {
          if (prev <= 0) return 0;
          return prev - 1;
        });
        setAnimSpeed(`${(Math.random() * 3 + 1).toFixed(1)} MB/s`);
      }, 600);
      return () => clearInterval(id);
    }
  }, [transferStatus]);

  // detect progress milestones: interrupt at 65% or complete at 100%
  useEffect(() => {
    if (transferStatus !== "传输中") return;
    if (animProgress >= 65 && transferEndStatus === "传输中断") {
      setTransferStatus("传输中断");
    } else if (animProgress >= 100) {
      setTransferStatus("传输完成");
      setAnimRemainingSec(0);
      setAnimSpeed("--");
    }
  }, [animProgress, transferStatus, transferEndStatus]);

  // 计算引导提示框位置
  useEffect(() => {
    if (!showGuide) return;

    const tipW = guideStep === 4 ? 460 : 380;
    const tipH = guideStep === 4 ? 340 : 200;

    const mainEl = document.querySelector("main");
    if (!mainEl) return;

    const doCalc = (ready: boolean) => {
      let btn: HTMLElement | null = null;
      if (guideStep === 1) btn = encryptBtnRef.current;
      else if (guideStep === 2) btn = createInstanceBtnRef.current;
      else if (guideStep === 3) btn = visibleUsersRef.current;
      else if (guideStep === 4) btn = instancesCardRef.current;
      else if (guideStep === 5) btn = whitelistCardRef.current;
      else if (guideStep === 6) btn = exportCardRef.current;

      if (btn) {
        const rect = btn.getBoundingClientRect();
        const vw = window.innerWidth;
        const vh = window.innerHeight;

        let left = rect.left + rect.width / 2;
        if (left + tipW / 2 > vw - 8) left = vw - tipW / 2 - 8;
        if (left - tipW / 2 < 8) left = tipW / 2 + 8;

        let top: number;
        let arrowUp: boolean;

        if (guideStep === 3 || guideStep === 4 || guideStep === 5 || guideStep === 6) {
          top = rect.top - tipH - 12;
          arrowUp = false;
          if (top < 8) {
            top = rect.bottom + 12;
            arrowUp = true;
          }
        } else {
          top = rect.bottom + 12;
          arrowUp = true;
          if (top + tipH > vh - 8) {
            top = rect.top - tipH - 12;
            arrowUp = false;
          }
        }

        setGuideArrowUp(arrowUp);
        setGuideTooltipStyle({
          position: "fixed",
          top,
          left,
          transform: "translateX(-50%)",
        });
        setGuideReady(ready);
      }
    };

    if (guideStep === 4 || guideStep === 5 || guideStep === 6) {
      // 先隐藏弹窗
      setGuideReady(false);

      const card = guideStep === 4 ? instancesCardRef.current : guideStep === 5 ? whitelistCardRef.current : exportCardRef.current;
      if (card) {
        const cardRect = card.getBoundingClientRect();
        const cardH = cardRect.height;
        const cardDocY = cardRect.top + mainEl.scrollTop;
        const vh = window.innerHeight;
        const targetCardTopInViewport = vh / 2 + (tipH + 12 - cardH) / 2;
        const scrollTarget = cardDocY - targetCardTopInViewport;
        mainEl.scrollTo({ top: Math.max(0, scrollTarget), behavior: "smooth" });
      }

      // 用 setTimeout 等待平滑滚动完成（约400ms）
      const timer = setTimeout(() => {
        doCalc(true);
      }, 400);
      return () => clearTimeout(timer);
    } else {
      setGuideReady(true);
      const timer = setTimeout(() => doCalc(true), 50);
      return () => clearTimeout(timer);
    }
  }, [showGuide, guideStep]);

  const [preview] = usePreviewMode();

  const [instancePage, setInstancePage] = useState(1);
  const [whitelistPage, setWhitelistPage] = useState(1);
  const [exportPage, setExportPage] = useState(1);

  // 三张子表格的行类型。预览模式下用 mockData.ts 里的固定演示数据；关闭预览后
  // 分别从 instances prop / auditApi.list("whitelist"|"export") 派生真实数据。
  // applyCode/dependencyFiles/fileCode 只在真实模式下有值，预览数据没有这些字段，
  // 故设为可选，避免两种数据源类型冲突。
  type InstanceRow = {
    applicant: string;
    name: string;
    created: string;
    expiry: string;
    status: string;
    instanceCode: string;
    size: string;
    fee: string;
  };
  type WhitelistRow = {
    applicant: string;
    instance: string;
    app: string;
    files: number;
    created: string;
    status: string;
    applyCode?: string;
    dependencyFiles?: { name: string; hash: string }[];
  };
  type ExportRow = {
    applicant: string;
    instance: string;
    fileSize: string;
    created: string;
    status: string;
    applyCode?: string;
    fileCode?: string;
    fileName?: string;
  };

  // 模拟数据（状态数据，支持更新）
  const [mockInstances, setMockInstances] = useState<InstanceRow[]>([]);
  const [mockWhitelist, setMockWhitelist] = useState<WhitelistRow[]>([]);
  const [mockExports, setMockExports] = useState<ExportRow[]>([]);

  const pageSize = 5;

  // 用 domain 对象在本组件已有的信息把 userId 解析成展示名：真实后端没有独立的
  // "userId -> 展示名" 接口，只能本地拼：创建方本人 / 域内可见用户列表 / 兜底原样返回。
  function resolveDisplayName(userId: string): string {
    if (!userId) return userId;
    if (domain && userId === domain.creatorUserId) return domain.creatorDisplayName || userId;
    const matched = domain?.visibleUsers?.find(u => u.authUserId === userId);
    return matched?.displayName || userId;
  }

  // 用 instances prop 把实例编号解析成实例名称，找不到就原样展示编号。
  function resolveInstanceName(instanceCode: string): string {
    return instances?.find(i => i.instanceCode === instanceCode)?.instanceName || instanceCode;
  }

  function formatDate(ms: number): string {
    return new Date(ms).toLocaleDateString();
  }

  function formatFileSize(bytes: number): string {
    if (!bytes || bytes <= 0) return "0B";
    const units = ["B", "KB", "MB", "GB", "TB"];
    let value = bytes;
    let idx = 0;
    while (value >= 1024 && idx < units.length - 1) {
      value /= 1024;
      idx++;
    }
    const rounded = idx === 0 ? Math.round(value) : Math.round(value * 10) / 10;
    return `${rounded}${units[idx]}`;
  }

  // 加载"相关安全域实例"表格：预览模式用固定演示数据；否则直接向后端查询该域下的
  // 实例列表（而不是依赖 App.tsx 传入的 instances prop——那份数据在本页面完成
  // 审核操作后不会自动刷新，会导致同意/拒绝后表格看起来"没反应"）。
  function loadInstancesTable() {
    if (preview) {
      setMockInstances(MOCK_DOMAIN_INSTANCES_TABLE);
      return;
    }
    if (!code) return;
    instanceApi.list(code)
      .then(({ instances: domainInstances }) => {
        setMockInstances(domainInstances.map(i => ({
          applicant: resolveDisplayName(i.creatorUserId),
          name: i.instanceName,
          created: i.createdAtText,
          expiry: i.expireAt ? formatDate(i.expireAt) : "永久",
          status: i.statusText,
          instanceCode: i.instanceCode,
          size: `${i.volumnSize}GB`,
          fee: "-",
        })));
      })
      .catch((e: ApiError) => setError(e.message));
  }

  // 加载"应用白名单审核"表格：真实数据按 applyCode 分组（一次申请 = 一个可执行
  // 文件 + 若干 ldd 依赖，对应真实的 /api/audits?type=whitelist 返回形状）。
  function loadWhitelistTable() {
    if (preview) {
      setMockWhitelist(MOCK_DOMAIN_WHITELIST_TABLE);
      return;
    }
    if (!code) return;
    auditApi.list("whitelist", code)
      .then(({ audits }) => {
        const groups = new Map<string, AuditInfo[]>();
        audits.forEach(a => {
          const list = groups.get(a.applyCode);
          if (list) list.push(a);
          else groups.set(a.applyCode, [a]);
        });
        setMockWhitelist(Array.from(groups.values()).map(group => {
          const first = group[0];
          return {
            applicant: resolveDisplayName(first.applicantUserId),
            instance: resolveInstanceName(first.instanceCode),
            app: first.fileName || "-",
            files: group.length,
            created: first.createdAtText,
            status: first.statusText,
            applyCode: first.applyCode,
            dependencyFiles: group.map(g => ({ name: g.fileName, hash: g.fileHash || "-" })),
          };
        }));
      })
      .catch((e: ApiError) => setError(e.message));
  }

  // 加载"文件导出审核"表格：不分组，每条 AuditInfo 对应一行，与真实的
  // `dv audit list --type export`（按文件展示）语义一致。
  function loadExportsTable() {
    if (preview) {
      setMockExports(MOCK_DOMAIN_EXPORTS_TABLE);
      return;
    }
    if (!code) return;
    auditApi.list("export", code)
      .then(({ audits }) => {
        setMockExports(audits.map(a => ({
          applicant: resolveDisplayName(a.applicantUserId),
          instance: resolveInstanceName(a.instanceCode),
          fileSize: formatFileSize(a.fileSize),
          created: a.createdAtText,
          status: a.statusText,
          applyCode: a.applyCode,
          fileCode: a.fileCode,
          fileName: a.fileName,
        })));
      })
      .catch((e: ApiError) => setError(e.message));
  }

  useEffect(loadInstancesTable, [preview, code, instances, domain]);
  useEffect(loadWhitelistTable, [preview, code, instances, domain]);
  useEffect(loadExportsTable, [preview, code, instances, domain]);

  function StatusTag({ status }: { status: string }) {
    const colorMap: Record<string, { bg: string; text: string; border: string }> = {
      "运行中": { bg: "#ECFDF5", text: "#059669", border: "#86EFAC" },
      "待审核": { bg: "#FFFBEB", text: "#D97706", border: "#FCD34D" },
      "已结束": { bg: "#F5F5F5", text: "#999", border: "#d9d9d9" },
      "已授权": { bg: "#E6F4FF", text: "var(--color-primary)", border: "#91CAFF" },
      "已拒绝": { bg: "#FEF2F2", text: "#C10007", border: "#FFA2A2" },
    };
    const c = colorMap[status] || { bg: "#F5F5F5", text: "#999", border: "#d9d9d9" };
    return (
      <span style={{
        display: "inline-flex",
        alignItems: "center",
        height: 24,
        paddingLeft: 8,
        paddingRight: 8,
        borderRadius: "var(--radius-badge)",
        fontSize: "var(--font-small)",
        background: c.bg,
        border: `0.65px solid ${c.border}`,
        color: c.text,
        whiteSpace: "nowrap",
      }}>{status}</span>
    );
  }

  useEffect(() => {
    setError("");
    const localDomain = domains.find((d) => d.domainCode === code);
    if (localDomain) {
      setDomain(localDomain);
      return;
    }
    domainApi.detail(code).then(setDomain).catch((e: ApiError) => {
      const fallback = domains[0];
      if (fallback) {
        setDomain(fallback);
      } else {
        setError(e.message);
      }
    });
  }, [code, domains]);

  const isDeactivated = domain?.statusText === "已停用";

  const handleDeactivate = () => {
    if (!domain || isDeactivated) return;
    const updated = {
      ...domain,
      domainStatus: 0,
      statusText: "已停用",
    };
    setDomain(updated);
    onUpdateDomain?.(updated);
  };

  const handleAddUser = () => {
    if (!newAccount.trim() || !domain || !onUpdateDomain) return;
    const updated = {
      ...domain,
      visibleUsers: [
        ...(domain.visibleUsers || []),
        {
          account: newAccount.trim(),
          authUserId: newAccount.trim(),
          authUserName: newAccount.trim(),
          displayName: newAccount.trim(),
        },
      ],
    };
    setDomain(updated);
    onUpdateDomain(updated);
    setNewAccount("");
    setShowUserModal(false);
  };

  const handleRemoveUser = (account: string) => {
    if (!domain || !onUpdateDomain) return;
    const updated = {
      ...domain,
      visibleUsers: (domain.visibleUsers || []).filter((u) => u.account !== account),
    };
    setDomain(updated);
    onUpdateDomain(updated);
  };

  if (error) return <ErrorNotice message={error} />;
  if (!domain) return <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)" }}>加载中…</div>;

  return (
    <div style={{ display: "flex", flexDirection: "column", minHeight: "calc(100vh - 64px)" }}>
      <header style={{ display: "flex", alignItems: "center", justifyContent: "space-between", marginBottom: 32 }}>
        <h1 style={{ fontSize: "24px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
          {domain.domainName}
        </h1>
        <div style={{ display: "flex", alignItems: "center", gap: 16 }}>
          <a
            href="#"
            onClick={(e) => { e.preventDefault(); setShowGuide(true); setGuideStep(1); }}
            style={{ fontSize: "var(--font-body)", color: "var(--color-primary)", textDecoration: "none" }}
          >
            查看功能介绍
          </a>
          <button
            ref={createInstanceBtnRef}
            onClick={() => { if (!isDeactivated) navigate(`/domains/${code}/instances/create`); }}
            style={{
              display: "flex",
              alignItems: "center",
              gap: 8,
              height: 36,
              padding: "0 16px",
              borderRadius: "var(--radius-button)",
              background: isDeactivated ? "#f5f5f5" : "#FFFFFF",
              color: isDeactivated ? "#d9d9d9" : "var(--color-primary)",
              border: isDeactivated ? "1px solid #e8e8e8" : "1px solid var(--color-primary)",
              cursor: isDeactivated ? "not-allowed" : "pointer",
              fontSize: "var(--font-body)",
              fontWeight: 500,
              transition: "background-color 120ms, border-color 120ms",
              boxShadow: showGuide && guideStep === 2 ? "0 0 0 4px rgba(255,255,255,0.9), 0 0 0 8px rgba(30,58,138,0.3)" : "none",
              position: "relative",
              zIndex: showGuide && guideStep === 2 ? 1002 : "auto",
            }}
            onMouseEnter={(e) => {
              if (!isDeactivated) e.currentTarget.style.backgroundColor = "#E8F0FE";
            }}
            onMouseLeave={(e) => {
              if (!isDeactivated) e.currentTarget.style.backgroundColor = "#FFFFFF";
            }}
            onMouseDown={(e) => {
              if (!isDeactivated) e.currentTarget.style.backgroundColor = "#D0E0FA";
            }}
            onMouseUp={(e) => {
              if (!isDeactivated) e.currentTarget.style.backgroundColor = "#FFFFFF";
            }}
          >
            <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
              <polygon points="5 3 19 12 5 21 5 3" />
            </svg>
            创建安全域实例
          </button>
          <div style={{ position: "relative" }}>
            <button
              ref={encryptBtnRef}
              onClick={() => { if (!isDeactivated) { setShowEncryptModal(true); setSelectedFileName(""); } }}
              style={{
                display: "flex",
                alignItems: "center",
                gap: 8,
                height: 36,
                padding: "0 16px",
                borderRadius: "var(--radius-button)",
                background: isDeactivated ? "#f5f5f5" : "var(--color-primary)",
                color: isDeactivated ? "#d9d9d9" : "var(--color-primary-text)",
                border: isDeactivated ? "1px solid #e8e8e8" : "none",
                cursor: isDeactivated ? "not-allowed" : "pointer",
                fontSize: "var(--font-body)",
                fontWeight: 500,
                transition: "background-color 120ms",
                boxShadow: showGuide ? "0 0 0 4px rgba(255,255,255,0.9), 0 0 0 8px rgba(30,58,138,0.3)" : "none",
                position: "relative",
                zIndex: showGuide ? 1002 : "auto",
              }}
              onMouseEnter={(e) => {
                if (!isDeactivated) e.currentTarget.style.backgroundColor = "#2A6A9A";
              }}
              onMouseLeave={(e) => {
                if (!isDeactivated) e.currentTarget.style.backgroundColor = "var(--color-primary)";
              }}
              onMouseDown={(e) => {
                if (!isDeactivated) e.currentTarget.style.backgroundColor = "#063367";
              }}
              onMouseUp={(e) => {
                if (!isDeactivated) e.currentTarget.style.backgroundColor = "var(--color-primary)";
              }}
            >
              <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                <path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4" />
                <polyline points="7 10 12 15 17 10" />
                <line x1="12" y1="15" x2="12" y2="3" />
              </svg>
              加密文件至此安全域
            </button>
          </div>
        </div>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16, flex: 1 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>名称</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {domain.domainName}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>创建方</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {domain.creatorDisplayName || domain.creatorUserId}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <StatusBadge status={domain.statusText} />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>创建时间</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {domain.createdAtText}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <div style={{ display: "flex", alignItems: "center", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>费用承担方</span>
                <div
                  style={{
                    position: "relative",
                    display: "flex",
                    alignItems: "center",
                    justifyContent: "center",
                  }}
                  onMouseEnter={() => setShowTooltip(true)}
                  onMouseLeave={() => setShowTooltip(false)}
                >
                  <span style={{
                    width: 16,
                    height: 16,
                    borderRadius: "50%",
                    background: "var(--bg-gray)",
                    color: "var(--text-caption)",
                    fontSize: "var(--font-small)",
                    display: "flex",
                    alignItems: "center",
                    justifyContent: "center",
                    cursor: "help",
                  }}>?</span>
                  {showTooltip && (
                    <div style={{
                      position: "absolute",
                      top: "100%",
                      left: 0,
                      marginTop: 8,
                      padding: "8px 12px",
                      background: "var(--color-primary)",
                      color: "var(--color-primary-text)",
                      fontSize: "var(--font-caption)",
                      borderRadius: 4,
                      whiteSpace: "nowrap",
                      zIndex: 100,
                      boxShadow: "0 2px 8px rgba(0,0,0,0.15)",
                    }}>
                      安全域实例化后产生的费用由谁支付
                    </div>
                  )}
                </div>
              </div>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {domain.payerText || "安全域创建方"}
              </span>
            </div>
          </div>
          <div style={{ display: "flex", flexDirection: "column", gap: 4, marginTop: 24 }}>
            <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>描述</span>
              {!editingDescription && (
                <a
                  href="#"
                  onClick={(e) => {
                    e.preventDefault();
                    setEditDescriptionText(domain.remarks || "");
                    setEditingDescription(true);
                  }}
                  style={{ display: "flex", alignItems: "center", gap: 4, fontSize: "var(--font-body)", color: "var(--color-primary)", textDecoration: "none" }}
                >
                  <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                    <path d="M17 3a2.85 2.83 0 1 1 4 4L7.5 20.5 2 22l1.5-5.5Z" />
                    <polyline points="13 2 13 9 16 9" />
                  </svg>
                  编辑
                </a>
              )}
            </div>
            {editingDescription ? (
              <div style={{ display: "flex", flexDirection: "column", gap: 8 }}>
                <textarea
                  value={editDescriptionText}
                  onChange={(e) => setEditDescriptionText(e.target.value)}
                  placeholder="请输入安全域描述"
                  maxLength={500}
                  style={{
                    width: "100%",
                    minHeight: 100,
                    padding: "8px 12px",
                    borderRadius: 4,
                    border: "1px solid var(--border-field)",
                    background: "#FFFFFF",
                    fontSize: "14px",
                    color: "var(--text-label)",
                    outline: "none",
                    resize: "vertical",
                    boxSizing: "border-box",
                    fontFamily: "inherit",
                    lineHeight: 1.6,
                  }}
                />
                <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center" }}>
                  <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>{editDescriptionText.length}/500</span>
                  <div style={{ display: "flex", gap: 8 }}>
                    <button
                      onClick={() => setEditingDescription(false)}
                      style={{
                        height: 32,
                        padding: "0 16px",
                        borderRadius: 4,
                        background: "#FFFFFF",
                        color: "var(--text-label)",
                        border: "1px solid var(--border-field)",
                        cursor: "pointer",
                        fontSize: "14px",
                        transition: "background-color 120ms",
                      }}
                      onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                      onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                    >取消</button>
                    <button
                      onClick={() => {
                        if (!domain || !onUpdateDomain) return;
                        const updated = { ...domain, remarks: editDescriptionText };
                        setDomain(updated);
                        onUpdateDomain(updated);
                        setEditingDescription(false);
                      }}
                      style={{
                        height: 32,
                        padding: "0 16px",
                        borderRadius: 4,
                        border: "none",
                        background: "var(--color-primary)",
                        color: "var(--color-primary-text)",
                        cursor: "pointer",
                        fontSize: "14px",
                        transition: "background-color 120ms",
                      }}
                      onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#2A6A9A"; }}
                      onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
                    >保存</button>
                  </div>
                </div>
              </div>
            ) : (
              <p style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500, lineHeight: 1.6, margin: 0 }}>
                {domain.remarks || "暂无描述"}
              </p>
            )}
          </div>
        </Card>

        <Card
          ref={visibleUsersRef}
          style={{
            position: "relative",
            zIndex: showGuide && guideStep === 3 ? 1002 : "auto",
            ...(showGuide && guideStep === 3
              ? { boxShadow: "0 0 0 4px rgba(255,255,255,0.95), 0 0 0 8px rgba(30,58,138,0.3)" }
              : {}),
          }}
        >
          <div style={{ display: "flex", alignItems: "center", justifyContent: "space-between", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>可见用户</h3>
            <button
              onClick={() => { if (!isDeactivated) setShowUserModal(true); }}
              style={{
                display: "flex",
                alignItems: "center",
                gap: 4,
                height: 32,
                padding: "0 12px",
                borderRadius: 4,
                background: isDeactivated ? "#f5f5f5" : "#FFFFFF",
                color: isDeactivated ? "#d9d9d9" : "var(--color-primary)",
                border: isDeactivated ? "1px solid #e8e8e8" : "1px solid var(--color-primary)",
                cursor: isDeactivated ? "not-allowed" : "pointer",
                fontSize: "var(--font-body)",
                transition: "background-color 120ms, border-color 120ms",
              }}
              onMouseEnter={(e) => {
                if (!isDeactivated) e.currentTarget.style.backgroundColor = "#E8F0FE";
              }}
              onMouseLeave={(e) => {
                if (!isDeactivated) e.currentTarget.style.backgroundColor = "#FFFFFF";
              }}
              onMouseDown={(e) => {
                if (!isDeactivated) e.currentTarget.style.backgroundColor = "#D0E0FA";
              }}
              onMouseUp={(e) => {
                if (!isDeactivated) e.currentTarget.style.backgroundColor = "#FFFFFF";
              }}
            >
              <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                <path d="M12 5v14" />
                <path d="M5 12h14" />
              </svg>
              添加
            </button>
          </div>
          {domain.visibleUsers && domain.visibleUsers.length > 0 && (
            <div style={{ overflow: "hidden" }}>
              <div style={{ display: "flex", borderBottom: "1px solid #e8e8e8", minHeight: 40, alignItems: "center", padding: "0 16px" }}>
                <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550, textAlign: "left" }}>账号</div>
                <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550, textAlign: "center" }}>名称</div>
                <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550, textAlign: "right" }}>操作</div>
              </div>
              {domain.visibleUsers.map((user, idx) => (
                <div key={user.authUserId || idx} style={{ display: "flex", alignItems: "center", minHeight: 40, borderBottom: "1px solid #f0f0f0", padding: "0 16px" }}>
                  <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)", textAlign: "left" }}>{user.account}</div>
                  <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)", textAlign: "center" }}>{user.displayName}</div>
                  <div style={{ flex: 1, fontSize: "14px", textAlign: "right" }}>
                    <button
                      onClick={() => handleRemoveUser(user.account)}
                      style={{
                        border: "none",
                        background: "none",
                        color: "#ff4d4f",
                        cursor: "pointer",
                        fontSize: "14px",
                        padding: 0,
                      }}
                    >移除</button>
                  </div>
                </div>
              ))}
            </div>
          )}
        </Card>

        {/* 添加可见用户弹窗 */}
        {showUserModal && (
          <div
            onClick={() => { setShowUserModal(false); setNewAccount(""); }}
            style={{
              position: "fixed",
              inset: 0,
              background: "rgba(0, 0, 0, 0.5)",
              display: "flex",
              alignItems: "center",
              justifyContent: "center",
              zIndex: 1000,
            }}
          >
            <div
              onClick={(e) => e.stopPropagation()}
              style={{
                width: 550,
                background: "#FFFFFF",
                borderRadius: 8,
                padding: 32,
                boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
              }}
            >
              {/* Header */}
              <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 24 }}>
                <h2 style={{ fontSize: "20px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>添加可见用户</h2>
                <button
                  onClick={() => { setShowUserModal(false); setNewAccount(""); }}
                  style={{ border: "none", background: "none", cursor: "pointer", fontSize: "22px", color: "#999", padding: "0 4px", lineHeight: 1 }}
                >×</button>
              </div>

              {/* Body */}
              <div style={{ marginBottom: 16 }}>
                <label style={{ display: "block", fontSize: "16px", color: "var(--text-label)", fontWeight: 500, marginBottom: 8 }}>典枢号：</label>
                <input
                  type="text"
                  value={newAccount}
                  onChange={(e) => setNewAccount(e.target.value)}
                  placeholder="请输对方的典枢号以添加可见用户"
                  style={{
                    width: "100%",
                    height: 40,
                    padding: "0 12px",
                    borderRadius: 4,
                    border: "1px solid var(--color-primary)",
                    background: "#FFFFFF",
                    fontSize: "14px",
                    color: "var(--text-label)",
                    outline: "none",
                    boxSizing: "border-box",
                  }}
                />
                {/* 帮助链接 */}
                <div style={{ display: "flex", alignItems: "center", gap: 6, marginTop: 8 }}>
                  <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="var(--color-primary)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                    <circle cx="12" cy="12" r="10" />
                    <path d="M12 16v-4" />
                    <path d="M12 8h.01" />
                  </svg>
                  <a
                    href="#"
                    style={{ fontSize: "14px", color: "var(--color-primary)", textDecoration: "underline", cursor: "pointer" }}
                    onClick={(e) => e.preventDefault()}
                  >
                    什么是典枢号？
                  </a>
                </div>
              </div>

              {/* Footer */}
              <div style={{ display: "flex", justifyContent: "flex-end", gap: 12, position: "relative", paddingTop: 8 }}>
                <button
                  onClick={() => { setShowUserModal(false); setNewAccount(""); }}
                  style={{
                    height: 36,
                    padding: "0 16px",
                    borderRadius: 4,
                    background: "#FFFFFF",
                    color: "var(--text-label)",
                    border: "1px solid #e8e8e8",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                  onMouseDown={(e) => { e.currentTarget.style.backgroundColor = "#D0E0FA"; }}
                  onMouseUp={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                >取消</button>

                {/* 添加按钮 + Tooltip */}
                <div
                  style={{ position: "relative" }}
                  onMouseEnter={(e) => {
                    if (!isDeactivated) return;
                    const tooltip = e.currentTarget.querySelector(".add-user-tooltip") as HTMLElement;
                    if (tooltip) tooltip.style.display = "block";
                  }}
                  onMouseLeave={(e) => {
                    const tooltip = e.currentTarget.querySelector(".add-user-tooltip") as HTMLElement;
                    if (tooltip) tooltip.style.display = "none";
                  }}
                >
                  {/* Tooltip */}
                  {isDeactivated && (
                    <div
                      className="add-user-tooltip"
                      style={{
                        display: "none",
                        position: "absolute",
                        bottom: "100%",
                        left: "50%",
                        transform: "translateX(-50%)",
                        marginBottom: 8,
                        background: "#1e3a8a",
                        color: "#FFFFFF",
                        fontSize: "12px",
                        padding: "6px 12px",
                        borderRadius: 4,
                        whiteSpace: "nowrap",
                        pointerEvents: "none",
                        zIndex: 10,
                      }}
                    >
                      安全域已停用，暂不支持该操作
                      {/* 三角箭头 */}
                      <div
                        style={{
                          position: "absolute",
                          top: "100%",
                          left: "50%",
                          transform: "translateX(-50%)",
                          width: 0,
                          height: 0,
                          borderLeft: "6px solid transparent",
                          borderRight: "6px solid transparent",
                          borderTop: "6px solid #1e3a8a",
                        }}
                      />
                    </div>
                  )}
                  <button
                    disabled={isDeactivated || !newAccount.trim()}
                    onClick={handleAddUser}
                    style={{
                      height: 36,
                      padding: "0 16px",
                      borderRadius: 4,
                      border: "none",
                      cursor: isDeactivated || !newAccount.trim() ? "not-allowed" : "pointer",
                      fontSize: "14px",
                      background: isDeactivated || !newAccount.trim() ? "#a0aec0" : "var(--color-primary)",
                      color: "#FFFFFF",
                    }}
                  >添加</button>
                </div>
              </div>
            </div>
          </div>
        )}

        {/* 加密文件 */}
        <Card>
          <div style={{ marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>加密文件</h3>
          </div>
          <div style={{ overflow: "hidden" }}>
            <div style={{ display: "flex", borderBottom: "1px solid #e8e8e8", minHeight: 40, alignItems: "center", padding: "0 16px" }}>
              <div style={{ flex: 1.5, fontSize: "14px", color: "#314158", fontWeight: 550 }}>文件名称</div>
              <div style={{ flex: 2, fontSize: "14px", color: "#314158", fontWeight: 550 }}>文件保存目录</div>
              <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550 }}>加密时间</div>
              <div style={{ flex: 0.8, fontSize: "14px", color: "#314158", fontWeight: 550 }}>文件大小</div>
              <div style={{ flex: 0.8, fontSize: "14px", color: "#314158", fontWeight: 550, textAlign: "right" }}>操作</div>
            </div>
            {encryptedFiles.map((file, i) => (
              <div key={i} style={{ display: "flex", alignItems: "center", minHeight: 40, borderBottom: i < 1 ? "1px solid #f0f0f0" : "none", padding: "0 16px" }}>
                <div style={{ flex: 1.5, fontSize: "14px", color: "var(--text-label)" }}>{file.name}</div>
                <div style={{ flex: 2, fontSize: "14px", color: "var(--color-primary)", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }} title={file.path}>{file.path}</div>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)" }}>{file.time}</div>
                <div style={{ flex: 0.8, fontSize: "14px", color: "var(--text-label)" }}>{file.size}</div>
                <div style={{ flex: 0.8, fontSize: "14px", textAlign: "right" }}>
                  <span
                    style={{ color: "var(--color-primary)", cursor: "pointer" }}
                    onClick={() => {
                      const isInterrupt = file.status === "传输中断";
                      setTransferStatus(isInterrupt ? "传输中" : file.status);
                      if (isInterrupt) setTransferEndStatus("传输中断");
                      setShowTransferModal(true);
                    }}
                  >生成取件码</span>
                </div>
              </div>
            ))}
          </div>
          <div style={{ display: "flex", justifyContent: "center", marginTop: 16 }}>
            <div style={{ display: "flex", gap: 4, fontSize: "14px", alignItems: "center" }}>
              <span style={{ padding: "4px 10px", background: "var(--color-primary)", color: "#fff", borderRadius: 4, cursor: "pointer" }}>1</span>
            </div>
          </div>
        </Card>

        {/* 相关安全域实例 */}
        <Card
          ref={instancesCardRef}
          style={{
            position: "relative",
            zIndex: showGuide && guideStep === 4 ? 1002 : "auto",
            ...(showGuide && guideStep === 4
              ? { boxShadow: "0 0 0 4px rgba(255,255,255,0.95), 0 0 0 8px rgba(30,58,138,0.3)" }
              : {}),
          }}
        >
          <div style={{ display: "flex", alignItems: "center", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>相关安全域实例</h3>
          </div>
          <div style={{ overflow: "hidden" }}>
            <div style={{ display: "flex", borderBottom: "1px solid #e8e8e8", minHeight: 40, alignItems: "center", padding: "0 16px" }}>
              <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550 }}>申请方</div>
              <div style={{ flex: 1.5, fontSize: "14px", color: "#314158", fontWeight: 550 }}>安全域实例名称</div>
              <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550 }}>创建时间</div>
              <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550 }}>授权有效期</div>
              <div style={{ flex: 0.7, fontSize: "14px", color: "#314158", fontWeight: 550 }}>状态</div>
              <div style={{ flex: 0.5, fontSize: "14px", color: "#314158", fontWeight: 550, textAlign: "right" }}>操作</div>
            </div>
            {mockInstances.slice((instancePage - 1) * pageSize, instancePage * pageSize).map((item, i) => (
              <div key={i} style={{ display: "flex", alignItems: "center", minHeight: 40, borderBottom: "1px solid #f0f0f0", padding: "0 16px" }}>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)" }}>{item.applicant}</div>
                <div style={{ flex: 1.5, fontSize: "14px", color: "var(--text-label)" }}>{item.name}</div>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)" }}>{item.created}</div>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)" }}>{item.expiry}</div>
                <div style={{ flex: 0.7, fontSize: "14px" }}><StatusTag status={item.status} /></div>
                <div style={{ flex: 0.5, fontSize: "14px", textAlign: "right" }}>
                  <span
                    style={{ color: "var(--color-primary)", cursor: "pointer" }}
                    onClick={() => {
                      setSelectedInstance(item);
                      setShowInstanceModal(true);
                    }}
                  >查看</span>
                </div>
              </div>
            ))}
          </div>
          <div style={{ display: "flex", justifyContent: "center", marginTop: 16 }}>
            <div style={{ display: "flex", gap: 4, fontSize: "14px", alignItems: "center" }}>
              {Array.from({ length: Math.ceil(mockInstances.length / pageSize) }, (_, i) => (
                <span key={i}
                  onClick={() => setInstancePage(i + 1)}
                  style={{
                    padding: "4px 10px",
                    background: instancePage === i + 1 ? "var(--color-primary)" : "transparent",
                    color: instancePage === i + 1 ? "#fff" : "var(--text-label)",
                    borderRadius: 4,
                    cursor: "pointer",
                    border: instancePage === i + 1 ? "none" : "1px solid #e8e8e8",
                  }}
                >{i + 1}</span>
              ))}
            </div>
          </div>
        </Card>

        {/* 应用白名单审核 */}
        <Card
          ref={whitelistCardRef}
          style={{
            position: "relative",
            zIndex: showGuide && guideStep === 5 ? 1002 : "auto",
            ...(showGuide && guideStep === 5
              ? { boxShadow: "0 0 0 4px rgba(255,255,255,0.95), 0 0 0 8px rgba(30,58,138,0.3)" }
              : {}),
          }}
        >
          <div style={{ display: "flex", alignItems: "center", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>应用白名单审核</h3>
          </div>
          <div style={{ overflow: "hidden" }}>
            <div style={{ display: "flex", borderBottom: "1px solid #e8e8e8", minHeight: 40, alignItems: "center", padding: "0 16px" }}>
              <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550 }}>申请方</div>
              <div style={{ flex: 1.5, fontSize: "14px", color: "#314158", fontWeight: 550 }}>安全域实例名称</div>
              <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550 }}>应用名称</div>
              <div style={{ flex: 0.6, fontSize: "14px", color: "#314158", fontWeight: 550 }}>文件数量</div>
              <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550 }}>创建时间</div>
              <div style={{ flex: 0.7, fontSize: "14px", color: "#314158", fontWeight: 550 }}>状态</div>
              <div style={{ flex: 0.5, fontSize: "14px", color: "#314158", fontWeight: 550, textAlign: "right" }}>操作</div>
            </div>
            {mockWhitelist.slice((whitelistPage - 1) * pageSize, whitelistPage * pageSize).map((item, i) => (
              <div key={i} style={{ display: "flex", alignItems: "center", minHeight: 40, borderBottom: "1px solid #f0f0f0", padding: "0 16px" }}>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)" }}>{item.applicant}</div>
                <div style={{ flex: 1.5, fontSize: "14px", color: "var(--text-label)" }}>{item.instance}</div>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)" }}>{item.app}</div>
                <div style={{ flex: 0.6, fontSize: "14px", color: "var(--text-label)" }}>{item.files}</div>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)" }}>{item.created}</div>
                <div style={{ flex: 0.7, fontSize: "14px" }}><StatusTag status={item.status} /></div>
                <div style={{ flex: 0.5, fontSize: "14px", textAlign: "right" }}>
                  <span
                    style={{ color: "var(--color-primary)", cursor: "pointer" }}
                    onClick={() => {
                      setSelectedWhitelist({
                        applyId: item.applyCode || "1212312313",
                        applicant: item.applicant,
                        instance: item.instance,
                        app: item.app,
                        created: item.created,
                        expiry: "2026-5-19",
                        status: item.status,
                        files: item.files,
                        dependencyFiles: item.dependencyFiles || [
                          { name: "python3.8", hash: "d65b808b9...c3d0d13c6" },
                          { name: "libc-2.31.so", hash: "d65b808b9...c3d0d13c6" },
                          { name: "libpthread-2.31.so", hash: "d65b808b9...c3d0d13c6" },
                        ],
                        applyCode: item.applyCode,
                      });
                      setShowWhitelistModal(true);
                    }}
                  >查看</span>
                </div>
              </div>
            ))}
          </div>
          <div style={{ display: "flex", justifyContent: "center", marginTop: 16 }}>
            <div style={{ display: "flex", gap: 4, fontSize: "14px", alignItems: "center" }}>
              {Array.from({ length: Math.ceil(mockWhitelist.length / pageSize) }, (_, i) => (
                <span key={i}
                  onClick={() => setWhitelistPage(i + 1)}
                  style={{
                    padding: "4px 10px",
                    background: whitelistPage === i + 1 ? "var(--color-primary)" : "transparent",
                    color: whitelistPage === i + 1 ? "#fff" : "var(--text-label)",
                    borderRadius: 4,
                    cursor: "pointer",
                    border: whitelistPage === i + 1 ? "none" : "1px solid #e8e8e8",
                  }}
                >{i + 1}</span>
              ))}
            </div>
          </div>
        </Card>

        {/* 文件导出审核 */}
        <Card
          ref={exportCardRef}
          style={{
            position: "relative",
            zIndex: showGuide && guideStep === 6 ? 1002 : "auto",
            ...(showGuide && guideStep === 6
              ? { boxShadow: "0 0 0 4px rgba(255,255,255,0.95), 0 0 0 8px rgba(30,58,138,0.3)" }
              : {}),
          }}
        >
          <div style={{ display: "flex", alignItems: "center", marginBottom: 16 }}>
            <h3 style={{ fontSize: "var(--font-body)", color: "var(--text-heading)", margin: 0 }}>文件导出审核</h3>
          </div>
          <div style={{ overflow: "hidden" }}>
            <div style={{ display: "flex", borderBottom: "1px solid #e8e8e8", minHeight: 40, alignItems: "center", padding: "0 16px" }}>
              <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550 }}>申请方</div>
              <div style={{ flex: 1.5, fontSize: "14px", color: "#314158", fontWeight: 550 }}>安全域实例名称</div>
              <div style={{ flex: 0.8, fontSize: "14px", color: "#314158", fontWeight: 550 }}>文件大小</div>
              <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550 }}>创建时间</div>
              <div style={{ flex: 0.7, fontSize: "14px", color: "#314158", fontWeight: 550 }}>状态</div>
              <div style={{ flex: 0.5, fontSize: "14px", color: "#314158", fontWeight: 550, textAlign: "right" }}>操作</div>
            </div>
            {mockExports.slice((exportPage - 1) * pageSize, exportPage * pageSize).map((item, i) => (
              <div key={i} style={{ display: "flex", alignItems: "center", minHeight: 40, borderBottom: "1px solid #f0f0f0", padding: "0 16px" }}>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)" }}>{item.applicant}</div>
                <div style={{ flex: 1.5, fontSize: "14px", color: "var(--text-label)" }}>{item.instance}</div>
                <div style={{ flex: 0.8, fontSize: "14px", color: "var(--text-label)" }}>{item.fileSize}</div>
                <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)" }}>{item.created}</div>
                <div style={{ flex: 0.7, fontSize: "14px" }}><StatusTag status={item.status} /></div>
                <div style={{ flex: 0.5, fontSize: "14px", textAlign: "right" }}>
                  <span
                    style={{ color: "var(--color-primary)", cursor: "pointer" }}
                    onClick={() => {
                      setSelectedExport({
                        applyId: item.applyCode || "1212312313",
                        applicant: item.applicant,
                        instance: item.instance,
                        fileSize: item.fileSize,
                        created: item.created,
                        status: item.status,
                        files: item.applyCode ? 1 : 523,
                        fileName: item.fileName || "授权文件.rar",
                        applyCode: item.applyCode,
                        fileCode: item.fileCode,
                      });
                      setShowExportModal(true);
                    }}
                  >查看</span>
                </div>
              </div>
            ))}
          </div>
          <div style={{ display: "flex", justifyContent: "center", marginTop: 16 }}>
            <div style={{ display: "flex", gap: 4, fontSize: "14px", alignItems: "center" }}>
              {Array.from({ length: Math.ceil(mockExports.length / pageSize) }, (_, i) => (
                <span key={i}
                  onClick={() => setExportPage(i + 1)}
                  style={{
                    padding: "4px 10px",
                    background: exportPage === i + 1 ? "var(--color-primary)" : "transparent",
                    color: exportPage === i + 1 ? "#fff" : "var(--text-label)",
                    borderRadius: 4,
                    cursor: "pointer",
                    border: exportPage === i + 1 ? "none" : "1px solid #e8e8e8",
                  }}
                >{i + 1}</span>
              ))}
            </div>
          </div>
        </Card>
      </div>

      <div style={{ marginTop: "auto", paddingTop: 24, display: "flex", justifyContent: "center", gap: 12 }}>
        {/* 归档/恢复按钮 - 已停用时不显示 */}
        {!isDeactivated && (
        <div style={{ position: "relative" }}>
          <button
            onClick={() => {
              if (!domain) return;
              const updated = { ...domain, isArchived: !domain.isArchived };
              setDomain(updated);
              onUpdateDomain?.(updated);
              navigate("/domains");
            }}
            onMouseEnter={(e) => {
              e.currentTarget.style.backgroundColor = "#E8F0FE";
              const tooltip = e.currentTarget.parentElement?.querySelector(".archive-tooltip") as HTMLElement;
              if (tooltip) tooltip.style.display = "block";
            }}
            onMouseLeave={(e) => {
              e.currentTarget.style.backgroundColor = "#FFFFFF";
              const tooltip = e.currentTarget.parentElement?.querySelector(".archive-tooltip") as HTMLElement;
              if (tooltip) tooltip.style.display = "none";
            }}
            style={{
              height: 36,
              padding: "0 24px",
              borderRadius: "var(--radius-button)",
              background: "#FFFFFF",
              color: "var(--color-primary)",
              border: "1px solid var(--color-primary)",
              cursor: "pointer",
              fontSize: "var(--font-body)",
              transition: "background-color 120ms",
            }}
          >
            {domain?.isArchived ? "恢复此安全域" : "归档此安全域"}
          </button>
          {/* Tooltip */}
          <div
            className="archive-tooltip"
            style={{
              display: "none",
              position: "absolute",
              bottom: "100%",
              left: "50%",
              transform: "translateX(-50%)",
              marginBottom: 8,
              background: "var(--color-primary)",
              color: "#FFFFFF",
              fontSize: "13px",
              padding: "6px 12px",
              borderRadius: 4,
              whiteSpace: "nowrap",
              boxShadow: "0 2px 8px rgba(0,0,0,0.15)",
              pointerEvents: "none",
              zIndex: 10,
            }}
          >
            {domain?.isArchived
              ? "将此安全域移回安全域目录，原有配置保持不变"
              : "将此安全域移至归档目录，数据与功能保持不变"}
            <div style={{
              position: "absolute",
              top: "100%",
              left: "50%",
              transform: "translateX(-50%)",
              borderLeft: "5px solid transparent",
              borderRight: "5px solid transparent",
              borderTop: "5px solid var(--color-primary)",
            }} />
          </div>
        </div>
        )}

        <button
          onClick={isDeactivated ? () => setShowRemoveConfirmModal(true) : handleDeactivate}
          disabled={false}
          style={{
            height: 36,
            padding: "0 24px",
            borderRadius: "var(--radius-button)",
            background: "#FFFFFF",
            color: "#ff4d4f",
            border: "1px solid #ff4d4f",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            transition: "background-color 120ms, border-color 120ms",
          }}
          onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#fff1f0"; }}
          onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
          onMouseDown={(e) => { e.currentTarget.style.backgroundColor = "#ffccc7"; }}
          onMouseUp={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
        >
          {isDeactivated ? "移除此安全域" : "停用此安全域"}
        </button>
      </div>

      {/* 安全域实例申请弹窗 */}
      {showInstanceModal && selectedInstance && (
        <div
          onClick={() => { setShowInstanceModal(false); setSelectedInstance(null); }}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 32 }}>
              <h2 style={{ fontSize: "22px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                安全域实例申请
              </h2>
              <button
                onClick={() => { setShowInstanceModal(false); setSelectedInstance(null); }}
                style={{ border: "none", background: "none", cursor: "pointer", fontSize: "24px", color: "#999", padding: "0 4px", lineHeight: 1 }}
              >×</button>
            </div>

            {/* 弹窗内容 Grid 两列布局 */}
            <div style={{
              display: "grid",
              gridTemplateColumns: "1fr 1fr",
              gap: "32px 90px",
              marginBottom: 40,
            }}>
              {/* 左列第一行：实例化费用 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>实例化费用</span>
                <span style={{ fontSize: "26px", color: "#FF5736", fontWeight: "bold" }}>
                  {selectedInstance.fee}
                </span>
              </div>

              {/* 右列第一行：状态 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
                <StatusTag status={selectedInstance.status} />
              </div>

              {/* 左列第二行：实例编号 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>实例编号</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedInstance.instanceCode}
                </span>
              </div>

              {/* 右列第二行：安全域实例大小 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域实例大小</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedInstance.size}
                </span>
              </div>

              {/* 左列第三行：申请时间 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>申请时间</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedInstance.created}
                </span>
              </div>

              {/* 左列第四行：创建方 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>创建方</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedInstance.applicant}
                </span>
              </div>

              {/* 右列第三行：授权有效期 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>授权有效期</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedInstance.expiry}
                </span>
              </div>
            </div>

            {/* 弹窗底部：仅待审核状态显示操作按钮 */}
            {selectedInstance.status === "待审核" && (
              <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
                <button
                  onClick={async () => {
                    if (preview) {
                      setMockInstances(prev => prev.map(item =>
                        item.instanceCode === selectedInstance.instanceCode
                          ? { ...item, status: "已拒绝" }
                          : item
                      ));
                      setShowInstanceModal(false);
                      setSelectedInstance(null);
                      return;
                    }
                    try {
                      await auditApi.decideInstance(selectedInstance.instanceCode, false);
                      if (onUpdateInstance) {
                        const matched = instances?.find(i => i.instanceCode === selectedInstance.instanceCode);
                        if (matched) onUpdateInstance({ ...matched, statusText: "已拒绝" });
                      }
                      setShowInstanceModal(false);
                      setSelectedInstance(null);
                      loadInstancesTable();
                    } catch (e) {
                      setError(e instanceof ApiError ? e.message : String(e));
                    }
                  }}
                  style={{
                    height: 36,
                    padding: "0 20px",
                    borderRadius: 4,
                    background: "#FFFFFF",
                    color: "var(--text-label)",
                    border: "1px solid var(--border-field)",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                >拒绝</button>
                <button
                  onClick={async () => {
                    if (preview) {
                      setMockInstances(prev => prev.map(item =>
                        item.name === selectedInstance.name && item.applicant === selectedInstance.applicant
                          ? { ...item, status: "已授权" }
                          : item
                      ));
                      // sync to App.tsx global state
                      if (onUpdateInstance && code) {
                        const matched = instances?.find(i => i.instanceCode === selectedInstance.instanceCode);
                        if (matched) {
                          onUpdateInstance({ ...matched, statusText: "已授权" });
                        }
                      }
                      setShowInstanceModal(false);
                      setSelectedInstance(null);
                      return;
                    }
                    try {
                      await auditApi.decideInstance(selectedInstance.instanceCode, true);
                      if (onUpdateInstance) {
                        const matched = instances?.find(i => i.instanceCode === selectedInstance.instanceCode);
                        if (matched) onUpdateInstance({ ...matched, statusText: "已授权" });
                      }
                      setShowInstanceModal(false);
                      setSelectedInstance(null);
                      loadInstancesTable();
                    } catch (e) {
                      setError(e instanceof ApiError ? e.message : String(e));
                    }
                  }}
                  style={{
                    height: 36,
                    padding: "0 20px",
                    borderRadius: 4,
                    border: "none",
                    background: "var(--color-primary)",
                    color: "var(--color-primary-text)",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#2A6A9A"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
                >同意</button>
              </div>
            )}
          </div>
        </div>
      )}

      {/* 应用白名单申请弹窗 */}
      {showWhitelistModal && selectedWhitelist && (
        <div
          onClick={() => { setShowWhitelistModal(false); setSelectedWhitelist(null); }}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 32 }}>
              <h2 style={{ fontSize: "22px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                应用白名单申请
              </h2>
              <button
                onClick={() => { setShowWhitelistModal(false); setSelectedWhitelist(null); }}
                style={{ border: "none", background: "none", cursor: "pointer", fontSize: "24px", color: "#999", padding: "0 4px", lineHeight: 1 }}
              >×</button>
            </div>

            {/* 基本信息 Grid 两列布局 */}
            <div style={{
              display: "grid",
              gridTemplateColumns: "1fr 1fr",
              gap: "32px 90px",
              marginBottom: 32,
            }}>
              {/* 左列第一行：申请编号 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>申请编号</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedWhitelist.applyId}
                </span>
              </div>

              {/* 右列第一行：状态 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
                <StatusTag status={selectedWhitelist.status} />
              </div>

              {/* 左列第二行：申请方 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>申请方</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedWhitelist.applicant}
                </span>
              </div>

              {/* 右列第二行：安全域实例名称 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域实例名称</span>
                <span style={{
                  fontSize: "18px",
                  color: "var(--text-label)",
                  overflow: "hidden",
                  textOverflow: "ellipsis",
                  whiteSpace: "nowrap",
                  maxWidth: "100%",
                }} title={selectedWhitelist.instance}>
                  {selectedWhitelist.instance}
                </span>
              </div>

              {/* 左列第三行：申请时间 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>申请时间</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedWhitelist.created}
                </span>
              </div>

              {/* 右列第三行：应用名称 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>应用名称</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedWhitelist.app}
                </span>
              </div>

              {/* 左列第四行：申请授权有效期至（占满左列） */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>申请授权有效期至</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedWhitelist.expiry}
                </span>
              </div>
            </div>

            {/* 下半部分：依赖文件表格 */}
            <div style={{ marginBottom: 40 }}>
              <div style={{ fontSize: "15px", color: "var(--text-caption)", marginBottom: 12 }}>
                应用白名单依赖文件
              </div>
              <div style={{ border: "1px solid #e8e8e8", borderRadius: 4, overflow: "hidden" }}>
                <div style={{
                  display: "flex",
                  background: "#fafafa",
                  borderBottom: "1px solid #e8e8e8",
                  minHeight: 36,
                  alignItems: "center",
                  padding: "0 16px",
                }}>
                  <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550, textAlign: "center" }}>文件名</div>
                  <div style={{ flex: 1, fontSize: "14px", color: "#314158", fontWeight: 550, textAlign: "center" }}>哈希值</div>
                </div>
                <div style={{ maxHeight: 200, overflowY: "auto" }}>
                  {selectedWhitelist.dependencyFiles.map((file, i) => (
                    <div key={i} style={{
                      display: "flex",
                      alignItems: "center",
                      minHeight: 40,
                      borderBottom: i < selectedWhitelist.dependencyFiles.length - 1 ? "1px solid #f0f0f0" : "none",
                      padding: "0 16px",
                    }}>
                      <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)", textAlign: "center" }}>{file.name}</div>
                      <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)", fontFamily: "monospace", textAlign: "center" }}>{file.hash}</div>
                    </div>
                  ))}
                </div>
              </div>
            </div>

            {/* 弹窗底部：仅待审核状态显示操作按钮 */}
            {selectedWhitelist.status === "待审核" && (
              <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
                <button
                  onClick={async () => {
                    if (preview) {
                      setMockWhitelist(prev => prev.map(item =>
                        item.applicant === selectedWhitelist.applicant && item.instance === selectedWhitelist.instance && item.app === selectedWhitelist.app
                          ? { ...item, status: "已拒绝" }
                          : item
                      ));
                      setShowWhitelistModal(false);
                      setSelectedWhitelist(null);
                      return;
                    }
                    if (!selectedWhitelist.applyCode) {
                      setShowWhitelistModal(false);
                      setSelectedWhitelist(null);
                      return;
                    }
                    try {
                      await auditApi.decide(selectedWhitelist.applyCode, false);
                      setShowWhitelistModal(false);
                      setSelectedWhitelist(null);
                      loadWhitelistTable();
                    } catch (e) {
                      setError(e instanceof ApiError ? e.message : String(e));
                    }
                  }}
                  style={{
                    height: 36,
                    padding: "0 20px",
                    borderRadius: 4,
                    background: "#FFFFFF",
                    color: "var(--text-label)",
                    border: "1px solid var(--border-field)",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                >拒绝</button>
                <button
                  onClick={async () => {
                    if (preview) {
                      setMockWhitelist(prev => prev.map(item =>
                        item.applicant === selectedWhitelist.applicant && item.instance === selectedWhitelist.instance && item.app === selectedWhitelist.app
                          ? { ...item, status: "已授权" }
                          : item
                      ));
                      setShowWhitelistModal(false);
                      setSelectedWhitelist(null);
                      return;
                    }
                    if (!selectedWhitelist.applyCode) {
                      setShowWhitelistModal(false);
                      setSelectedWhitelist(null);
                      return;
                    }
                    try {
                      await auditApi.decide(selectedWhitelist.applyCode, true);
                      setShowWhitelistModal(false);
                      setSelectedWhitelist(null);
                      loadWhitelistTable();
                    } catch (e) {
                      setError(e instanceof ApiError ? e.message : String(e));
                    }
                  }}
                  style={{
                    height: 36,
                    padding: "0 20px",
                    borderRadius: 4,
                    border: "none",
                    background: "var(--color-primary)",
                    color: "var(--color-primary-text)",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#2A6A9A"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
                >同意</button>
              </div>
            )}
          </div>
        </div>
      )}

      {/* 文件导出申请弹窗 */}
      {showExportModal && selectedExport && (
        <div
          onClick={() => { setShowExportModal(false); setSelectedExport(null); }}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 32 }}>
              <h2 style={{ fontSize: "22px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                文件导出申请
              </h2>
              <button
                onClick={() => { setShowExportModal(false); setSelectedExport(null); }}
                style={{ border: "none", background: "none", cursor: "pointer", fontSize: "24px", color: "#999", padding: "0 4px", lineHeight: 1 }}
              >×</button>
            </div>

            {/* 基本信息 Grid 两列布局 */}
            <div style={{
              display: "grid",
              gridTemplateColumns: "1fr 1fr",
              gap: "32px 90px",
              marginBottom: 32,
            }}>
              {/* 左列第一行：申请编号 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>申请编号</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedExport.applyId}
                </span>
              </div>

              {/* 右列第一行：状态 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
                <StatusTag status={selectedExport.status} />
              </div>

              {/* 左列第二行：申请方 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>申请方</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedExport.applicant}
                </span>
              </div>

              {/* 右列第二行：申请时间 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>申请时间</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedExport.created}
                </span>
              </div>

              {/* 左列第三行：文件数量 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>文件数量</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedExport.files}
                </span>
              </div>

              {/* 右列第三行：文件大小 */}
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>文件大小</span>
                <span style={{ fontSize: "18px", color: "var(--text-label)" }}>
                  {selectedExport.fileSize}
                </span>
              </div>
            </div>

            {/* 下半部分：文件展示 */}
            <div style={{ marginBottom: 40 }}>
              <div style={{ fontSize: "15px", color: "var(--text-caption)", marginBottom: 12 }}>
                申请导出的文件
              </div>
              <div style={{
                border: "1px solid #e8e8e8",
                borderRadius: 4,
                background: "#FFFFFF",
                padding: 16,
                display: "flex",
                alignItems: "center",
                gap: 12,
              }}>
                <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="var(--color-primary)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <path d="M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z" />
                  <polyline points="14 2 14 8 20 8" />
                  <line x1="16" y1="13" x2="8" y2="13" />
                  <line x1="16" y1="17" x2="8" y2="17" />
                  <polyline points="10 9 9 9 8 9" />
                </svg>
                <span style={{ fontSize: "16px", color: "var(--text-label)" }}>
                  {selectedExport.fileName}
                </span>
              </div>
            </div>

            {/* 弹窗底部：仅待审核状态显示操作按钮 */}
            {selectedExport.status === "待审核" && (
              <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
                <button
                  onClick={async () => {
                    if (preview) {
                      setMockExports(prev => prev.map(item =>
                        item.applicant === selectedExport.applicant && item.instance === selectedExport.instance
                          ? { ...item, status: "已拒绝" }
                          : item
                      ));
                      setShowExportModal(false);
                      setSelectedExport(null);
                      return;
                    }
                    if (!selectedExport.applyCode || !selectedExport.fileCode) {
                      setShowExportModal(false);
                      setSelectedExport(null);
                      return;
                    }
                    try {
                      await auditApi.decide(selectedExport.applyCode, false, selectedExport.fileCode);
                      setShowExportModal(false);
                      setSelectedExport(null);
                      loadExportsTable();
                    } catch (e) {
                      setError(e instanceof ApiError ? e.message : String(e));
                    }
                  }}
                  style={{
                    height: 36,
                    padding: "0 20px",
                    borderRadius: 4,
                    background: "#FFFFFF",
                    color: "var(--text-label)",
                    border: "1px solid var(--border-field)",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                >拒绝</button>
                <button
                  onClick={async () => {
                    if (preview) {
                      setMockExports(prev => prev.map(item =>
                        item.applicant === selectedExport.applicant && item.instance === selectedExport.instance
                          ? { ...item, status: "已授权" }
                          : item
                      ));
                      setShowExportModal(false);
                      setSelectedExport(null);
                      return;
                    }
                    if (!selectedExport.applyCode || !selectedExport.fileCode) {
                      setShowExportModal(false);
                      setSelectedExport(null);
                      return;
                    }
                    try {
                      await auditApi.decide(selectedExport.applyCode, true, selectedExport.fileCode);
                      setShowExportModal(false);
                      setSelectedExport(null);
                      loadExportsTable();
                    } catch (e) {
                      setError(e instanceof ApiError ? e.message : String(e));
                    }
                  }}
                  style={{
                    height: 36,
                    padding: "0 20px",
                    borderRadius: 4,
                    border: "none",
                    background: "var(--color-primary)",
                    color: "var(--color-primary-text)",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#2A6A9A"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
                >同意</button>
              </div>
            )}
          </div>
        </div>
      )}

      {/* 加密文件至此安全域弹窗 */}
      {showEncryptModal && (
        <div
          onClick={() => { setShowEncryptModal(false); setSelectedFileName(""); setIsEncrypting(false); setEncryptProgress(0); setOutputPath(""); }}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 32 }}>
              <h2 style={{ fontSize: "20px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                加密文件至此安全域
              </h2>
              <button
                onClick={() => { setShowEncryptModal(false); setSelectedFileName(""); setIsEncrypting(false); setEncryptProgress(0); setOutputPath(""); }}
                style={{ border: "none", background: "none", cursor: "pointer", fontSize: "24px", color: "#999", padding: "0 4px", lineHeight: 1 }}
              >×</button>
            </div>

            {/* 弹窗内容 */}
            <div style={{ marginBottom: isEncrypting ? 24 : 40 }}>
              {/* 选择文件 */}
              <div style={{ fontSize: "16px", color: "var(--text-label)", marginBottom: 12 }}>
                <span style={{ color: "#ff4d4f" }}>*</span>选择文件
              </div>
              <div style={{ display: "flex", gap: 8 }}>
                <div
                  style={{
                    flex: 1,
                    height: 44,
                    border: "1px solid #d9d9d9",
                    borderRadius: 6,
                    background: "#FFFFFF",
                    display: "flex",
                    alignItems: "center",
                    padding: "0 12px",
                    boxSizing: "border-box",
                  }}
                >
                  <span style={{ fontSize: "14px", color: selectedFileName ? "var(--text-label)" : "#8c8c8c" }}>
                    {selectedFileName || "未选择文件"}
                  </span>
                </div>
                <button
                  onClick={() => {
                    if (!isEncrypting) {
                      const input = document.querySelector<HTMLInputElement>("#encrypt-file-input");
                      input?.click();
                    }
                  }}
                  disabled={isEncrypting}
                  style={{
                    height: 44,
                    padding: "0 20px",
                    borderRadius: 6,
                    background: "#FFFFFF",
                    color: "var(--color-primary)",
                    border: "1px solid var(--color-primary)",
                    cursor: isEncrypting ? "not-allowed" : "pointer",
                    fontSize: "14px",
                    fontWeight: 500,
                    whiteSpace: "nowrap",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { if (!isEncrypting) e.currentTarget.style.background = "#E8F0FE"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.background = "#FFFFFF"; }}
                >浏览</button>
              </div>
              <input
                id="encrypt-file-input"
                type="file"
                style={{ display: "none" }}
                onChange={(e) => {
                  const file = e.target.files?.[0];
                  if (file) setSelectedFileName(file.name);
                }}
              />

              {/* 输出路径（非必选） */}
              <div style={{ marginTop: 24 }}>
                <div style={{ fontSize: "16px", color: "var(--text-label)", marginBottom: 12 }}>
                  输出路径<span style={{ fontSize: "13px", color: "#8c8c8c", marginLeft: 4 }}>（可选）</span>
                </div>
                <div style={{ display: "flex", gap: 8 }}>
                  <div
                    style={{
                      flex: 1,
                      height: 44,
                      border: "1px solid #d9d9d9",
                      borderRadius: 6,
                      background: "#FFFFFF",
                      display: "flex",
                      alignItems: "center",
                      padding: "0 12px",
                      boxSizing: "border-box",
                    }}
                  >
                    <span style={{ fontSize: "14px", color: outputPath ? "var(--text-label)" : "#8c8c8c" }}>
                      {outputPath || "未选择路径"}
                    </span>
                  </div>
                  <button
                    onClick={() => {
                      if (!isEncrypting) {
                        const input = document.querySelector<HTMLInputElement>("#encrypt-folder-input");
                        input?.click();
                      }
                    }}
                    disabled={isEncrypting}
                    style={{
                      height: 44,
                      padding: "0 20px",
                      borderRadius: 6,
                      background: "#FFFFFF",
                      color: "var(--color-primary)",
                      border: "1px solid var(--color-primary)",
                      cursor: isEncrypting ? "not-allowed" : "pointer",
                      fontSize: "14px",
                      fontWeight: 500,
                      whiteSpace: "nowrap",
                      transition: "background-color 120ms",
                    }}
                    onMouseEnter={(e) => { if (!isEncrypting) e.currentTarget.style.background = "#E8F0FE"; }}
                    onMouseLeave={(e) => { e.currentTarget.style.background = "#FFFFFF"; }}
                  >浏览</button>
                </div>
                <input
                  id="encrypt-folder-input"
                  type="file"
                  /* @ts-ignore */
                  webkitdirectory=""
                  style={{ display: "none" }}
                  onChange={(e) => {
                    const files = e.target.files;
                    if (files && files.length > 0) {
                      const fullPath = files[0].webkitRelativePath || files[0].name;
                      const folderName = fullPath.split("/")[0];
                      setOutputPath(folderName);
                    }
                  }}
                />
              </div>

              {/* 加密进度条 */}
              {isEncrypting && (
                <div style={{ marginTop: 32 }}>
                  <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 8 }}>
                    <span style={{ fontSize: "14px", color: "var(--text-label)" }}>加密进度</span>
                    <span style={{ fontSize: "14px", color: "var(--text-label)" }}>{encryptProgress}%</span>
                  </div>
                  <div style={{
                    width: "100%",
                    height: 8,
                    borderRadius: 4,
                    background: "#f0f0f0",
                    overflow: "hidden",
                  }}>
                    <div style={{
                      width: `${encryptProgress}%`,
                      height: "100%",
                      borderRadius: 4,
                      background: "var(--color-primary)",
                      transition: "width 300ms ease-in-out",
                    }} />
                  </div>
                  <div style={{ marginTop: 20, display: "flex", justifyContent: "center" }}>
                    <span style={{ fontSize: "14px", color: "#8c8c8c" }}>正在加密文件，请稍候...</span>
                  </div>
                </div>
              )}
            </div>

            {/* 弹窗底部 */}
            <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
              <button
                style={{
                  height: 36,
                  padding: "0 20px",
                  borderRadius: 4,
                  background: "#FFFFFF",
                  color: "var(--text-label)",
                  border: "1px solid var(--border-field)",
                  cursor: isEncrypting ? "not-allowed" : "pointer",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { if (!isEncrypting) e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
              >查看加密记录</button>
              <button
                onClick={() => {
                  if (isEncrypting) return;
                  setIsEncrypting(true);
                  setEncryptProgress(0);
                  // 保存当前值到局部变量，避免闭包问题
                  const currentFile = selectedFileName;
                  const currentPath = outputPath;
                  let completed = false;
                  const timer = setInterval(() => {
                    setEncryptProgress(prev => {
                      if (completed) return prev;
                      const next = prev + Math.random() * 8 + 2;
                      if (next >= 100) {
                        completed = true;
                        clearInterval(timer);
                        setTimeout(() => {
                          setShowEncryptModal(false);
                          setSelectedFileName("");
                          setIsEncrypting(false);
                          setEncryptProgress(0);
                          setOutputPath("");
                          const now = new Date();
                          const timeStr = `${now.getFullYear()}-${now.getMonth() + 1}-${now.getDate()} ${now.getHours()}:${String(now.getMinutes()).padStart(2, "0")}`;
                          setEncryptedFiles(prev => [
                            ...prev,
                            { name: currentFile, path: currentPath || `本地磁盘D:\\加密存储\\公共数据研究安全域\\encrypt`, time: timeStr, size: "922MB", status: "待接收" },
                          ]);
                          setShowEncryptSuccessModal(true);
                        }, 600);
                        return 100;
                      }
                      return Math.min(next, 99);
                    });
                  }, 400);
                }}
                disabled={!selectedFileName || isEncrypting}
                style={{
                  height: 36,
                  padding: "0 20px",
                  borderRadius: 4,
                  border: "none",
                  background: (!selectedFileName || isEncrypting) ? "#cbd5e0" : "var(--color-primary)",
                  color: (!selectedFileName || isEncrypting) ? "#FFFFFF" : "var(--color-primary-text)",
                  cursor: (!selectedFileName || isEncrypting) ? "not-allowed" : "pointer",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => {
                  if (selectedFileName && !isEncrypting) e.currentTarget.style.backgroundColor = "#2A6A9A";
                }}
                onMouseLeave={(e) => {
                  if (selectedFileName && !isEncrypting) e.currentTarget.style.backgroundColor = "var(--color-primary)";
                }}
              >加密文件</button>
            </div>
          </div>
        </div>
      )}

      {/* 加密文件至此安全域（成功状态）弹窗 */}
      {showEncryptSuccessModal && (
        <div
          onClick={() => setShowEncryptSuccessModal(false)}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 40 }}>
              <h2 style={{ fontSize: "20px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                加密文件至此安全域
              </h2>
              <button
                onClick={() => setShowEncryptSuccessModal(false)}
                style={{ border: "none", background: "none", cursor: "pointer", fontSize: "24px", color: "#999", padding: "0 4px", lineHeight: 1 }}
              >×</button>
            </div>

            {/* 弹窗内容 */}
            <div style={{ display: "flex", flexDirection: "column", alignItems: "center", marginBottom: 48 }}>
              <div style={{
                width: 72,
                height: 72,
                borderRadius: "50%",
                background: "#f6ffed",
                display: "flex",
                alignItems: "center",
                justifyContent: "center",
              }}>
                <svg width="36" height="36" viewBox="0 0 24 24" fill="none" stroke="#52c41a" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <path d="M22 11.08V12a10 10 0 1 1-5.93-9.14" />
                  <polyline points="22 4 12 14.01 9 11.01" />
                </svg>
              </div>
              <div style={{ fontSize: "18px", color: "var(--text-heading)", marginTop: 16 }}>
                加密成功
              </div>
              <div style={{ fontSize: "13px", color: "#8c8c8c", marginTop: 12, textAlign: "center", padding: "0 20px", lineHeight: 1.5 }}>
                文件加密成功!您可将加密文件发送给使用方，对方将加密文件导入至安全域实例后即可正常使用。
              </div>
            </div>

            {/* 弹窗底部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center" }}>
              <span style={{ color: "var(--color-primary)", fontSize: "14px", textDecoration: "underline", cursor: "pointer" }}>
                查看加密记录
              </span>
              <div style={{ display: "flex", gap: 12 }}>
                <button
                  style={{
                    height: 36,
                    padding: "0 20px",
                    borderRadius: 4,
                    background: "#FFFFFF",
                    color: "var(--text-label)",
                    border: "1px solid var(--border-field)",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                >查看本地文件</button>
                <button
                  onClick={() => {
                    setShowEncryptSuccessModal(false);
                    setTransferEndStatus("传输完成");
                    setTransferStatus("传输中");
                    setShowTransferModal(true);
                  }}
                  style={{
                    height: 36,
                    padding: "0 20px",
                    borderRadius: 4,
                    border: "none",
                    background: "var(--color-primary)",
                    color: "var(--color-primary-text)",
                    cursor: "pointer",
                    fontSize: "14px",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#2A6A9A"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
                >传输文件</button>
              </div>
            </div>
          </div>
        </div>
      )}

      {/* 移除此安全域确认弹窗 */}
      {showRemoveConfirmModal && (
        <div
          onClick={() => setShowRemoveConfirmModal(false)}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 24 }}>
              <h2 style={{ fontSize: "22px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                确定移除此安全域吗？
              </h2>
              <button
                onClick={() => setShowRemoveConfirmModal(false)}
                style={{ border: "none", background: "none", cursor: "pointer", fontSize: "24px", color: "#999", padding: "0 4px", lineHeight: 1 }}
              >×</button>
            </div>

            {/* 警告提示框 */}
            <div style={{
              display: "flex",
              alignItems: "center",
              gap: 12,
              padding: 16,
              background: "#fffbe6",
              border: "1px solid #ffe58f",
              borderRadius: 6,
              marginBottom: 32,
            }}>
              <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="#fa8c16" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" style={{ flexShrink: 0 }}>
                <circle cx="12" cy="12" r="10" />
                <line x1="12" y1="8" x2="12" y2="12" />
                <line x1="12" y1="16" x2="12.01" y2="16" />
              </svg>
              <span style={{ fontSize: "14px", color: "var(--text-label)", lineHeight: 1.5 }}>
                移除后该安全域将从列表中消失，该操作不可恢复。
              </span>
            </div>

            {/* 弹窗底部 */}
            <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
              <button
                onClick={() => setShowRemoveConfirmModal(false)}
                style={{
                  height: 36,
                  padding: "0 20px",
                  borderRadius: 4,
                  background: "#FFFFFF",
                  color: "var(--text-label)",
                  border: "1px solid var(--border-field)",
                  cursor: "pointer",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#f5f5f5"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
              >取消</button>
              <button
                onClick={() => {
                  setShowRemoveConfirmModal(false);
                  onDeleteDomain?.(domain!.domainCode);
                  navigate("/domains");
                }}
                style={{
                  height: 36,
                  padding: "0 20px",
                  borderRadius: 4,
                  border: "none",
                  background: "#ff4d4f",
                  color: "#FFFFFF",
                  cursor: "pointer",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#f5222d"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#ff4d4f"; }}
              >确定</button>
            </div>
          </div>
        </div>
      )}

      {/* 文件传输弹窗 */}
      {showTransferModal && (
        <div
          onClick={() => setShowTransferModal(false)}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
        >
          <div
            onClick={(e) => e.stopPropagation()}
            style={{
              width: 530,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 32 }}>
              <h2 style={{ fontSize: "20px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                文件传输
              </h2>
              <button
                onClick={() => setShowTransferModal(false)}
                style={{ border: "none", background: "none", cursor: "pointer", fontSize: "24px", color: "#999", padding: "0 4px", lineHeight: 1 }}
              >×</button>
            </div>

            {/* 弹窗内容 */}
            {(() => {
              const statusConfig: Record<string, { color: string; icon: "dot" | "cross" }> = {
                "传输完成": { color: "#52c41a", icon: "dot" },
                "传输中": { color: "#1890ff", icon: "dot" },
                "待接收": { color: "#fa8c16", icon: "dot" },
                "已拒绝": { color: "#ff4d4f", icon: "dot" },
                "传输中断": { color: "#ff4d4f", icon: "cross" },
              };
              const cfg = statusConfig[transferStatus] || statusConfig["待接收"];

              const progressMap: Record<string, { pct: number; downloaded: string; remaining: string; speed: string }> = {
                "传输完成": { pct: 100, downloaded: "922MB / 922MB", remaining: "00:00", speed: "--" },
                "传输中": { pct: 45, downloaded: "415MB / 922MB", remaining: "00:32:15", speed: "2.3 MB/s" },
                "待接收": { pct: 0, downloaded: "-- / 922MB", remaining: "--", speed: "--" },
                "已拒绝": { pct: 0, downloaded: "-- / 922MB", remaining: "--", speed: "--" },
                "传输中断": { pct: 65, downloaded: "600MB / 922MB", remaining: "--", speed: "0 B/s" },
              };
              // dynamic progress for "传输中" uses animated state
              const isTransferring = transferStatus === "传输中";
              const pct = isTransferring ? animProgress : (progressMap[transferStatus]?.pct ?? 0);
              const remainingStr = isTransferring
                ? `${String(Math.floor(animRemainingSec / 60)).padStart(2, "0")}:${String(animRemainingSec % 60).padStart(2, "0")}`
                : (progressMap[transferStatus]?.remaining ?? "--");
              const speedStr = isTransferring ? animSpeed : (progressMap[transferStatus]?.speed ?? "--");
              const downloadedStr = isTransferring
                ? `${Math.round(922 * pct / 100)}MB / 922MB`
                : (progressMap[transferStatus]?.downloaded ?? "-- / 922MB");
              const pctText = `${Math.round(pct)}%`;
              const isTextOnFill = pct >= 50;

              return (
                <div style={{ display: "flex", flexDirection: "column", gap: 24 }}>
                  {/* 第一行：取件码与状态 */}
                  <div style={{ display: "flex", alignItems: "center", gap: 16 }}>
                    <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>取件码（30分钟内有效）</span>
                    <span style={{ display: "flex", alignItems: "center", gap: 6, fontSize: "14px", color: cfg.color }}>
                      {cfg.icon === "dot" ? (
                        <span style={{ width: 8, height: 8, borderRadius: "50%", background: cfg.color, display: "inline-block" }} />
                      ) : (
                        <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke={cfg.color} strokeWidth="2.5" strokeLinecap="round" strokeLinejoin="round" style={{ display: "block" }}>
                          <line x1="18" y1="6" x2="6" y2="18" />
                          <line x1="6" y1="6" x2="18" y2="18" />
                        </svg>
                      )}
                      {transferStatus}
                    </span>
                  </div>

                  {/* 第二行：取件码展示区 */}
                  <div style={{ display: "flex", alignItems: "center", justifyContent: "center", gap: 16 }}>
                    <div style={{ fontSize: "36px", fontWeight: "bold", color: "var(--text-heading)", letterSpacing: 12, borderBottom: "2px solid #1e3a8a", lineHeight: 1.2, paddingBottom: 4 }}>
                      5 4 3 3 3 3
                    </div>
                    {copiedPickupCode ? (
                      <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="#52c41a" strokeWidth="2.5" strokeLinecap="round" strokeLinejoin="round">
                        <polyline points="20 6 9 17 4 12" />
                      </svg>
                    ) : (
                      <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="#8c8c8c" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round"
                        style={{ cursor: "pointer" }}
                        onClick={() => {
                          navigator.clipboard.writeText("543333").then(() => {
                            setCopiedPickupCode(true);
                            setTimeout(() => setCopiedPickupCode(false), 2000);
                          });
                        }}
                      >
                        <rect x="9" y="9" width="13" height="13" rx="2" ry="2" />
                        <path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1" />
                      </svg>
                    )}
                  </div>

                  {/* 第三行：操作提示 */}
                  <div style={{ fontSize: "14px", color: "var(--text-caption)", textAlign: "center" }}>
                    接收方需在
                    <span style={{ color: "var(--color-primary)", textDecoration: "underline", cursor: "pointer" }}>安全域实例</span>
                    执行下述命令完成文件接收
                  </div>

                  {/* 第四行：命令行代码块 */}
                  <div style={{
                    background: "#1e293b",
                    borderRadius: 8,
                    padding: "12px 16px",
                    display: "flex",
                    alignItems: "center",
                    gap: 16,
                  }}>
                    <span style={{ fontSize: "14px", color: "#94a3b8", fontFamily: "monospace" }}>1</span>
                    <span style={{ fontSize: "14px", fontFamily: "monospace", flex: 1 }}>
                      <span style={{ color: "#22c55e" }}>dv</span>
                      <span style={{ color: "#eab308" }}> transfer</span>
                      <span style={{ color: "#FFFFFF" }}> recv A1B2C3</span>
                    </span>
                    {copiedCommand ? (
                      <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="#52c41a" strokeWidth="2.5" strokeLinecap="round" strokeLinejoin="round" style={{ flexShrink: 0 }}>
                        <polyline points="20 6 9 17 4 12" />
                      </svg>
                    ) : (
                      <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" style={{ cursor: "pointer", flexShrink: 0 }}
                        onClick={() => {
                          navigator.clipboard.writeText("dv transfer recv A1B2C3").then(() => {
                            setCopiedCommand(true);
                            setTimeout(() => setCopiedCommand(false), 2000);
                          });
                        }}
                      >
                        <rect x="9" y="9" width="13" height="13" rx="2" ry="2" />
                        <path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1" />
                      </svg>
                    )}
                  </div>

                  {/* 第五行：文件传输进度卡片 */}
                  <div style={{
                    border: "1px solid #e8e8e8",
                    borderRadius: 8,
                    padding: "16px 20px",
                    background: "#FFFFFF",
                  }}>
                    {/* 文件名与大小 */}
                    <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 12 }}>
                      <span style={{ fontSize: "16px", fontWeight: "bold", color: "var(--text-label)" }}>data.crypt</span>
                      <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>{downloadedStr}</span>
                    </div>

                    {/* 进度条 */}
                    <div style={{ position: "relative", marginBottom: 8 }}>
                      <div style={{
                        width: "100%",
                        height: 14,
                        borderRadius: 7,
                        background: "#f0f0f0",
                        position: "relative",
                        overflow: "hidden",
                      }}>
                        <div style={{
                          width: `${pct}%`,
                          height: "100%",
                          borderRadius: 7,
                          background: "var(--color-primary)",
                          transition: "width 300ms",
                        }} />
                        <div style={{
                          position: "absolute",
                          inset: 0,
                          display: "flex",
                          alignItems: "center",
                          justifyContent: "center",
                          fontSize: "11px",
                          color: isTextOnFill ? "#FFFFFF" : "var(--color-primary)",
                          fontWeight: 600,
                        }}>{pctText}</div>
                      </div>
                    </div>

                    {/* 状态信息 */}
                    <div style={{ display: "flex", justifyContent: "space-between", fontSize: "14px", color: "var(--text-caption)" }}>
                      <span>预计剩余 {remainingStr}</span>
                      <span>下载速度 {speedStr}</span>
                    </div>
                  </div>
                </div>
              );
            })()}
          </div>
        </div>
      )}

      {/* 新手引导遮罩层 */}
      {showGuide && (
        <div
          onClick={() => { setShowGuide(false); setGuideStep(1); setGuideReady(true); }}
          style={{
            position: "fixed",
            inset: 0,
            background: "rgba(0, 0, 0, 0.55)",
            zIndex: 1001,
          }}
        />
      )}

      {/* 引导提示框（独立于遮罩层，避免裁剪） */}
      {showGuide && guideReady && (
        <div
          onClick={(e) => e.stopPropagation()}
          style={{
            ...guideTooltipStyle,
            width: guideStep === 4 ? 460 : 380,
            background: "var(--color-primary)",
            borderRadius: 8,
            padding: "24px",
            zIndex: 1002,
            boxShadow: "0 8px 24px rgba(0,0,0,0.25)",
          }}
        >
          {/* 向上/向下箭头 */}
          <div style={{
            position: "absolute",
            [guideArrowUp ? "top" : "bottom"]: -8,
            left: "50%",
            transform: "translateX(-50%)",
            width: 0,
            height: 0,
            ...(guideArrowUp
              ? { borderLeft: "10px solid transparent", borderRight: "10px solid transparent", borderBottom: "10px solid var(--color-primary)" }
              : { borderLeft: "10px solid transparent", borderRight: "10px solid transparent", borderTop: "10px solid var(--color-primary)" }
            ),
          }} />

          {/* 头部 */}
          <div style={{
            display: "flex",
            justifyContent: "space-between",
            alignItems: "center",
          }}>
            <span style={{ fontSize: "18px", fontWeight: "bold", color: "#FFFFFF" }}>
              {guideStep === 1 ? "加密文件" : guideStep === 2 ? "创建安全域实例" : guideStep === 3 ? "可见用户列表" : guideStep === 4 ? "安全域实例列表" : guideStep === 5 ? "应用白名单审核列表" : "文件导出审核列表"}
            </span>
            <span style={{ fontSize: "14px", color: "#FFFFFF" }}>{guideStep}/6</span>
          </div>

          {/* 正文 */}
          <div style={{
            marginTop: 12,
            fontSize: "14px",
            color: "#FFFFFF",
            lineHeight: 1.6,
          }}>
            {guideStep === 1
              ? "将普通文件加密为安全域专属的加密文件，仅能在本安全域的实例内使用。加密后可直接传输给安全域使用方，保障文件在传输与使用过程中安全可控。"
              : guideStep === 2
              ? "点击按钮创建安全域实例。实例是安全域在设备上的加密存储空间，创建后需由安全域创建者审核授权，审核通过即可挂载使用。"
              : guideStep === 3
              ? "管理可查看该安全域的用户。被添加用户可查看安全域并申请实例化，创建者可随时添加或移除可见用户。"
              : guideStep === 4
              ? <>
                  <div style={{ marginBottom: 16 }}>
                    展示该安全域下所有由安全域使用方申请的实例，支持查看实例详情、运行状态、存储空间等信息，安全域创建者可在此对实例申请进行审核、管理实例全生命周期。
                  </div>
                  <div style={{ fontWeight: "bold", marginBottom: 8 }}>
                    实例状态说明：
                  </div>
                  <ul style={{ margin: 0, paddingLeft: 20 }}>
                    <li style={{ marginBottom: 4 }}>待审核：安全域使用方已提交实例申请，安全域创建方可进行审核</li>
                    <li style={{ marginBottom: 4 }}>已授权：实例申请已审核通过，可启动使用</li>
                    <li style={{ marginBottom: 4 }}>运行中：实例已启动并正常使用</li>
                    <li style={{ marginBottom: 4 }}>已拒绝：实例申请未审核通过</li>
                    <li>已结束：实例已停止运行</li>
                  </ul>
                </>
              : guideStep === 5
              ? "查看安全域使用方提交的进程 / 应用白名单申请。审核通过后，该进程 / 应用可在安全域实例内正常运行、读写文件；未加入白名单的应用无法访问实例内加密数据。"
              : "查看安全域使用方提交的文件导出申请，创建者可审批通过或拒绝。仅审核通过的文件可按授权策略导出至实例外部，保障数据安全可控。"
            }
          </div>

          {/* 底部 */}
          <div style={{
            marginTop: guideStep === 4 ? 24 : 20,
            display: "flex",
            justifyContent: "space-between",
            alignItems: "center",
          }}>
            <label style={{
              display: "flex",
              alignItems: "center",
              gap: 8,
              cursor: "pointer",
              fontSize: "14px",
              color: "#FFFFFF",
              userSelect: "none",
            }}>
              <input
                type="checkbox"
                checked={guideDontShowAgain}
                onChange={(e) => setGuideDontShowAgain(e.target.checked)}
                style={{
                  width: 16,
                  height: 16,
                  accentColor: "#FFFFFF",
                  cursor: "pointer",
                }}
              />
              不再提示
            </label>
            <div style={{ display: "flex", gap: 12 }}>
              {guideStep > 1 && (
                <button
                  onClick={() => {
                    if (guideStep > 1) {
                      setGuideStep(guideStep - 1);
                      setGuideReady(true);
                    }
                  }}
                  style={{
                    height: 32,
                    padding: "6px 16px",
                    borderRadius: 4,
                    background: "transparent",
                    color: "#FFFFFF",
                    border: "1px solid #FFFFFF",
                    cursor: "pointer",
                    fontSize: "14px",
                    fontWeight: 500,
                    whiteSpace: "nowrap",
                  }}
                >上一个</button>
              )}
              <button
                onClick={() => {
                  if (guideStep < 6) {
                    const next = guideStep + 1;
                    setGuideStep(next);
                    if (next === 4 || next === 5 || next === 6) setGuideReady(false);
                  } else {
                    setShowGuide(false);
                    setGuideStep(1);
                  }
                }}
                style={{
                  height: 32,
                  padding: "6px 16px",
                  borderRadius: 4,
                  background: "#FFFFFF",
                  color: "var(--color-primary)",
                  border: "none",
                  cursor: "pointer",
                  fontSize: "14px",
                  fontWeight: 500,
                  whiteSpace: "nowrap",
                }}
              >下一个</button>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}