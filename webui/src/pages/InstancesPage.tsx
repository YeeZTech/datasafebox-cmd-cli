import { useEffect, useState } from "react";

import { ApiError, instanceApi, type InstanceInfo } from "../api/client";
import { MOCK_INSTANCES } from "../api/mockData";
import { usePreviewMode } from "../state/previewMode";
import { Button, Card, DataTable, ErrorNotice, StatusBadge } from "../components/ui";

export default function InstancesPage() {
  const [preview] = usePreviewMode();
  const [instances, setInstances] = useState<InstanceInfo[]>([]);
  const [error, setError] = useState("");
  const [notice, setNotice] = useState("");

  function reload() {
    if (preview) {
      setInstances(MOCK_INSTANCES);
      setError("");
      return;
    }
    instanceApi.list()
      .then((r) => setInstances(r.instances))
      .catch((e: ApiError) => setError(e.message));
  }
  useEffect(reload, [preview]);

  async function start(code: string) {
    setError(""); setNotice("");
    if (preview) {
      setInstances((prev) => prev.map((i) => i.instanceCode === code
        ? { ...i, instanceStatus: 1, statusText: "运行中" } : i));
      setNotice(`实例 ${code} 已启动`);
      return;
    }
    try {
      await instanceApi.start(code);
      setNotice(`实例 ${code} 已启动`);
      reload();
    } catch (e) {
      setError(e instanceof ApiError ? e.message : String(e));
    }
  }

  return (
    <>
      <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)" }}>安全域实例</h1>
      {error && <ErrorNotice message={error} />}
      {notice && <div style={{ marginBottom: 16, color: "#008236" }}>{notice}</div>}
      <Card title={`共 ${instances.length} 个`}>
        <DataTable<InstanceInfo>
          rows={instances}
          empty="暂无实例"
          columns={[
            { key: "name", title: "名称", render: (i) => i.instanceName },
            { key: "code", title: "编号", render: (i) => i.instanceCode },
            { key: "domain", title: "所属安全域", render: (i) => i.domainCode },
            { key: "status", title: "状态", render: (i) => <StatusBadge status={i.statusText} /> },
            { key: "disk", title: "磁盘分区", render: (i) => i.diskPartition || "-" },
            { key: "act", title: "操作", render: (i) => (
              // 仅"已授权"可启动，与 dv instance start 的前置条件一致。
              <Button
                disabled={i.statusText !== "已授权"}
                onClick={() => start(i.instanceCode)}
              >启动</Button>
            ) },
          ]}
        />
      </Card>
    </>
  );
}
