import { useEffect, useState } from "react";
import { useParams } from "react-router-dom";

import { ApiError, domainApi, instanceApi, type DomainInfo, type InstanceInfo } from "../api/client";
import { Card, DataTable, EmptyState, ErrorNotice, StatusBadge } from "../components/ui";

function Field({ label, value }: { label: string; value: React.ReactNode }) {
  return (
    <div style={{ display: "flex", padding: "8px 0" }}>
      <div style={{ width: 110, color: "var(--text-caption)", flexShrink: 0 }}>{label}</div>
      <div style={{ color: "var(--text-label)", wordBreak: "break-all" }}>{value}</div>
    </div>
  );
}

export default function DomainDetailPage() {
  const { code = "" } = useParams();
  const [domain, setDomain] = useState<DomainInfo | null>(null);
  const [instances, setInstances] = useState<InstanceInfo[]>([]);
  const [error, setError] = useState("");

  useEffect(() => {
    setError("");
    domainApi.detail(code).then(setDomain).catch((e: ApiError) => setError(e.message));
    instanceApi.list(code).then((r) => setInstances(r.instances)).catch(() => undefined);
  }, [code]);

  if (error) return <ErrorNotice message={error} />;
  if (!domain) return <EmptyState text="加载中…" />;

  return (
    <>
      <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)" }}>
        {domain.domainName}
      </h1>
      <Card title="基本信息">
        <Field label="安全域编号" value={domain.domainCode} />
        <Field label="状态" value={<StatusBadge status={domain.statusText} />} />
        <Field label="费用承担方" value={domain.payerText} />
        <Field label="创建者" value={domain.creatorDisplayName || domain.creatorUserId} />
        <Field label="创建时间" value={domain.createdAtText} />
        <Field label="描述" value={domain.remarks || "-"} />
        <Field label="公钥" value={<code style={{ fontSize: "var(--font-small)" }}>{domain.domainPubKey}</code>} />
      </Card>

      <Card title={`可见用户（${domain.visibleUsers.length}）`}>
        <DataTable
          rows={domain.visibleUsers}
          empty="暂无可见用户"
          columns={[
            { key: "name", title: "用户名", render: (u) => u.authUserName },
            { key: "display", title: "显示名", render: (u) => u.displayName },
            { key: "id", title: "认证用户ID", render: (u) => u.authUserId },
          ]}
        />
      </Card>

      <Card title={`关联实例（${instances.length}）`}>
        <DataTable<InstanceInfo>
          rows={instances}
          empty="暂无实例"
          columns={[
            { key: "name", title: "名称", render: (i) => i.instanceName },
            { key: "code", title: "编号", render: (i) => i.instanceCode },
            { key: "status", title: "状态", render: (i) => <StatusBadge status={i.statusText} /> },
            { key: "disk", title: "磁盘分区", render: (i) => i.diskPartition || "-" },
          ]}
        />
      </Card>
    </>
  );
}
