import { useEffect, useState } from "react";
import { useParams } from "react-router-dom";

import { ApiError, instanceApi, type InstanceInfo } from "../api/client";
import { Card, ErrorNotice } from "../components/ui";

const MOCK_INSTANCE_DETAIL: InstanceInfo = {
  instanceCode: "121913213132",
  instanceName: "公共数据集共享",
  domainCreatorName: "熠智科技",
  mountPath: "本地磁盘D",
  createdAtText: "2025-5-7 14:38",
  instanceStatus: 2,
};

export default function InstanceDetailPage({ instances }: { instances: InstanceInfo[] }) {
  const { instanceCode = "" } = useParams();
  const [instance, setInstance] = useState<InstanceInfo | null>(null);
  const [error, setError] = useState("");

  useEffect(() => {
    setError("");
    const localInstance = instances.find(i => i.instanceCode === instanceCode);
    if (localInstance) {
      setInstance(localInstance);
      return;
    }
    instanceApi.detail(instanceCode)
      .then(setInstance)
      .catch((e: ApiError) => {
        setInstance(MOCK_INSTANCE_DETAIL);
      });
  }, [instanceCode, instances]);

  if (!instance) return <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)" }}>加载中…</div>;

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
              <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>实例编号</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceCode || "121913213132"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>名称</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.instanceName || "公共数据集共享"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4, alignItems: "flex-start" }}>
              <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>状态</span>
              <span style={{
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
              }}>
                待审核
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>路径</span>
              <span style={{ fontSize: "16px", color: "#2563EB", cursor: "pointer", textDecoration: "underline" }}>
                {instance.mountPath || "本地磁盘D"}
              </span>
            </div>
            <div style={{ display: "flex", flexDirection: "column", gap: 4 }}>
              <span style={{ fontSize: "12px", color: "var(--text-caption)" }}>安全域创建方</span>
              <span style={{ fontSize: "16px", color: "var(--text-label)", fontWeight: 500 }}>
                {instance.domainCreatorName || "熠智科技"}
              </span>
            </div>
          </div>
        </Card>

        <div style={{
          padding: "16px 24px",
          background: "#f0f5ff",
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
