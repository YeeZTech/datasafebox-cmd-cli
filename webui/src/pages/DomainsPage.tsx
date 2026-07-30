import { useEffect, useState } from "react";
import { Link } from "react-router-dom";

import { ApiError, domainApi, type DomainInfo } from "../api/client";
import { MOCK_DOMAINS } from "../api/mockData";
import { usePreviewMode } from "../state/previewMode";
import { Card, DataTable, ErrorNotice, StatusBadge } from "../components/ui";
import logoSvg from "../assets/数据安全柜icon.png";

export default function DomainsPage() {
  const [preview] = usePreviewMode();
  const [domains, setDomains] = useState<DomainInfo[]>([]);
  const [error, setError] = useState("");
  const [archived, setArchived] = useState(false);

  useEffect(() => {
    if (preview) {
      setDomains(MOCK_DOMAINS.filter((d) => d.isArchived === archived));
      setError("");
      return;
    }
    domainApi.list(archived)
      .then((r) => setDomains(r.domains))
      .catch((e: ApiError) => setError(e.message));
  }, [archived, preview]);

  if (domains.length === 0) {
    return (
      <div style={{ height: "100%", display: "flex", flexDirection: "column", alignItems: "center", justifyContent: "center" }}>
        <img src={logoSvg} alt="数据安全柜" style={{ width: 100, height: 100, marginBottom: 16 }} />
        <div style={{ fontSize: "24px", fontWeight: "bold", color: "var(--color-primary)" }}>
          数据安全柜
        </div>
      </div>
    );
  }

  return (
    <>
      <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)" }}>安全域</h1>
      {error && <ErrorNotice message={error} />}
      <Card
        title={`共 ${domains.length} 个`}
        actions={
          <label style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>
            <input type="checkbox" checked={archived}
                   onChange={(e) => setArchived(e.target.checked)} /> 显示归档
          </label>
        }
      >
        <DataTable<DomainInfo>
          rows={domains}
          empty="暂无安全域"
          columns={[
            { key: "name", title: "名称",
              render: (d) => <Link to={`/domains/${d.domainCode}`}>{d.domainName}</Link> },
            { key: "code", title: "编号", render: (d) => d.domainCode },
            { key: "status", title: "状态", render: (d) => <StatusBadge status={d.statusText} /> },
            { key: "payer", title: "费用承担方", render: (d) => d.payerText },
            { key: "created", title: "创建时间", render: (d) => d.createdAtText },
          ]}
        />
      </Card>
    </>
  );
}
