import { useEffect, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";

import { ApiError, domainApi, type DomainInfo } from "../api/client";
import { Card, ErrorNotice, StatusBadge } from "../components/ui";

export default function DomainDetailPage({ domains }: { domains: DomainInfo[] }) {
  const { code = "" } = useParams();
  const navigate = useNavigate();
  const [domain, setDomain] = useState<DomainInfo | null>(null);
  const [error, setError] = useState("");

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

  if (error) return <ErrorNotice message={error} />;
  if (!domain) return <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)" }}>加载中…</div>;

  return (
    <>
      <header style={{ display: "flex", alignItems: "center", justifyContent: "space-between", marginBottom: 32 }}>
        <div style={{ display: "flex", alignItems: "baseline", gap: 8 }}>
          <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
            {domain.domainName}
          </h1>
          <span style={{ fontSize: "var(--font-body)", color: "var(--text-caption)" }}>(可见方)</span>
        </div>
        <button
          onClick={() => navigate(`/domains/${code}/instances/create`)}
          style={{
            display: "flex",
            alignItems: "center",
            gap: 8,
            height: 36,
            padding: "0 16px",
            borderRadius: "var(--radius-button)",
            background: "var(--color-primary)",
            color: "var(--color-primary-text)",
            border: "none",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            fontWeight: 500,
          }}
        >
          <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
            <polygon points="5 3 19 12 5 21 5 3" />
          </svg>
          实例化此安全域
        </button>
      </header>

      <Card>
        <div style={{
          display: "grid",
          gridTemplateColumns: "1fr 1fr",
          gap: "16px 24px",
        }}>
          <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
            <span style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>名称</span>
            <span style={{ fontSize: "var(--font-body)", color: "var(--text-label)", fontWeight: 500 }}>
              {domain.domainName}
            </span>
          </div>
          <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
            <span style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>创建方</span>
            <span style={{ fontSize: "var(--font-body)", color: "var(--text-label)" }}>
              {domain.creatorDisplayName || domain.creatorUserId}
            </span>
          </div>
          <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
            <span style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>状态</span>
            <StatusBadge status={domain.statusText} />
          </div>
          <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
            <span style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>创建时间</span>
            <span style={{ fontSize: "var(--font-body)", color: "var(--text-label)" }}>
              {domain.createdAtText}
            </span>
          </div>
          <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
            <div style={{ display: "flex", alignItems: "center", gap: 4 }}>
              <span style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>实例费用支付方</span>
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
            </div>
            <span style={{ fontSize: "var(--font-body)", color: "var(--text-label)" }}>
              {domain.payerText}
            </span>
          </div>
        </div>

        <div style={{ marginTop: 20 }}>
          <div style={{ display: "flex", flexDirection: "column", gap: 8 }}>
            <span style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>描述</span>
            <div style={{
              padding: "12px 16px",
              background: "var(--bg-gray)",
              borderRadius: "var(--radius-button)",
              fontSize: "var(--font-body)",
              color: "var(--text-label)",
              lineHeight: 1.6,
            }}>
              {domain.remarks || "-"}
            </div>
          </div>
        </div>
      </Card>
    </>
  );
}
