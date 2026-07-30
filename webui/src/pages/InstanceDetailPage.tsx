import { useEffect, useRef, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";
import { Upload, ExternalLink, Download, Trash2 } from "lucide-react";

import { ApiError, auditApi, instanceApi, type AuditInfo, type InstanceInfo } from "../api/client";
import {
  MOCK_EXPORT_APPLICATIONS,
  MOCK_INSTANCE_PENDING,
  MOCK_INSTANCE_RUNNING,
  MOCK_PROCESS_WHITELIST,
} from "../api/mockData";
import { usePreviewMode } from "../state/previewMode";
import { Card, EmptyState } from "../components/ui";

/** 字节数 → 人类可读大小（如 "12MB"/"1.1GB"），用于"文件导出申请"表的总文件大小列。 */
function formatBytes(bytes: number): string {
  if (!bytes || bytes <= 0) return "0B";
  const units = ["B", "KB", "MB", "GB", "TB"];
  let value = bytes;
  let unitIndex = 0;
  while (value >= 1024 && unitIndex < units.length - 1) {
    value /= 1024;
    unitIndex += 1;
  }
  const formatted = unitIndex === 0 || value >= 10 ? Math.round(value).toString() : value.toFixed(1);
  return `${formatted}${units[unitIndex]}`;
}

function StatusBadge({ status }: { status: string }) {
  const isAuthorized = status === "已授权";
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
        background: isAuthorized ? "#EFF6FF" : "#FFF8E1",
        border: isAuthorized ? "1px solid #BFDBFE" : "1px solid #FFB347",
        color: isAuthorized ? "#1D4ED8" : "#E67E22",
        whiteSpace: "nowrap",
      }}
    >
      {status}
    </span>
  );
}

function RunningStatusBadge({ status }: { status: string }) {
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
        background: "#ECFDF5",
        border: "1px solid #86EFAC",
        color: "#059669",
        whiteSpace: "nowrap",
      }}
    >
      {status}
    </span>
  );
}

function PendingStatusBadge({ status }: { status: string }) {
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
        background: "#FFF8E1",
        border: "1px solid #FFB347",
        color: "#E67E22",
        whiteSpace: "nowrap",
      }}
    >
      {status}
    </span>
  );
}

function EndedStatusBadge({ status }: { status: string }) {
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
        background: "#FFFFFF",
        border: "1px solid #CBD5E1",
        color: "#64748B",
        whiteSpace: "nowrap",
      }}
    >
      {status}
    </span>
  );
}

function RejectedStatusBadge({ status }: { status: string }) {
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
        background: "#FEF2F2",
        color: "#C10007",
        border: "0.65px solid #FFA2A2",
        whiteSpace: "nowrap",
      }}
    >
      {status}
    </span>
  );
}

function AuthorizedStatusBadge({ status }: { status: string }) {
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
        background: "#e6f4ff",
        border: "1px solid #91caff",
        color: "#1890ff",
        whiteSpace: "nowrap",
      }}
    >
      {status}
    </span>
  );
}

function PendingPage({ instance }: { instance: InstanceInfo }) {
  return (
    <>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName || "公共数据集共享"}
        </h1>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 12 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>实例编号</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceCode || "121913213132"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>名称</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName || "公共数据集共享"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <PendingStatusBadge status="待审核" />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>路径</span>
              <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer", textDecoration: "underline" }}>
                {instance.diskPartition || "本地磁盘D"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域创建方</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.creatorUserId || "熠智科技"}
              </span>
            </div>
          </div>
        </Card>

        <div style={{
          padding: "16px 24px",
          background: "#E8F0FE",
          borderRadius: "var(--radius-button)",
          display: "flex",
          alignItems: "center",
          gap: 12,
        }}>
          <div style={{
            width: 28,
            height: 28,
            borderRadius: "50%",
            background: "#3B82F6",
            color: "#FFFFFF",
            fontSize: "14px",
            fontWeight: 600,
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            flexShrink: 0,
          }}>
            i
          </div>
          <span style={{ fontSize: "var(--font-body)", color: "var(--text-label)" }}>
            申请时间：{instance.createdAtText || "2025-5-7 14:38"}
          </span>
        </div>
      </div>
    </>
  );
}

function RunningPage({ instance }: { instance: InstanceInfo }) {
  const [preview] = usePreviewMode();
  const navigate = useNavigate();
  const [showImportModal, setShowImportModal] = useState(false);
  const [selectedImportFile, setSelectedImportFile] = useState("");
  const hiddenFileInputRef = useRef<HTMLInputElement>(null);
  const [exportApplications, setExportApplications] = useState<typeof MOCK_EXPORT_APPLICATIONS>([]);
  const [exportError, setExportError] = useState("");
  const [showExportFileModal, setShowExportFileModal] = useState(false);
  const [exportFileName, setExportFileName] = useState("");
  const [exportReason, setExportReason] = useState("");
  const [processWhitelist, setProcessWhitelist] = useState<typeof MOCK_PROCESS_WHITELIST>([]);
  const [whitelistError, setWhitelistError] = useState("");

  function loadProcessWhitelist() {
    if (preview) {
      setProcessWhitelist(MOCK_PROCESS_WHITELIST);
      setWhitelistError("");
      return;
    }
    auditApi.list("whitelist", instance.domainCode)
      .then((r) => {
        setProcessWhitelist(
          r.audits
            .filter((a) => a.instanceCode === instance.instanceCode && a.status === 1 /* 已授权 */)
            .map((a) => ({ time: a.createdAtText, fileName: a.fileName, code: a.fileCode }))
        );
        setWhitelistError("");
      })
      .catch((e: ApiError) => setWhitelistError(e.message));
  }
  useEffect(loadProcessWhitelist, [preview, instance.instanceCode, instance.domainCode]);

  async function handleRemoveWhitelist(code: string) {
    setWhitelistError("");
    if (preview) {
      setProcessWhitelist((prev) => prev.filter((item) => item.code !== code));
      return;
    }
    try {
      await instanceApi.removeWhitelist(instance.instanceCode, code);
      loadProcessWhitelist();
    } catch (e) {
      setWhitelistError(e instanceof ApiError ? e.message : String(e));
    }
  }

  function loadExportApplications() {
    if (preview) {
      setExportApplications(MOCK_EXPORT_APPLICATIONS);
      setExportError("");
      return;
    }
    auditApi.list("export", instance.domainCode)
      .then((r) => {
        const groups = new Map<string, AuditInfo[]>();
        r.audits
          .filter((a) => a.instanceCode === instance.instanceCode)
          .forEach((a) => {
            const existing = groups.get(a.applyCode);
            if (existing) existing.push(a);
            else groups.set(a.applyCode, [a]);
          });
        setExportApplications(
          Array.from(groups.entries()).map(([applyCode, items]) => ({
            id: applyCode,
            count: items.length,
            size: formatBytes(items.reduce((sum, item) => sum + (item.fileSize || 0), 0)),
            status: items[0].statusText,
            time: items[0].createdAtText,
          }))
        );
        setExportError("");
      })
      .catch((e: ApiError) => setExportError(e.message));
  }
  useEffect(loadExportApplications, [preview, instance.instanceCode, instance.domainCode]);

  async function handleDeleteInstance() {
    if (!window.confirm("确认删除该安全域实例？此操作不可撤销。")) return;
    if (preview) {
      navigate("/instances");
      return;
    }
    try {
      await instanceApi.remove(instance.instanceCode);
      navigate("/instances");
    } catch (e) {
      alert(e instanceof ApiError ? e.message : String(e));
    }
  }

  return (
    <div style={{ display: "flex", flexDirection: "column", minHeight: "calc(100vh - 64px)" }}>
      <header style={{ marginBottom: 32, display: "flex", justifyContent: "space-between", alignItems: "center" }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName || "公共数据集共享"}
        </h1>
        <button
          onClick={() => setShowImportModal(true)}
          style={{
            height: 36,
            padding: "0 20px",
            borderRadius: "var(--radius-button)",
            background: "var(--color-primary)",
            color: "var(--color-primary-text)",
            border: "none",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            display: "flex",
            alignItems: "center",
            gap: 8,
          }}
        >
          <Upload size={16} />
          导入文件
        </button>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16, flex: 1 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>实例编号</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceCode || "1212312312132"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <RunningStatusBadge status="运行中" />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>名称</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName || "公共数据集共享"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域创建方</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.creatorUserId || "腾讯科技"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>路径</span>
              <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer", display: "flex", alignItems: "center", gap: 4 }}>
                {instance.diskPartition || "本地磁盘D"}
                <ExternalLink size={14} />
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>创建时间</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.createdAtText || "2025-6-7 14:38"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>剩余运行时长</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                202天
              </span>
            </div>
          </div>
        </Card>

        <Card>
          <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", marginBottom: 16 }}>
            进程白名单
          </div>
          <table style={{ width: "100%", borderCollapse: "collapse" }}>
            <thead>
              <tr style={{ borderBottom: "1px solid var(--border)" }}>
                <th style={{ textAlign: "left", padding: "8px 0", fontSize: "var(--font-body)", color: "var(--text-caption)", fontWeight: 400 }}>时间序列生效</th>
                <th style={{ textAlign: "left", padding: "8px 0", fontSize: "var(--font-body)", color: "var(--text-caption)", fontWeight: 400 }}>文件名称</th>
                <th style={{ textAlign: "left", padding: "8px 0", fontSize: "var(--font-body)", color: "var(--text-caption)", fontWeight: 400 }}>编号</th>
                <th style={{ textAlign: "left", padding: "8px 0", fontSize: "var(--font-body)", color: "var(--text-caption)", fontWeight: 400 }}>移除</th>
              </tr>
            </thead>
            <tbody>
              {processWhitelist.map((item, index) => (
                <tr key={index} style={{ borderBottom: "1px solid var(--border)" }}>
                  <td style={{ padding: "12px 0", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{item.time}</td>
                  <td style={{ padding: "12px 0", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{item.fileName}</td>
                  <td style={{ padding: "12px 0", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{item.code}</td>
                  <td
                    onClick={() => handleRemoveWhitelist(item.code)}
                    style={{ padding: "12px 0", fontSize: "var(--font-body)", color: "#EF4444", cursor: "pointer" }}
                  >移除</td>
                </tr>
              ))}
            </tbody>
          </table>
          {whitelistError && (
            <div style={{ marginTop: 8, fontSize: "var(--font-body)", color: "#EF4444" }}>{whitelistError}</div>
          )}
        </Card>

        <Card>
          <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 16 }}>
            <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)" }}>
              文件导出申请
            </div>
            <button
              onClick={() => setShowExportFileModal(true)}
              style={{
                height: 32,
                padding: "0 16px",
                borderRadius: "var(--radius-button)",
                background: "transparent",
                color: "var(--color-primary)",
                border: "1px solid var(--color-primary)",
                cursor: "pointer",
                fontSize: "var(--font-body)",
                fontWeight: 500,
                display: "flex",
                alignItems: "center",
                gap: 6,
              }}
            >
              <Download size={14} />
              导出文件
            </button>
          </div>
          <table style={{ width: "100%", borderCollapse: "collapse" }}>
            <thead>
              <tr style={{ background: "#f8fafc" }}>
                <th style={{ textAlign: "left", padding: "10px 12px", fontSize: "var(--font-body)", color: "var(--text-caption)", fontWeight: 400 }}>申请编号</th>
                <th style={{ textAlign: "left", padding: "10px 12px", fontSize: "var(--font-body)", color: "var(--text-caption)", fontWeight: 400 }}>文件数量</th>
                <th style={{ textAlign: "left", padding: "10px 12px", fontSize: "var(--font-body)", color: "var(--text-caption)", fontWeight: 400 }}>总文件大小</th>
                <th style={{ textAlign: "left", padding: "10px 12px", fontSize: "var(--font-body)", color: "var(--text-caption)", fontWeight: 400 }}>状态</th>
                <th style={{ textAlign: "left", padding: "10px 12px", fontSize: "var(--font-body)", color: "var(--text-caption)", fontWeight: 400 }}>申请时间</th>
                <th style={{ textAlign: "left", padding: "10px 12px", fontSize: "var(--font-body)", color: "var(--text-caption)", fontWeight: 400 }}>操作</th>
              </tr>
            </thead>
            <tbody>
              {exportApplications.map((item, index) => (
                <tr key={index} style={{ borderBottom: "1px solid var(--border)" }}>
                  <td style={{ padding: "12px", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{item.id}</td>
                  <td style={{ padding: "12px", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{item.count}</td>
                  <td style={{ padding: "12px", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{item.size}</td>
                  <td style={{ padding: "12px" }}><StatusBadge status={item.status} /></td>
                  <td style={{ padding: "12px", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{item.time}</td>
                  <td style={{ padding: "12px", fontSize: "var(--font-body)", color: "var(--color-primary)", cursor: "pointer" }}>查看详情</td>
                </tr>
              ))}
            </tbody>
          </table>
          {exportError && (
            <div style={{ marginTop: 8, fontSize: "var(--font-body)", color: "#EF4444" }}>{exportError}</div>
          )}
        </Card>
      </div>

      <div style={{ display: "flex", justifyContent: "center", marginTop: 32 }}>
        <button
          onClick={handleDeleteInstance}
          style={{
            height: 36,
            padding: "0 24px",
            borderRadius: "var(--radius-button)",
            background: "transparent",
            color: "#EF4444",
            border: "1px solid #EF4444",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            display: "flex",
            alignItems: "center",
            gap: 6,
          }}
        >
          <Trash2 size={16} />
          删除安全域实例
        </button>
      </div>

      {showImportModal && (
        <div
          style={{
            position: "fixed",
            top: 0,
            left: 0,
            right: 0,
            bottom: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
          onClick={() => setShowImportModal(false)}
        >
          <div
            style={{
              width: 550,
              background: "#FFFFFF",
              borderRadius: 8,
              boxShadow: "0 4px 20px rgba(0, 0, 0, 0.15)",
              padding: "32px",
              position: "relative",
            }}
            onClick={(e) => e.stopPropagation()}
          >
            {/* Header */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 28 }}>
              <h2 style={{ fontSize: "22px", fontWeight: 700, color: "#1a1a2e", margin: 0 }}>导入文件</h2>
              <button
                onClick={() => setShowImportModal(false)}
                style={{
                  background: "none",
                  border: "none",
                  cursor: "pointer",
                  fontSize: "20px",
                  color: "#999999",
                  padding: 4,
                  lineHeight: 1,
                }}
                onMouseEnter={(e) => { e.currentTarget.style.color = "#333"; }}
                onMouseLeave={(e) => { e.currentTarget.style.color = "#999999"; }}
              >
                ×
              </button>
            </div>

            {/* Body */}
            <div style={{ marginBottom: 24 }}>
              <div style={{ fontSize: "16px", color: "#1a1a2e", marginBottom: 8 }}>选择文件：</div>
              <div style={{ display: "flex", gap: 0 }}>
                <div
                  style={{
                    flex: 1,
                    height: 40,
                    padding: "0 12px",
                    background: "#f5f7fa",
                    border: "1px solid #a0c4e8",
                    borderRight: "none",
                    borderRadius: "4px 0 0 4px",
                    display: "flex",
                    alignItems: "center",
                    fontSize: "14px",
                    color: selectedImportFile ? "var(--text-label)" : "#999999",
                    cursor: "default",
                    boxSizing: "border-box",
                  }}
                >
                  {selectedImportFile || "未选择文件"}
                </div>
                <button
                  onClick={() => hiddenFileInputRef.current?.click()}
                  style={{
                    height: 40,
                    padding: "0 16px",
                    background: "#FFFFFF",
                    border: "1px solid #a0c4e8",
                    borderLeft: "none",
                    borderRadius: "0 4px 4px 0",
                    color: "#1e3a8a",
                    fontSize: "14px",
                    cursor: "pointer",
                    fontWeight: 500,
                    boxSizing: "border-box",
                    whiteSpace: "nowrap",
                  }}
                >
                  浏览
                </button>
              </div>
              <input
                ref={hiddenFileInputRef}
                type="file"
                style={{ display: "none" }}
                onChange={(e) => {
                  const file = e.target.files?.[0];
                  if (file) {
                    setSelectedImportFile(file.name);
                  }
                }}
              />

              <div
                style={{
                  marginTop: 16,
                  padding: "12px 16px",
                  background: "#f0f5ff",
                  borderRadius: 4,
                  border: "1px solid #d6e4ff",
                  display: "flex",
                  alignItems: "center",
                  gap: 8,
                }}
              >
                <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="#1e3a8a" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <circle cx="12" cy="12" r="10" />
                  <line x1="12" y1="16" x2="12" y2="12" />
                  <line x1="12" y1="8" x2="12.01" y2="8" />
                </svg>
                <span style={{ fontSize: "14px", color: "#333333" }}>
                  提示：选择要导入到此安全域实例的文件
                </span>
              </div>
            </div>

            {/* Footer */}
            <div style={{ display: "flex", justifyContent: "flex-end", gap: 16 }}>
              <button
                onClick={() => {
                  setShowImportModal(false);
                  setSelectedImportFile("");
                }}
                style={{
                  width: 120,
                  height: 40,
                  borderRadius: "var(--radius-button)",
                  background: "#FFFFFF",
                  color: "#333333",
                  border: "1px solid #d9d9d9",
                  cursor: "pointer",
                  fontSize: "14px",
                  fontWeight: 500,
                }}
              >
                取消
              </button>
              <button
                disabled={!selectedImportFile}
                onClick={() => {
                  if (selectedImportFile) {
                    const now = new Date();
                    const timeStr = `${now.getFullYear()}-${now.getMonth() + 1}-${now.getDate()} ${String(now.getHours()).padStart(2, "0")}:${String(now.getMinutes()).padStart(2, "0")}`;
                    const newExport = {
                      id: `Exp${String(Date.now()).slice(-7)}`,
                      count: 1,
                      size: selectedImportFile.includes(".") ? selectedImportFile.split(".").pop()!.toUpperCase() : "",
                      status: "待审核",
                      time: timeStr,
                    };
                    setExportApplications(prev => [newExport, ...prev]);
                    setShowImportModal(false);
                    setSelectedImportFile("");
                  }
                }}
                style={{
                  width: 120,
                  height: 40,
                  borderRadius: "var(--radius-button)",
                  background: selectedImportFile ? "var(--color-primary)" : "#a0aec0",
                  color: "#FFFFFF",
                  border: "none",
                  cursor: selectedImportFile ? "pointer" : "not-allowed",
                  fontSize: "14px",
                  fontWeight: 500,
                }}
              >
                导入
              </button>
            </div>
          </div>
        </div>
      )}

      {/* 导出文件弹窗 */}
      {showExportFileModal && (
        <div
          onClick={() => { setShowExportFileModal(false); setExportFileName(""); setExportReason(""); }}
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
              width: 620,
              background: "#FFFFFF",
              borderRadius: 8,
              padding: 32,
              boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
            }}
          >
            {/* 弹窗头部 */}
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 28 }}>
              <h2 style={{ fontSize: "24px", fontWeight: "bold", color: "#1a1a2e", margin: 0 }}>
                导出文件
              </h2>
              <button
                onClick={() => { setShowExportFileModal(false); setExportFileName(""); setExportReason(""); }}
                style={{ border: "none", background: "none", cursor: "pointer", fontSize: "24px", color: "#999", padding: "0 4px", lineHeight: 1 }}
                onMouseEnter={(e) => { e.currentTarget.style.color = "#333"; }}
                onMouseLeave={(e) => { e.currentTarget.style.color = "#999"; }}
              >×</button>
            </div>

            {/* 弹窗内容 */}
            <div style={{ marginBottom: 28 }}>
              {/* 字段1：选择文件 */}
              <div style={{ marginBottom: 24 }}>
                <div style={{ fontSize: "16px", fontWeight: "bold", color: "#1a1a2e", marginBottom: 10 }}>
                  <span style={{ color: "#ff4d4f" }}>*</span> 选择文件：
                </div>
                <div style={{ display: "flex", gap: 8 }}>
                  <div
                    style={{
                      flex: 1,
                      height: 44,
                      border: "1px solid #a0c4e8",
                      borderRadius: 4,
                      background: "#f5f7fa",
                      display: "flex",
                      alignItems: "center",
                      padding: "0 12px",
                      boxSizing: "border-box",
                    }}
                  >
                    <span style={{ fontSize: "14px", color: exportFileName ? "var(--text-label)" : "#999" }}>
                      {exportFileName || "请选择需要导出的文件"}
                    </span>
                  </div>
                  <button
                    onClick={() => {
                      const input = document.querySelector<HTMLInputElement>("#export-file-input");
                      input?.click();
                    }}
                    style={{
                      height: 44,
                      padding: "0 20px",
                      borderRadius: 4,
                      background: "#FFFFFF",
                      color: "var(--color-primary)",
                      border: "1px solid var(--color-primary)",
                      cursor: "pointer",
                      fontSize: "14px",
                      fontWeight: 500,
                      whiteSpace: "nowrap",
                      display: "flex",
                      alignItems: "center",
                      gap: 6,
                      transition: "background-color 120ms",
                    }}
                    onMouseEnter={(e) => { e.currentTarget.style.background = "#E8F0FE"; }}
                    onMouseLeave={(e) => { e.currentTarget.style.background = "#FFFFFF"; }}
                  >
                    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="var(--color-primary)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                      <path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4" />
                      <polyline points="7 10 12 15 17 10" />
                      <line x1="12" y1="15" x2="12" y2="3" />
                    </svg>
                    浏览
                  </button>
                </div>
                <input
                  id="export-file-input"
                  type="file"
                  style={{ display: "none" }}
                  onChange={(e) => {
                    const file = e.target.files?.[0];
                    if (file) setExportFileName(file.name);
                  }}
                />
              </div>

              {/* 字段2：导出原因 */}
              <div style={{ marginBottom: 20 }}>
                <div style={{ fontSize: "16px", fontWeight: "bold", color: "#1a1a2e", marginBottom: 10 }}>
                  导出原因：
                </div>
                <textarea
                  value={exportReason}
                  onChange={(e) => setExportReason(e.target.value)}
                  placeholder="您可以在此填写导出原因，原因可能会被安全域创建方看到，也可能会作为原因报告留存。"
                  style={{
                    width: "100%",
                    height: 130,
                    border: "1px solid #a0c4e8",
                    borderRadius: 4,
                    background: "#f5f7fa",
                    padding: 12,
                    fontSize: "14px",
                    color: "var(--text-label)",
                    resize: "none",
                    outline: "none",
                    boxSizing: "border-box",
                    fontFamily: "inherit",
                    lineHeight: 1.6,
                  }}
                />
              </div>

              {/* 底部提示条 */}
              <div style={{
                padding: 16,
                background: "#f0f5ff",
                borderRadius: 4,
                fontSize: "14px",
                color: "#45556C",
                lineHeight: 1.6,
              }}>
                您的资料被提交，经安全域创建者/使用方同意后才可导出至安全域外部空间。
              </div>
            </div>

            {/* 弹窗底部 */}
            <div style={{ display: "flex", justifyContent: "flex-end" }}>
              <button
                style={{
                  width: 180,
                  height: 42,
                  borderRadius: 4,
                  border: "none",
                  background: "#a0aec0",
                  color: "#FFFFFF",
                  cursor: "pointer",
                  fontSize: "15px",
                  fontWeight: 500,
                }}
              >确定</button>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}

function EndedPage({ instance }: { instance: InstanceInfo }) {
  return (
    <>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName || "公共数据集共享"}实例
        </h1>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>实例编号</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceCode || "121913213132"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>名称</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName || "公共数据集共享"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <EndedStatusBadge status="已结束" />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>路径</span>
              <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer", display: "flex", alignItems: "center", gap: 4 }}>
                {instance.diskPartition || "本地磁盘D"}
                <ExternalLink size={14} />
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域创建方</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.creatorUserId || "熠智科技"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>创建时间</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.createdAtText || "2025-3-7 14:38"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>结束时间</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                2025-11-7 14:38
              </span>
            </div>
          </div>
        </Card>

        <div style={{
          padding: "16px 24px",
          background: "#f5f7fa",
          borderRadius: "var(--radius-button)",
          border: "1px solid #e8e8e8",
          display: "flex",
          alignItems: "center",
          gap: 12,
        }}>
          <div style={{
            width: 28,
            height: 28,
            borderRadius: "50%",
            border: "1.5px solid #909090",
            color: "#909090",
            fontSize: "14px",
            fontWeight: 600,
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            flexShrink: 0,
          }}>
            !
          </div>
          <span style={{ fontSize: "var(--font-body)", color: "#666666" }}>
            此安全域实例已到期结束，相关数据已被清理。
          </span>
        </div>
      </div>
    </>
  );
}

function RejectedPage({ instance }: { instance: InstanceInfo }) {
  const navigate = useNavigate();

  const handleReapply = () => {
    navigate(`/domains/${instance.domainCode}/instances/create`);
  };

  return (
    <>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName || "公共数据集共享"}实例
        </h1>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>实例编号</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceCode || "121913213132"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>名称</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName || "公共数据集共享"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <RejectedStatusBadge status="已拒绝" />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>路径</span>
              <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer", display: "flex", alignItems: "center", gap: 4 }}>
                {instance.diskPartition || "本地磁盘D"}
                <ExternalLink size={14} />
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域创建方</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.creatorUserId || "熠智科技"}
              </span>
            </div>
            <div></div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>拒绝时间</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                2025-5-7 14:38
              </span>
            </div>
          </div>
        </Card>

        <div style={{
          padding: "16px 24px",
          background: "#FFFFFF",
          borderRadius: 8,
          border: "1px solid #e8e8e8",
          display: "flex",
          alignItems: "center",
          justifyContent: "center",
        }}>
          <div style={{ fontSize: "17px", color: "#DC2626" }}>申请被拒绝</div>
        </div>

        <div style={{
          display: "flex",
          alignItems: "center",
          justifyContent: "center",
          marginTop: 16,
        }}>
          <div
            onClick={handleReapply}
            style={{ fontSize: "14px", color: "var(--color-primary)", textDecoration: "underline", cursor: "pointer" }}
          >
            重新申请
          </div>
        </div>
      </div>
    </>
  );
}

function AuthorizedPage({ instance, onUpdateInstance }: { instance: InstanceInfo; onUpdateInstance?: (updated: InstanceInfo) => void }) {
  const [showDurationModal, setShowDurationModal] = useState(false);
  const [showPaymentModal, setShowPaymentModal] = useState(false);
  const [showSuccessModal, setShowSuccessModal] = useState(false);
  const [showFailureModal, setShowFailureModal] = useState(false);
  const [isLoading, setIsLoading] = useState(false);
  const [isInstantiationFailed, setIsInstantiationFailed] = useState(false);
  const [progress, setProgress] = useState(0);
  const [remainingTime, setRemainingTime] = useState(1800);
  const [duration, setDuration] = useState("");

  useEffect(() => {
    if (!isLoading) return;

    const interval = setInterval(() => {
      setProgress(prev => {
        if (prev >= 100) {
          clearInterval(interval);
          setTimeout(() => {
            if (Math.random() > 0.5) {
              if (onUpdateInstance) {
                onUpdateInstance({
                  ...instance,
                  instanceStatus: 1,
                  statusText: "运行中",
                });
              }
            } else {
              setIsInstantiationFailed(true);
              setIsLoading(false);
            }
          }, 500);
          return 100;
        }
        return prev + 1;
      });
      setRemainingTime(prev => {
        if (prev <= 0) return 0;
        return prev - 1;
      });
    }, 1800);

    return () => clearInterval(interval);
  }, [isLoading, instance, onUpdateInstance]);

  const formatTime = (seconds: number) => {
    const h = Math.floor(seconds / 3600);
    const m = Math.floor((seconds % 3600) / 60);
    const s = seconds % 60;
    return `${h.toString().padStart(2, '0')}:${m.toString().padStart(2, '0')}:${s.toString().padStart(2, '0')}`;
  };

  const handleInstantiate = () => {
    setShowDurationModal(true);
  };

  const handleDurationConfirm = () => {
    setShowDurationModal(false);
    setShowPaymentModal(true);
  };

  const handlePaymentConfirm = () => {
    setShowPaymentModal(false);
    setShowSuccessModal(true);
  };

  const handlePaymentCancel = () => {
    setShowPaymentModal(false);
    setShowFailureModal(true);
  };

  const handleSuccessConfirm = () => {
    setShowSuccessModal(false);
    setIsLoading(true);
    setProgress(0);
    setRemainingTime(1800);
  };

  const handleFailureConfirm = () => {
    setShowFailureModal(false);
  };

  const handleReInstantiate = () => {
    setIsInstantiationFailed(false);
    setIsLoading(true);
    setProgress(0);
    setRemainingTime(1800);
  };

  const estimatedCost = () => {
    const size = instance.volumnSize || 250;
    const dur = parseInt(duration) || 0;
    return (size * dur * 1).toFixed(2);
  };

  if (isInstantiationFailed) {
    return (
      <div style={{ display: "flex", flexDirection: "column", minHeight: "calc(100vh - 64px)" }}>
        <header style={{ marginBottom: 32 }}>
          <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
            {instance.instanceName || "公共数据集共享"}实例
          </h1>
        </header>

        <div style={{
          background: "#FFFFFF",
          borderRadius: 8,
          border: "1px solid #ffccc7",
          padding: "80px 40px",
          display: "flex",
          flexDirection: "column",
          alignItems: "center",
        }}>
          <div style={{
            width: 64,
            height: 64,
            borderRadius: "50%",
            background: "#fff1f0",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
          }}>
            <svg width="32" height="32" viewBox="0 0 24 24" fill="none" stroke="#ff4d4f" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
              <line x1="18" y1="6" x2="6" y2="18" />
              <line x1="6" y1="6" x2="18" y2="18" />
            </svg>
          </div>
          <span style={{ fontSize: "18px", color: "var(--text-heading)", marginTop: 16, fontWeight: 600 }}>安全域实例化失败</span>
          <span style={{ fontSize: "14px", color: "var(--text-label)", marginTop: 8 }}>
            错误码 <span style={{ color: "var(--color-primary)" }}>202</span>，请重试或联系技术支持团队获取帮助
          </span>
          <button
            onClick={handleReInstantiate}
            style={{
              height: 36,
              padding: "0 20px",
              borderRadius: "var(--radius-button)",
              background: "var(--color-primary)",
              color: "var(--color-primary-text)",
              border: "none",
              cursor: "pointer",
              fontSize: "var(--font-body)",
              marginTop: 24,
              display: "flex",
              alignItems: "center",
              gap: 8,
            }}
          >
            <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
              <polyline points="23 4 23 10 17 10" />
              <polyline points="1 20 1 14 7 14" />
              <path d="M3.51 9a9 9 0 0 1 14.85-3.36L23 10M1 14l4.64 4.36A9 9 0 0 0 20.49 15" />
            </svg>
            重新实例化
          </button>
        </div>
      </div>
    );
  }

  if (isLoading) {
    return (
      <div style={{ display: "flex", flexDirection: "column", minHeight: "calc(100vh - 64px)" }}>
        <header style={{ marginBottom: 32 }}>
          <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
            {instance.instanceName || "公共数据集共享"}实例
          </h1>
        </header>

        <div style={{ display: "flex", flexDirection: "column", gap: 16 }}>
          <Card>
            <div style={{
              display: "grid",
              gridTemplateColumns: "1fr 1fr",
              gap: "24px 32px",
            }}>
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>名称</span>
                <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                  {instance.instanceName || "公共数据共享"}
                </span>
              </div>
              <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
                <AuthorizedStatusBadge status="已授权" />
              </div>
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>授权时间</span>
                <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                  {instance.createdAtText || "2025-5-7 14:38"}
                </span>
              </div>
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域创建方</span>
                <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                  {instance.creatorUserId || "熠智科技"}
                </span>
              </div>
              <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>路径</span>
                <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer" }}>
                  {instance.diskPartition || "本地磁盘D"}
                </span>
              </div>
            </div>
          </Card>

          <Card>
            <div style={{ textAlign: "center", marginBottom: 24 }}>
              <span style={{ fontSize: "18px", color: "var(--text-heading)", fontWeight: 500 }}>实例化安全域</span>
            </div>

            <div style={{ display: "flex", justifyContent: "space-between", marginBottom: 12 }}>
              <span style={{ fontSize: "14px", color: "var(--text-label)" }}>{progress}%</span>
              <span style={{ fontSize: "14px", color: "#8c8c8c" }}>剩余时间：{formatTime(remainingTime)}</span>
            </div>

            <div style={{
              height: 10,
              background: "#f0f0f0",
              borderRadius: 5,
              overflow: "hidden",
            }}>
              <div
                style={{
                  height: "100%",
                  background: "var(--color-primary)",
                  borderRadius: 5,
                  width: `${progress}%`,
                  transition: "width 1.8s ease-out",
                }}
              />
            </div>

            <div style={{ textAlign: "center", marginTop: 16 }}>
              <span style={{ fontSize: "14px", color: "#8c8c8c" }}>正在实例化安全域中，请耐心等待....</span>
            </div>
          </Card>
        </div>
      </div>
    );
  }

  return (
    <div style={{ display: "flex", flexDirection: "column", minHeight: "calc(100vh - 64px)" }}>
      <header style={{ marginBottom: 32, display: "flex", justifyContent: "space-between", alignItems: "center" }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {instance.instanceName || "公共数据集共享"}实例
        </h1>
        <button
          onClick={handleInstantiate}
          style={{
            height: 36,
            padding: "0 20px",
            borderRadius: "var(--radius-button)",
            background: "var(--color-primary)",
            color: "var(--color-primary-text)",
            border: "none",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            display: "flex",
            alignItems: "center",
            gap: 8,
          }}
        >
          <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
            <polygon points="5 3 19 12 5 21 5 3" />
          </svg>
          实例化安全域
        </button>
      </header>

      <div style={{ display: "flex", flexDirection: "column", gap: 16 }}>
        <Card>
          <div style={{
            display: "grid",
            gridTemplateColumns: "1fr 1fr",
            gap: "24px 32px",
          }}>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>名称</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName || "公共数据共享"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>状态</span>
              <AuthorizedStatusBadge status="已授权" />
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>授权时间</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.createdAtText || "2025-5-7 14:38"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域创建方</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.creatorUserId || "熠智科技"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>路径</span>
              <span style={{ fontSize: "16px", color: "var(--color-primary)", cursor: "pointer" }}>
                {instance.diskPartition || "本地磁盘D"}
              </span>
            </div>
          </div>
        </Card>

        <div style={{
          padding: "24px",
          background: "#E8F0FE",
          borderRadius: 8,
          border: "1px solid var(--color-primary)",
          display: "flex",
          alignItems: "center",
          gap: 12,
        }}>
          <svg width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="var(--color-primary)" strokeWidth="1.5" strokeLinecap="round" strokeLinejoin="round">
            <circle cx="12" cy="12" r="10" />
            <line x1="12" y1="16" x2="12" y2="12" />
            <line x1="12" y1="8" x2="12.01" y2="8" />
          </svg>
          <span style={{ fontSize: "14px", color: "var(--text-label)" }}>
            此安全域实例化申请已被授权通过，请点击"实例化安全域"按钮进行实例化操作。
          </span>
        </div>
      </div>

      {showDurationModal && (
        <div
          style={{
            position: "fixed",
            top: 0,
            left: 0,
            right: 0,
            bottom: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1000,
          }}
          onClick={() => setShowDurationModal(false)}
        >
          <div
            style={{
              width: 550,
              background: "#FFFFFF",
              borderRadius: 8,
              boxShadow: "0 4px 20px rgba(0, 0, 0, 0.15)",
              padding: 24,
              position: "relative",
            }}
            onClick={(e) => e.stopPropagation()}
          >
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 24 }}>
              <h2 style={{ fontSize: "18px", fontWeight: 600, color: "var(--text-heading)", margin: 0 }}>运行时长设置</h2>
              <button
                onClick={() => setShowDurationModal(false)}
                style={{
                  background: "none",
                  border: "none",
                  cursor: "pointer",
                  fontSize: "18px",
                  color: "#999999",
                  padding: 4,
                  lineHeight: 1,
                }}
                onMouseEnter={(e) => {
                  e.currentTarget.style.color = "#333";
                }}
                onMouseLeave={(e) => {
                  e.currentTarget.style.color = "#999999";
                }}
              >
                ×
              </button>
            </div>

            <div style={{ marginBottom: 24 }}>
              <span style={{ fontSize: "14px", color: "var(--text-label)" }}>运行时长</span>
              <span style={{ color: "#fb2c36", marginLeft: 2 }}>*</span>
            </div>

            <div style={{ display: "flex", alignItems: "center", marginBottom: 12 }}>
              <input
                type="text"
                value={duration}
                onChange={(e) => setDuration(e.target.value)}
                placeholder="请输入安全域实例运行时长"
                style={{
                  flex: 1,
                  height: 36,
                  padding: "0 12px",
                  borderRadius: "var(--radius-button)",
                  border: "1px solid var(--border-field)",
                  background: "var(--bg-gray)",
                  fontSize: "var(--font-body)",
                  color: "var(--text-label)",
                  outline: "none",
                  boxSizing: "border-box",
                }}
              />
              <span style={{ marginLeft: 8, fontSize: "14px", color: "var(--text-label)" }}>个月</span>
            </div>

            <div style={{ fontSize: "12px", color: "#8c8c8c", lineHeight: 1.6, marginBottom: 24 }}>
              运行时长不可修改且不可续期，到期后安全域实例将被删除（该安全域对应的原文件无影响）
            </div>

            <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
              <button
                onClick={() => setShowDurationModal(false)}
                style={{
                  height: 32,
                  padding: "0 16px",
                  borderRadius: "var(--radius-button)",
                  background: "#FFFFFF",
                  color: "var(--text-label)",
                  border: "1px solid var(--border-field)",
                  cursor: "pointer",
                  fontSize: "var(--font-body)",
                }}
              >
                取消
              </button>
              <button
                disabled={!duration.trim()}
                onClick={handleDurationConfirm}
                style={{
                  height: 32,
                  padding: "0 16px",
                  borderRadius: "var(--radius-button)",
                  background: duration.trim() ? "var(--color-primary)" : "#f5f5f5",
                  color: duration.trim() ? "var(--color-primary-text)" : "#CCCCCC",
                  border: "none",
                  cursor: duration.trim() ? "pointer" : "not-allowed",
                  fontSize: "var(--font-body)",
                }}
              >
                确定
              </button>
            </div>
          </div>
        </div>
      )}

      {showPaymentModal && (
        <div
          style={{
            position: "fixed",
            top: 0,
            left: 0,
            right: 0,
            bottom: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1001,
          }}
          onClick={() => setShowPaymentModal(false)}
        >
          <div
            style={{
              width: 550,
              background: "#FFFFFF",
              borderRadius: 8,
              boxShadow: "0 4px 20px rgba(0, 0, 0, 0.15)",
              padding: 24,
              position: "relative",
            }}
            onClick={(e) => e.stopPropagation()}
          >
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 24 }}>
              <h2 style={{ fontSize: "18px", fontWeight: 600, color: "var(--text-heading)", margin: 0 }}>安全域实例付款确认</h2>
              <button
                onClick={() => setShowPaymentModal(false)}
                style={{
                  background: "none",
                  border: "none",
                  cursor: "pointer",
                  fontSize: "18px",
                  color: "#999999",
                  padding: 4,
                  lineHeight: 1,
                }}
              >
                ×
              </button>
            </div>

            <div style={{
              padding: "16px",
              background: "#fffbe6",
              borderRadius: 8,
              border: "1px solid #ffe58f",
              display: "flex",
              alignItems: "flex-start",
              gap: 12,
              marginBottom: 24,
            }}>
              <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="#faad14" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                <circle cx="12" cy="12" r="10" />
                <line x1="12" y1="8" x2="12" y2="12" />
                <line x1="12" y1="16" x2="12.01" y2="16" />
              </svg>
              <span style={{ fontSize: "14px", color: "var(--text-label)", lineHeight: 1.6 }}>
                此安全域的费用支付方为使用方，实例化此安全域需支付以下费用，具体扣费：
              </span>
            </div>

            <div style={{ marginBottom: 24 }}>
              <div style={{ display: "flex", justifyContent: "space-between", marginBottom: 16 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>安全域实例大小：</span>
                <span style={{ fontSize: "14px", color: "var(--text-label)" }}>{instance.volumnSize || 250} GB</span>
              </div>
              <div style={{ display: "flex", justifyContent: "space-between", marginBottom: 16 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>实例时长：</span>
                <span style={{ fontSize: "14px", color: "var(--text-label)" }}>{duration}个月</span>
              </div>
              <div style={{ display: "flex", justifyContent: "space-between", marginBottom: 16 }}>
                <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>计费规则：</span>
                <span style={{ fontSize: "14px", color: "var(--text-label)" }}>1元/（GB·月）</span>
              </div>

              <div style={{ borderTop: "1px solid #f0f0f0", paddingTop: 16 }}>
                <div style={{ display: "flex", justifyContent: "space-between" }}>
                  <span style={{ fontSize: "14px", color: "var(--text-caption)" }}>预计费用：</span>
                  <span style={{ fontSize: "14px", color: "var(--text-label)", fontWeight: 600 }}>{estimatedCost()}元</span>
                </div>
              </div>
            </div>

            <div style={{ display: "flex", justifyContent: "flex-end", gap: 12 }}>
              <button
                onClick={handlePaymentCancel}
                style={{
                  height: 32,
                  padding: "0 16px",
                  borderRadius: "var(--radius-button)",
                  background: "#FFFFFF",
                  color: "var(--text-label)",
                  border: "1px solid var(--border-field)",
                  cursor: "pointer",
                  fontSize: "var(--font-body)",
                }}
              >
                取消
              </button>
              <button
                onClick={handlePaymentConfirm}
                style={{
                  height: 32,
                  padding: "0 16px",
                  borderRadius: "var(--radius-button)",
                  background: "#1e3a8a",
                  color: "#FFFFFF",
                  border: "none",
                  cursor: "pointer",
                  fontSize: "var(--font-body)",
                }}
              >
                确认支付
              </button>
            </div>
          </div>
        </div>
      )}

      {showSuccessModal && (
        <div
          style={{
            position: "fixed",
            top: 0,
            left: 0,
            right: 0,
            bottom: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1002,
          }}
          onClick={() => setShowSuccessModal(false)}
        >
          <div
            style={{
              width: 450,
              background: "#FFFFFF",
              borderRadius: 8,
              boxShadow: "0 4px 20px rgba(0, 0, 0, 0.15)",
              padding: 24,
              position: "relative",
            }}
            onClick={(e) => e.stopPropagation()}
          >
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 24 }}>
              <h2 style={{ fontSize: "18px", fontWeight: 600, color: "var(--text-heading)", margin: 0 }}>安全域实例付款确认</h2>
              <button
                onClick={() => setShowSuccessModal(false)}
                style={{
                  background: "none",
                  border: "none",
                  cursor: "pointer",
                  fontSize: "18px",
                  color: "#999999",
                  padding: 4,
                  lineHeight: 1,
                }}
              >
                ×
              </button>
            </div>

            <div style={{ display: "flex", flexDirection: "column", alignItems: "center" }}>
              <div style={{
                width: 64,
                height: 64,
                borderRadius: "50%",
                background: "#f6ffed",
                display: "flex",
                alignItems: "center",
                justifyContent: "center",
              }}>
                <svg width="32" height="32" viewBox="0 0 24 24" fill="none" stroke="#52c41a" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <polyline points="20 6 9 17 4 12" />
                </svg>
              </div>
              <span style={{ fontSize: "18px", color: "var(--text-heading)", marginTop: 16, fontWeight: 500 }}>支付成功</span>
            </div>

            <button
              onClick={handleSuccessConfirm}
              style={{
                width: "100%",
                height: 40,
                borderRadius: "var(--radius-button)",
                background: "var(--color-primary)",
                color: "var(--color-primary-text)",
                border: "none",
                cursor: "pointer",
                fontSize: "var(--font-body)",
                marginTop: 32,
              }}
            >
              确定
            </button>
          </div>
        </div>
      )}

      {showFailureModal && (
        <div
          style={{
            position: "fixed",
            top: 0,
            left: 0,
            right: 0,
            bottom: 0,
            background: "rgba(0, 0, 0, 0.5)",
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            zIndex: 1002,
          }}
          onClick={() => setShowFailureModal(false)}
        >
          <div
            style={{
              width: 450,
              background: "#FFFFFF",
              borderRadius: 8,
              boxShadow: "0 4px 20px rgba(0, 0, 0, 0.15)",
              padding: 24,
              position: "relative",
            }}
            onClick={(e) => e.stopPropagation()}
          >
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginBottom: 24 }}>
              <h2 style={{ fontSize: "18px", fontWeight: 600, color: "var(--text-heading)", margin: 0 }}>安全域实例付款确认</h2>
              <button
                onClick={() => setShowFailureModal(false)}
                style={{
                  background: "none",
                  border: "none",
                  cursor: "pointer",
                  fontSize: "18px",
                  color: "#999999",
                  padding: 4,
                  lineHeight: 1,
                }}
              >
                ×
              </button>
            </div>

            <div style={{ display: "flex", flexDirection: "column", alignItems: "center" }}>
              <div style={{
                width: 64,
                height: 64,
                borderRadius: "50%",
                background: "#fff1f0",
                display: "flex",
                alignItems: "center",
                justifyContent: "center",
              }}>
                <svg width="32" height="32" viewBox="0 0 24 24" fill="none" stroke="#ff4d4f" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <line x1="18" y1="6" x2="6" y2="18" />
                  <line x1="6" y1="6" x2="18" y2="18" />
                </svg>
              </div>
              <span style={{ fontSize: "18px", color: "var(--text-heading)", marginTop: 16, fontWeight: 600 }}>支付失败</span>
              <span style={{ fontSize: "14px", color: "#8c8c8c", marginTop: 8 }}>账户余额不足，请先进行充值后重试</span>
            </div>

            <button
              onClick={handleFailureConfirm}
              style={{
                width: "100%",
                height: 40,
                borderRadius: "var(--radius-button)",
                background: "#1e3a8a",
                color: "#FFFFFF",
                border: "none",
                cursor: "pointer",
                fontSize: "var(--font-body)",
                marginTop: 32,
              }}
            >
              重新支付
            </button>
          </div>
        </div>
      )}
    </div>
  );
}

export default function InstanceDetailPage({ instances, onUpdateInstance }: { instances: InstanceInfo[]; onUpdateInstance?: (updated: InstanceInfo) => void }) {
  const { instanceCode = "" } = useParams();
  const [preview] = usePreviewMode();
  const [instance, setInstance] = useState<InstanceInfo | null>(null);
  const [loadError, setLoadError] = useState("");

  useEffect(() => {
    setLoadError("");
    const localInstance = instances.find(i => i.instanceCode === instanceCode);
    if (localInstance) {
      setInstance(localInstance);
      return;
    }
    instanceApi.detail(instanceCode)
      .then(setInstance)
      .catch((e: ApiError) => {
        if (preview) {
          const isPending = instanceCode.startsWith("instance-") && !instanceCode.startsWith("instance-001");
          setInstance(isPending ? MOCK_INSTANCE_PENDING : MOCK_INSTANCE_RUNNING);
          return;
        }
        setInstance(null);
        setLoadError(e.message || "未找到该实例");
      });
  }, [instanceCode, instances, preview]);

  if (loadError) return <EmptyState text={loadError} />;

  if (!instance) return <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)" }}>加载中…</div>;

  switch (instance.statusText) {
    case "待审核":
      return <PendingPage instance={instance} />;
    case "运行中":
      return <RunningPage instance={instance} />;
    case "已结束":
      return <EndedPage instance={instance} />;
    case "已拒绝":
      return <RejectedPage instance={instance} />;
    case "已授权":
      return <AuthorizedPage instance={instance} onUpdateInstance={onUpdateInstance} />;
    default:
      return <PendingPage instance={instance} />;
  }
}
