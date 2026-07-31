import { useEffect, useState } from "react";

import { ApiError, auditApi, type AuditInfo } from "../api/client";
import { MOCK_AUDITS_EXPORT, MOCK_AUDITS_WHITELIST } from "../api/mockData";
import { usePreviewMode } from "../state/previewMode";
import { Button, Card, DataTable, ErrorNotice, StatusBadge } from "../components/ui";

type AuditType = "instance" | "whitelist" | "export";

const TYPE_LABEL: Record<AuditType, string> = {
  instance: "实例化",
  whitelist: "进程白名单",
  export: "文件导出",
};

// 全域待审核列表，对应 dv audit list。
//
// 三类申请与 CLI 一一对应：实例化（dv audit instance）、进程白名单
// （dv audit whitelist）、文件导出（dv audit export）。不传 domain 时网关会跨
// "本人创建的全部安全域"聚合——此前这里直接把空 domain 透传给 SDK，而 SDK 那侧是
// `domain_code == ""` 的精确匹配，导致本页在真实模式下恒为空。
export default function AuditsPage() {
  const [preview] = usePreviewMode();
  const [type, setType] = useState<AuditType>("instance");
  const [audits, setAudits] = useState<AuditInfo[]>([]);
  const [error, setError] = useState("");
  const [pendingOnly, setPendingOnly] = useState(true);
  const [deciding, setDeciding] = useState("");

  function reload() {
    if (preview) {
      setAudits(type === "export" ? MOCK_AUDITS_EXPORT : type === "whitelist" ? MOCK_AUDITS_WHITELIST : []);
      setError("");
      return;
    }
    setError("");
    auditApi.list(type, undefined, pendingOnly)
      .then((r) => setAudits(r.audits))
      .catch((e: ApiError) => setError(e.message));
  }
  useEffect(reload, [type, preview, pendingOnly]);

  async function decide(a: AuditInfo, approved: boolean) {
    setError("");
    if (preview) {
      setAudits((prev) => prev.map((item) => item.applyCode === a.applyCode
        ? { ...item, status: approved ? 1 : 2, statusText: approved ? "已授权" : "已拒绝" }
        : item));
      return;
    }
    setDeciding(a.applyCode + a.fileCode);
    try {
      if (type === "instance") {
        // 实例化申请走独立端点，applyCode 即实例编号（dv audit instance）。
        await auditApi.decideInstance(a.applyCode, approved);
      } else {
        // 通过时不需要传任何凭据：approveSign 由 CoreLib 用安全域私钥对本地记录的
        // fileHash 现签。reason 只在拒绝时有意义。
        await auditApi.decide(a.applyCode, approved, a.fileCode);
      }
      reload();
    } catch (e) {
      setError(e instanceof ApiError ? e.message : String(e));
    } finally {
      setDeciding("");
    }
  }

  const columns = [
    { key: "file", title: type === "instance" ? "实例名称" : "文件/程序", render: (a: AuditInfo) => a.fileName || "-" },
    { key: "apply", title: type === "instance" ? "实例编号" : "申请编号", render: (a: AuditInfo) => a.applyCode },
    ...(type === "instance"
      ? []
      : [{ key: "instance", title: "实例", render: (a: AuditInfo) => a.instanceCode || "-" }]),
    { key: "domain", title: "所属安全域", render: (a: AuditInfo) => a.domainName || "-" },
    { key: "status", title: "状态", render: (a: AuditInfo) => <StatusBadge status={a.statusText} /> },
    ...(type === "export"
      ? []
      : [{ key: "expire", title: "授权期限", render: (a: AuditInfo) => a.expireAtText || "-" }]),
    { key: "time", title: "申请时间", render: (a: AuditInfo) => a.createdAtText },
    { key: "act", title: "操作", render: (a: AuditInfo) => (
      a.status === 0 ? (
        <div style={{ display: "flex", gap: 8 }}>
          <Button variant="primary" disabled={deciding === a.applyCode + a.fileCode} onClick={() => decide(a, true)}>通过</Button>
          <Button variant="danger" disabled={deciding === a.applyCode + a.fileCode} onClick={() => decide(a, false)}>拒绝</Button>
        </div>
      ) : <span style={{ color: "var(--text-caption)" }}>已处理</span>
    ) },
  ];

  return (
    <>
      <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)" }}>审核</h1>
      {error && <ErrorNotice message={error} />}
      <Card
        title={`${TYPE_LABEL[type]}申请（${audits.length}）`}
        actions={
          <div style={{ display: "flex", gap: 12, alignItems: "center" }}>
            <label style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)", display: "flex", alignItems: "center", gap: 6, cursor: "pointer" }}>
              <input type="checkbox" checked={pendingOnly} onChange={(e) => setPendingOnly(e.target.checked)} />
              仅待审核
            </label>
            <select value={type} onChange={(e) => setType(e.target.value as AuditType)}
                    style={{ height: 32, borderRadius: 6, border: "1px solid var(--border-field)" }}>
              <option value="instance">实例化</option>
              <option value="whitelist">进程白名单</option>
              <option value="export">文件导出</option>
            </select>
          </div>
        }
      >
        <DataTable<AuditInfo> rows={audits} empty="暂无待审核申请" columns={columns} />
      </Card>
    </>
  );
}
