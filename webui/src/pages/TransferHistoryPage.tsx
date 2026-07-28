import { useState } from "react";

interface TransferRecord {
  id: string;
  fileName: string;
  direction: "发送" | "接收";
  transferUser: string;
  targetInstance: string;
  batchNo: string;
  transferTime: string;
  fileSize: number;
  status: "已完成" | "传输失败" | "已终止" | "对方拒绝";
}

const MOCK_RECORDS: TransferRecord[] = [
  { id: "1", fileName: "文件A.crypt", direction: "发送", transferUser: "腾讯科技", targetInstance: "公共数据集共享", batchNo: "BATCH-20250507-001", transferTime: "2025-5-7 14:38", fileSize: 100, status: "已完成" },
  { id: "2", fileName: "文件B.crypt", direction: "发送", transferUser: "腾讯科技", targetInstance: "公共数据集共享", batchNo: "BATCH-20250507-001", transferTime: "2025-5-7 14:38", fileSize: 200, status: "已完成" },
  { id: "3", fileName: "data.crypt", direction: "接收", transferUser: "XX公司", targetInstance: "公共数据集共享", batchNo: "BATCH-20250508-002", transferTime: "2025-5-8 10:20", fileSize: 150, status: "已完成" },
  { id: "4", fileName: "file1.crypt", direction: "发送", transferUser: "阿里巴巴", targetInstance: "用户行为分析实例", batchNo: "BATCH-20250509-003", transferTime: "2025-5-9 16:45", fileSize: 80, status: "传输失败" },
  { id: "5", fileName: "file2.crypt", direction: "发送", transferUser: "阿里巴巴", targetInstance: "用户行为分析实例", batchNo: "BATCH-20250509-003", transferTime: "2025-5-9 16:45", fileSize: 120, status: "传输失败" },
  { id: "6", fileName: "report.crypt", direction: "接收", transferUser: "YY公司", targetInstance: "金融数据分析实例", batchNo: "BATCH-20250510-004", transferTime: "2025-5-10 09:15", fileSize: 50, status: "对方拒绝" },
  { id: "7", fileName: "archive.crypt", direction: "发送", transferUser: "百度科技", targetInstance: "医疗数据共享平台", batchNo: "BATCH-20250511-005", transferTime: "2025-5-11 11:30", fileSize: 300, status: "已终止" },
];

const STATUS_COLORS: Record<string, { bg: string; color: string; border: string }> = {
  "已完成": { bg: "#f6ffed", color: "#00c950", border: "#b7eb8f" },
  "传输失败": { bg: "#fff2f0", color: "#ff4d4f", border: "#ffccc7" },
  "已终止": { bg: "#fffbe6", color: "#faad14", border: "#ffe58f" },
  "对方拒绝": { bg: "#fff2f0", color: "#ff4d4f", border: "#ffccc7" },
};

const DIRECTION_COLORS: Record<string, string> = {
  "发送": "var(--color-primary)",
  "接收": "#00c950",
};

export default function TransferHistoryPage() {
  const [records] = useState(MOCK_RECORDS);
  const [filters, setFilters] = useState({
    status: "",
    instance: "",
    batchNo: "",
    dateRange: { start: "", end: "" },
  });

  const instances = [...new Set(records.map(r => r.targetInstance))];
  const batches = [...new Set(records.map(r => r.batchNo))];

  const filteredRecords = records.filter(r => {
    if (filters.status && r.status !== filters.status) return false;
    if (filters.instance && r.targetInstance !== filters.instance) return false;
    if (filters.batchNo && r.batchNo !== filters.batchNo) return false;
    if (filters.dateRange.start && r.transferTime < filters.dateRange.start) return false;
    if (filters.dateRange.end && r.transferTime > filters.dateRange.end) return false;
    return true;
  });

  const groupedRecords = filteredRecords.reduce((acc, record) => {
    if (!acc[record.batchNo]) {
      acc[record.batchNo] = [];
    }
    acc[record.batchNo].push(record);
    return acc;
  }, {} as Record<string, TransferRecord[]>);

  return (
    <div style={{ display: "flex", flexDirection: "column", minHeight: "calc(100vh - 64px)" }}>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          历史传输记录
        </h1>
      </header>

      <div style={{
        background: "#FFFFFF",
        borderRadius: 8,
        border: "1px solid var(--border)",
        padding: 20,
        marginBottom: 24,
        display: "flex",
        flexWrap: "wrap",
        gap: 16,
        alignItems: "center",
      }}>
        <div style={{ display: "flex", alignItems: "center", gap: 8 }}>
          <span style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", whiteSpace: "nowrap" }}>状态：</span>
          <select
            value={filters.status}
            onChange={(e) => setFilters(prev => ({ ...prev, status: e.target.value }))}
            style={{
              height: 36,
              padding: "0 12px",
              borderRadius: 4,
              border: "1px solid var(--border)",
              fontSize: "var(--font-body)",
              backgroundColor: "#FFFFFF",
            }}
          >
            <option value="">全部</option>
            <option value="已完成">已完成</option>
            <option value="传输失败">传输失败</option>
            <option value="已终止">已终止</option>
            <option value="对方拒绝">对方拒绝</option>
          </select>
        </div>

        <div style={{ display: "flex", alignItems: "center", gap: 8 }}>
          <span style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", whiteSpace: "nowrap" }}>目标实例：</span>
          <select
            value={filters.instance}
            onChange={(e) => setFilters(prev => ({ ...prev, instance: e.target.value }))}
            style={{
              height: 36,
              padding: "0 12px",
              borderRadius: 4,
              border: "1px solid var(--border)",
              fontSize: "var(--font-body)",
              backgroundColor: "#FFFFFF",
            }}
          >
            <option value="">全部</option>
            {instances.map(instance => (
              <option key={instance} value={instance}>{instance}</option>
            ))}
          </select>
        </div>

        <div style={{ display: "flex", alignItems: "center", gap: 8 }}>
          <span style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", whiteSpace: "nowrap" }}>传输批次：</span>
          <select
            value={filters.batchNo}
            onChange={(e) => setFilters(prev => ({ ...prev, batchNo: e.target.value }))}
            style={{
              height: 36,
              padding: "0 12px",
              borderRadius: 4,
              border: "1px solid var(--border)",
              fontSize: "var(--font-body)",
              backgroundColor: "#FFFFFF",
            }}
          >
            <option value="">全部</option>
            {batches.map(batch => (
              <option key={batch} value={batch}>{batch}</option>
            ))}
          </select>
        </div>

        <div style={{ display: "flex", alignItems: "center", gap: 8 }}>
          <span style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", whiteSpace: "nowrap" }}>时间范围：</span>
          <input
            type="text"
            value={filters.dateRange.start}
            onChange={(e) => setFilters(prev => ({ ...prev, dateRange: { ...prev.dateRange, start: e.target.value } }))}
            placeholder="开始时间"
            style={{
              height: 36,
              padding: "0 12px",
              borderRadius: 4,
              border: "1px solid var(--border)",
              fontSize: "var(--font-body)",
              width: 150,
            }}
          />
          <span style={{ color: "var(--text-caption)" }}>-</span>
          <input
            type="text"
            value={filters.dateRange.end}
            onChange={(e) => setFilters(prev => ({ ...prev, dateRange: { ...prev.dateRange, end: e.target.value } }))}
            placeholder="结束时间"
            style={{
              height: 36,
              padding: "0 12px",
              borderRadius: 4,
              border: "1px solid var(--border)",
              fontSize: "var(--font-body)",
              width: 150,
            }}
          />
        </div>

        <button
          onClick={() => setFilters({ status: "", instance: "", batchNo: "", dateRange: { start: "", end: "" } })}
          style={{
            height: 36,
            padding: "0 16px",
            borderRadius: 4,
            background: "#FFFFFF",
            color: "var(--text-label)",
            border: "1px solid var(--border)",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            marginLeft: "auto",
          }}
        >
          重置
        </button>
      </div>

      <div style={{ display: "flex", flexDirection: "column", gap: 16 }}>
        {Object.entries(groupedRecords).map(([batchNo, batchRecords]) => (
          <div key={batchNo} style={{
            background: "#FFFFFF",
            borderRadius: 8,
            border: "1px solid var(--border)",
            overflow: "hidden",
          }}>
            <div style={{
              padding: "12px 16px",
              background: "#fafafa",
              borderBottom: "1px solid var(--border)",
              display: "flex",
              alignItems: "center",
              gap: 12,
            }}>
              <span style={{ fontSize: "var(--font-body)", color: "var(--text-caption)" }}>传输批次：</span>
              <span style={{ fontSize: "var(--font-body)", color: "var(--color-primary)", fontWeight: 500 }}>{batchNo}</span>
              <span style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>
                共 {batchRecords.length} 个文件
              </span>
            </div>

            <div style={{ overflowX: "auto" }}>
              <table style={{ width: "100%", borderCollapse: "collapse" }}>
                <thead>
                  <tr style={{ background: "#fafafa" }}>
                    <th style={{ padding: "12px 16px", textAlign: "left", fontSize: "var(--font-caption)", color: "var(--text-caption)", fontWeight: 500, whiteSpace: "nowrap" }}>文件名称</th>
                    <th style={{ padding: "12px 16px", textAlign: "left", fontSize: "var(--font-caption)", color: "var(--text-caption)", fontWeight: 500, whiteSpace: "nowrap" }}>传输方向</th>
                    <th style={{ padding: "12px 16px", textAlign: "left", fontSize: "var(--font-caption)", color: "var(--text-caption)", fontWeight: 500, whiteSpace: "nowrap" }}>传输用户</th>
                    <th style={{ padding: "12px 16px", textAlign: "left", fontSize: "var(--font-caption)", color: "var(--text-caption)", fontWeight: 500, whiteSpace: "nowrap" }}>目标实例</th>
                    <th style={{ padding: "12px 16px", textAlign: "left", fontSize: "var(--font-caption)", color: "var(--text-caption)", fontWeight: 500, whiteSpace: "nowrap" }}>传输时间</th>
                    <th style={{ padding: "12px 16px", textAlign: "left", fontSize: "var(--font-caption)", color: "var(--text-caption)", fontWeight: 500, whiteSpace: "nowrap" }}>文件大小</th>
                    <th style={{ padding: "12px 16px", textAlign: "left", fontSize: "var(--font-caption)", color: "var(--text-caption)", fontWeight: 500, whiteSpace: "nowrap" }}>传输状态</th>
                  </tr>
                </thead>
                <tbody>
                  {batchRecords.map((record) => (
                    <tr key={record.id} style={{ borderBottom: "1px solid var(--border)" }}>
                      <td style={{ padding: "12px 16px", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{record.fileName}</td>
                      <td style={{ padding: "12px 16px" }}>
                        <span style={{
                          fontSize: "var(--font-caption)",
                          color: DIRECTION_COLORS[record.direction],
                          padding: "2px 8px",
                          background: record.direction === "发送" ? "#E8F0FE" : "#f6ffed",
                          borderRadius: 4,
                        }}>
                          {record.direction}
                        </span>
                      </td>
                      <td style={{ padding: "12px 16px", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{record.transferUser}</td>
                      <td style={{ padding: "12px 16px", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{record.targetInstance}</td>
                      <td style={{ padding: "12px 16px", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{record.transferTime}</td>
                      <td style={{ padding: "12px 16px", fontSize: "var(--font-body)", color: "var(--text-label)" }}>{record.fileSize}MB</td>
                      <td style={{ padding: "12px 16px" }}>
                        <span style={{
                          fontSize: "var(--font-caption)",
                          color: STATUS_COLORS[record.status].color,
                          padding: "2px 8px",
                          background: STATUS_COLORS[record.status].bg,
                          border: `1px solid ${STATUS_COLORS[record.status].border}`,
                          borderRadius: 4,
                        }}>
                          {record.status}
                        </span>
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </div>
        ))}

        {Object.keys(groupedRecords).length === 0 && (
          <div style={{
            background: "#FFFFFF",
            borderRadius: 8,
            border: "1px solid var(--border)",
            padding: "48px 24px",
            textAlign: "center",
          }}>
            <svg width="48" height="48" viewBox="0 0 24 24" fill="none" stroke="#999999" strokeWidth="1.5" strokeLinecap="round" strokeLinejoin="round" style={{ marginBottom: 12 }}>
              <polyline points="1 4 1 10 7 10" />
              <path d="M3.51 15a9 9 0 1 0 2.13-9.36L1 10" />
            </svg>
            <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)" }}>
              暂无历史传输记录
            </div>
          </div>
        )}
      </div>
    </div>
  );
}