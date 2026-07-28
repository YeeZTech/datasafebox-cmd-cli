import { useEffect, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";

import { ApiError, domainApi, type DomainInfo, type InstanceInfo } from "../api/client";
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
  onUpdateInstance,
}: {
  domains: DomainInfo[];
  instances?: InstanceInfo[];
  onUpdateDomain?: (domain: DomainInfo) => void;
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
  } | null>(null);

  const [showEncryptModal, setShowEncryptModal] = useState(false);
  const [selectedFileName, setSelectedFileName] = useState("");

  const [showEncryptSuccessModal, setShowEncryptSuccessModal] = useState(false);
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

  const [instancePage, setInstancePage] = useState(1);
  const [whitelistPage, setWhitelistPage] = useState(1);
  const [exportPage, setExportPage] = useState(1);

  // 模拟数据（状态数据，支持更新）
  const [mockInstances, setMockInstances] = useState([
    { applicant: "熠智科技", name: "公共数据集共享实例", created: "2025-3-20 14:20", expiry: "2026-3-20", status: "运行中", instanceCode: "inst-001", size: "250GB", fee: "15,500 元" },
    { applicant: "腾讯科技", name: "用户行为分析实例", created: "2025-4-15 10:00", expiry: "2026-4-15", status: "待审核", instanceCode: "inst-002", size: "132MB", fee: "8,200 元" },
    { applicant: "阿里云", name: "金融风控实例", created: "2025-2-28 16:30", expiry: "2025-8-28", status: "已结束", instanceCode: "inst-003", size: "500GB", fee: "32,000 元" },
    { applicant: "百度智能", name: "图像识别实例", created: "2025-5-7 14:38", expiry: "2026-5-7", status: "已授权", instanceCode: "inst-004", size: "180MB", fee: "12,000 元" },
    { applicant: "华为云", name: "AI训练实例", created: "2025-1-10 09:00", expiry: "2025-7-10", status: "已拒绝", instanceCode: "inst-005", size: "1TB", fee: "45,000 元" },
    { applicant: "字节跳动", name: "推荐算法实例", created: "2025-6-1 11:20", expiry: "2026-6-1", status: "运行中", instanceCode: "inst-006", size: "320GB", fee: "18,500 元" },
    { applicant: "网易", name: "数据分析实例", created: "2025-3-15 13:45", expiry: "2026-3-15", status: "待审核", instanceCode: "inst-007", size: "200MB", fee: "9,800 元" },
    { applicant: "京东科技", name: "供应链实例", created: "2025-4-1 08:30", expiry: "2026-4-1", status: "运行中", instanceCode: "inst-008", size: "150GB", fee: "11,200 元" },
  ]);

  const [mockWhitelist, setMockWhitelist] = useState([
    { applicant: "熠智科技", instance: "公共数据集共享实例", app: "DataAnalyzer.exe", files: 3, created: "2025-3-20 14:20", status: "待审核" },
    { applicant: "腾讯科技", instance: "用户行为分析实例", app: "UserProfiler.exe", files: 5, created: "2025-4-15 10:00", status: "已授权" },
    { applicant: "阿里云", instance: "金融风控实例", app: "RiskEngine.exe", files: 2, created: "2025-2-28 16:30", status: "已拒绝" },
    { applicant: "百度智能", instance: "图像识别实例", app: "ImageProcessor.exe", files: 8, created: "2025-5-7 14:38", status: "待审核" },
    { applicant: "华为云", instance: "AI训练实例", app: "TrainWorker.exe", files: 1, created: "2025-1-10 09:00", status: "已授权" },
    { applicant: "字节跳动", instance: "推荐算法实例", app: "Recommender.exe", files: 4, created: "2025-6-1 11:20", status: "待审核" },
    { applicant: "网易", instance: "数据分析实例", app: "StatsCollector.exe", files: 6, created: "2025-3-15 13:45", status: "已拒绝" },
  ]);

  const [mockExports, setMockExports] = useState([
    { applicant: "熠智科技", instance: "公共数据集共享实例", fileSize: "150MB", created: "2025-3-20 14:20", status: "待审核" },
    { applicant: "腾讯科技", instance: "用户行为分析实例", fileSize: "80MB", created: "2025-4-15 10:00", status: "已授权" },
    { applicant: "阿里云", instance: "金融风控实例", fileSize: "2.3GB", created: "2025-2-28 16:30", status: "已拒绝" },
    { applicant: "百度智能", instance: "图像识别实例", fileSize: "500MB", created: "2025-5-7 14:38", status: "待审核" },
    { applicant: "华为云", instance: "AI训练实例", fileSize: "1.1GB", created: "2025-1-10 09:00", status: "已授权" },
    { applicant: "字节跳动", instance: "推荐算法实例", fileSize: "320MB", created: "2025-6-1 11:20", status: "待审核" },
  ]);

  const pageSize = 5;

  // sync external instances (from App.tsx) for this domain into local mockInstances
  useEffect(() => {
    if (!instances || !code) return;
    const domainInstances = instances.filter(i => i.domainCode === code);
    setMockInstances(prev => {
      const existing = new Set(prev.map(i => i.instanceCode));
      const newOnes = domainInstances
        .filter(i => !existing.has(i.instanceCode))
        .map(i => ({
          applicant: i.creatorUserId,
          name: i.instanceName,
          created: i.createdAtText,
          expiry: "",
          status: i.statusText,
          instanceCode: i.instanceCode,
          size: `${i.volumnSize}GB`,
          fee: "",
        }));
      if (newOnes.length === 0) return prev;
      return [...prev, ...newOnes];
    });
  }, [instances, code]);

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
          <a href="#" style={{ fontSize: "var(--font-body)", color: "var(--color-primary)", textDecoration: "none" }}>
            查看功能介绍
          </a>
          <button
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
          <button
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

        <Card>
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
                background: isDeactivated ? "#f5f5f5" : "var(--color-primary)",
                color: isDeactivated ? "#d9d9d9" : "var(--color-primary-text)",
                border: "none",
                cursor: isDeactivated ? "not-allowed" : "pointer",
                fontSize: "var(--font-body)",
                transition: "background-color 120ms",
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
              <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 24 }}>
                <h2 style={{ fontSize: "20px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>添加可见用户</h2>
                <button
                  onClick={() => { setShowUserModal(false); setNewAccount(""); }}
                  style={{ border: "none", background: "none", cursor: "pointer", fontSize: "22px", color: "#999", padding: "0 4px", lineHeight: 1 }}
                >×</button>
              </div>
              <div style={{ marginBottom: 16 }}>
                <label style={{ display: "block", fontSize: "16px", color: "var(--text-label)", fontWeight: 500, marginBottom: 8 }}>账号：</label>
                <input
                  type="text"
                  value={newAccount}
                  onChange={(e) => setNewAccount(e.target.value)}
                  placeholder="请输入账号"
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
              </div>
              <div style={{
                background: "#E8F0FE",
                borderRadius: 4,
                padding: "12px 16px",
                marginBottom: 24,
              }}>
                <span style={{ fontSize: "14px", color: "var(--text-label)" }}>提示：一次只可以输入一个账号</span>
              </div>
              <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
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
                <button
                  onClick={handleAddUser}
                  disabled={!newAccount.trim()}
                  style={{
                    height: 36,
                    padding: "0 16px",
                    borderRadius: 4,
                    border: "none",
                    cursor: newAccount.trim() ? "pointer" : "not-allowed",
                    fontSize: "14px",
                    background: newAccount.trim() ? "var(--color-primary)" : "#a0aec0",
                    color: "var(--color-primary-text)",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => {
                    if (newAccount.trim()) e.currentTarget.style.backgroundColor = "#2A6A9A";
                  }}
                  onMouseLeave={(e) => {
                    if (newAccount.trim()) e.currentTarget.style.backgroundColor = "var(--color-primary)";
                  }}
                  onMouseDown={(e) => {
                    if (newAccount.trim()) e.currentTarget.style.backgroundColor = "#063367";
                  }}
                  onMouseUp={(e) => {
                    if (newAccount.trim()) e.currentTarget.style.backgroundColor = "var(--color-primary)";
                  }}
                >添加</button>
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
        <Card>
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
        <Card>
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
                        applyId: "1212312313",
                        applicant: item.applicant,
                        instance: item.instance,
                        app: item.app,
                        created: item.created,
                        expiry: "2026-5-19",
                        status: item.status,
                        files: item.files,
                        dependencyFiles: [
                          { name: "python3.8", hash: "d65b808b9...c3d0d13c6" },
                          { name: "libc-2.31.so", hash: "d65b808b9...c3d0d13c6" },
                          { name: "libpthread-2.31.so", hash: "d65b808b9...c3d0d13c6" },
                        ],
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
        <Card>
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
                        applyId: "1212312313",
                        applicant: item.applicant,
                        instance: item.instance,
                        fileSize: item.fileSize,
                        created: item.created,
                        status: item.status,
                        files: 523,
                        fileName: "授权文件.rar",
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

      <div style={{ marginTop: "auto", paddingTop: 24, display: "flex", justifyContent: "center" }}>
        <button
          onClick={handleDeactivate}
          disabled={isDeactivated}
          style={{
            height: 36,
            padding: "0 24px",
            borderRadius: "var(--radius-button)",
            background: isDeactivated ? "#f5f5f5" : "#FFFFFF",
            color: isDeactivated ? "#d9d9d9" : "#ff4d4f",
            border: isDeactivated ? "1px solid #e8e8e8" : "1px solid #ff4d4f",
            cursor: isDeactivated ? "not-allowed" : "pointer",
            fontSize: "var(--font-body)",
            transition: "background-color 120ms, border-color 120ms",
          }}
          onMouseEnter={(e) => {
            if (!isDeactivated) e.currentTarget.style.backgroundColor = "#fff1f0";
          }}
          onMouseLeave={(e) => {
            if (!isDeactivated) e.currentTarget.style.backgroundColor = "#FFFFFF";
          }}
          onMouseDown={(e) => {
            if (!isDeactivated) e.currentTarget.style.backgroundColor = "#ffccc7";
          }}
          onMouseUp={(e) => {
            if (!isDeactivated) e.currentTarget.style.backgroundColor = "#FFFFFF";
          }}
        >
          {isDeactivated ? "已停用" : "停用此安全域"}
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
                  onClick={() => {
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
                  onClick={() => {
                    setMockWhitelist(prev => prev.map(item =>
                      item.applicant === selectedWhitelist.applicant && item.instance === selectedWhitelist.instance && item.app === selectedWhitelist.app
                        ? { ...item, status: "已授权" }
                        : item
                    ));
                    setShowWhitelistModal(false);
                    setSelectedWhitelist(null);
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
                  onClick={() => {
                    setMockExports(prev => prev.map(item =>
                      item.applicant === selectedExport.applicant && item.instance === selectedExport.instance
                        ? { ...item, status: "已授权" }
                        : item
                    ));
                    setShowExportModal(false);
                    setSelectedExport(null);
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
          onClick={() => { setShowEncryptModal(false); setSelectedFileName(""); }}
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
                onClick={() => { setShowEncryptModal(false); setSelectedFileName(""); }}
                style={{ border: "none", background: "none", cursor: "pointer", fontSize: "24px", color: "#999", padding: "0 4px", lineHeight: 1 }}
              >×</button>
            </div>

            {/* 弹窗内容 */}
            <div style={{ marginBottom: 40 }}>
              <div style={{ fontSize: "16px", color: "var(--text-label)", marginBottom: 12 }}>
                <span style={{ color: "#ff4d4f" }}>*</span>选择文件
              </div>
              <div
                onClick={() => {
                  const input = document.querySelector<HTMLInputElement>("#encrypt-file-input");
                  input?.click();
                }}
                style={{
                  width: "100%",
                  height: 44,
                  border: "1px solid #d9d9d9",
                  borderRadius: 4,
                  background: "#FFFFFF",
                  display: "flex",
                  alignItems: "center",
                  gap: 8,
                  padding: "0 12px",
                  cursor: "pointer",
                  transition: "border-color 120ms",
                  boxSizing: "border-box",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.borderColor = "var(--color-primary)"; }}
                onMouseLeave={(e) => { e.currentTarget.style.borderColor = "#d9d9d9"; }}
              >
                <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="#8c8c8c" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <path d="M22 19a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h5l2 3h9a2 2 0 0 1 2 2z" />
                </svg>
                <span style={{ fontSize: "14px", color: selectedFileName ? "var(--text-label)" : "#8c8c8c" }}>
                  {selectedFileName || "选择文件或文件夹"}
                </span>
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
                  cursor: "pointer",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
              >查看加密记录</button>
              <button
                onClick={() => {
                  const now = new Date();
                  const timeStr = `${now.getFullYear()}-${now.getMonth() + 1}-${now.getDate()} ${now.getHours()}:${String(now.getMinutes()).padStart(2, "0")}`;
                  setEncryptedFiles(prev => [
                    ...prev,
                    { name: selectedFileName, path: `本地磁盘D:\\加密存储\\公共数据研究安全域\\encrypt`, time: timeStr, size: "922MB", status: "待接收" },
                  ]);
                  setShowEncryptModal(false);
                  setSelectedFileName("");
                  setShowEncryptSuccessModal(true);
                }}
                disabled={!selectedFileName}
                style={{
                  height: 36,
                  padding: "0 20px",
                  borderRadius: 4,
                  border: "none",
                  background: selectedFileName ? "var(--color-primary)" : "#cbd5e0",
                  color: selectedFileName ? "var(--color-primary-text)" : "#FFFFFF",
                  cursor: selectedFileName ? "pointer" : "not-allowed",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => {
                  if (selectedFileName) e.currentTarget.style.backgroundColor = "#2A6A9A";
                }}
                onMouseLeave={(e) => {
                  if (selectedFileName) e.currentTarget.style.backgroundColor = "var(--color-primary)";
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
    </div>
  );
}