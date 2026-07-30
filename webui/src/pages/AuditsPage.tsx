import { useEffect, useState } from "react";

import { ApiError, auditApi, type AuditInfo } from "../api/client";
import { MOCK_AUDITS_EXPORT, MOCK_AUDITS_WHITELIST } from "../api/mockData";
import { usePreviewMode } from "../state/previewMode";
import { Button, Card, DataTable, ErrorNotice, StatusBadge } from "../components/ui";

export default function AuditsPage() {
  const [preview] = usePreviewMode();
  const [type, setType] = useState<"whitelist" | "export">("whitelist");
  const [audits, setAudits] = useState<AuditInfo[]>([]);
  const [error, setError] = useState("");

  function reload() {
    if (preview) {
      setAudits(type === "whitelist" ? MOCK_AUDITS_WHITELIST : MOCK_AUDITS_EXPORT);
      setError("");
      return;
    }
    auditApi.list(type)
      .then((r) => setAudits(r.audits))
      .catch((e: ApiError) => setError(e.message));
  }
  useEffect(reload, [type, preview]);

  async function decide(a: AuditInfo, approved: boolean) {
    setError("");
    if (preview) {
      setAudits((prev) => prev.map((item) => item.applyCode === a.applyCode
        ? { ...item, status: approved ? 1 : 2, statusText: approved ? "已授权" : "已拒绝" }
        : item));
      return;
    }
    try {
      await auditApi.decide(a.applyCode, approved, a.fileCode);
      reload();
    } catch (e) {
      setError(e instanceof ApiError ? e.message : String(e));
    }
  }

  return (
    <>
      <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)" }}>审核</h1>
      {error && <ErrorNotice message={error} />}
      <Card
        title={`${type === "whitelist" ? "进程白名单" : "文件导出"}申请（${audits.length}）`}
        actions={
          <select value={type} onChange={(e) => setType(e.target.value as "whitelist" | "export")}
                  style={{ height: 32, borderRadius: 6, border: "1px solid var(--border-field)" }}>
            <option value="whitelist">进程白名单</option>
            <option value="export">文件导出</option>
          </select>
        }
      >
        <DataTable<AuditInfo>
          rows={audits}
          empty="暂无待审核申请"
          columns={[
            { key: "file", title: "文件/程序", render: (a) => a.fileName },
            { key: "apply", title: "申请编号", render: (a) => a.applyCode },
            { key: "instance", title: "实例", render: (a) => a.instanceCode || "-" },
            { key: "status", title: "状态", render: (a) => <StatusBadge status={a.statusText} /> },
            { key: "time", title: "申请时间", render: (a) => a.createdAtText },
            { key: "act", title: "操作", render: (a) => (
              <div style={{ display: "flex", gap: 8 }}>
                <Button variant="primary" onClick={() => decide(a, true)}>通过</Button>
                <Button variant="danger" onClick={() => decide(a, false)}>拒绝</Button>
              </div>
            ) },
          ]}
        />
      </Card>
    </>
  );
}
