import { useEffect, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";

import { ApiError, domainApi, type DomainInfo, type InstanceInfo } from "../api/client";
import { Card, ErrorNotice } from "../components/ui";

const LABEL_STYLE = {
  fontSize: "var(--font-body)",
  color: "var(--text-caption)",
  width: 120,
  textAlign: "right" as const,
  whiteSpace: "nowrap" as const,
  marginRight: 20,
};

export default function InstanceCreatePage({ domains, onSubmit }: { domains: DomainInfo[], onSubmit?: (instance: InstanceInfo) => void }) {
  const { code = "" } = useParams();
  const navigate = useNavigate();
  const [domain, setDomain] = useState<DomainInfo | null>(null);
  const [error, setError] = useState("");
  const [diskPartition, setDiskPartition] = useState("");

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
    <div style={{ display: "flex", flexDirection: "column", minHeight: "calc(100vh - 64px)" }}>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          实例化安全域
        </h1>
      </header>

      <div style={{ flex: 1 }}>
        <Card>
          <div style={{ display: "flex", flexDirection: "column", gap: 16, padding: "0 80px" }}>
            <div style={{ display: "flex", alignItems: "center" }}>
              <span style={LABEL_STYLE}>安全域：</span>
              <span style={{ fontSize: "var(--font-body)", color: "var(--text-label)", fontWeight: 500 }}>
                {domain.domainName}
              </span>
            </div>

            <div style={{ display: "flex", alignItems: "center" }}>
              <span style={LABEL_STYLE}>
                <span style={{ color: "#fb2c36", marginRight: 2 }}>*</span>实例磁盘分区：
              </span>
              <div style={{ display: "flex", flex: 1, maxWidth: 400 }}>
                <input
                  type="text"
                  value={diskPartition}
                  onChange={(e) => setDiskPartition(e.target.value)}
                  placeholder="请选择磁盘分区"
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
                <button
                  onClick={() => {}}
                  style={{
                    height: 36,
                    padding: "0 16px",
                    borderRadius: "var(--radius-button)",
                    background: "var(--color-primary)",
                    color: "var(--color-primary-text)",
                    border: "none",
                    cursor: "pointer",
                    fontSize: "var(--font-body)",
                    fontWeight: 500,
                    marginLeft: -4,
                    borderTopLeftRadius: 0,
                    borderBottomLeftRadius: 0,
                  }}
                >
                  选择磁盘
                </button>
              </div>
            </div>

            <div style={{ display: "flex", alignItems: "center" }}>
              <span style={LABEL_STYLE}>进程白名单：</span>
              <button
                onClick={() => {}}
                style={{
                  height: 36,
                  padding: "0 16px",
                  borderRadius: "var(--radius-button)",
                  background: "transparent",
                  color: "var(--text-label)",
                  border: "1px solid var(--border-field)",
                  cursor: "pointer",
                  fontSize: "var(--font-body)",
                }}
              >
                添加进程
              </button>
            </div>

            <div style={{
              padding: "12px 16px",
              background: "#EFF6FF",
              borderRadius: "var(--radius-button)",
              fontSize: "var(--font-body)",
              color: "#45556C",
              lineHeight: 1.6,
              marginLeft: 140,
              border: "0.65px solid var(--color-primary)",
            }}>
              仅有已添加的程序可进入，开始探索加密盘并进行读写操作，若进加入文件各不生效的情形。
            </div>
          </div>
        </Card>
      </div>

      <div style={{ display: "flex", justifyContent: "center", marginTop: 32 }}>
        <button
          disabled={!diskPartition.trim()}
          onClick={() => {
            const newInstance: InstanceInfo = {
              instanceCode: `instance-${Date.now()}`,
              domainCode: domain.domainCode,
              instanceName: `${domain.domainName}实例`,
              volumnSize: 100,
              diskPartition,
              creatorUserId: "",
              instanceStatus: 2,
              statusText: "待审核",
              domainId: 0,
              createdAtText: new Date().toLocaleString("zh-CN"),
            };
            onSubmit?.(newInstance);
            navigate(`/instances/${newInstance.instanceCode}`);
          }}
          style={{
            height: 36,
            padding: "0 32px",
            borderRadius: "var(--radius-button)",
            background: diskPartition.trim() ? "var(--color-primary)" : "#CAD5E2",
            color: diskPartition.trim() ? "var(--color-primary-text)" : "#FFFFFF",
            border: "none",
            cursor: diskPartition.trim() ? "pointer" : "not-allowed",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            transition: "background-color 0.2s, cursor 0.2s",
          }}
        >
          提交申请
        </button>
      </div>
    </div>
  );
}
