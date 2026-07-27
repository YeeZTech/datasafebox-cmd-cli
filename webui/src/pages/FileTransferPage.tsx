import { useState, useRef } from "react";
import { useNavigate } from "react-router-dom";

import type { InstanceInfo } from "../api/client";

const MOCK_INSTANCES: InstanceInfo[] = [
  {
    instanceCode: "instance-001",
    instanceName: "公共数据集共享",
    domainCode: "domain-001",
    instanceStatus: 1,
    statusText: "运行中",
    volumnSize: 250,
    diskPartition: "本地磁盘D",
    creatorUserId: "熠智科技",
    createdAtText: "2025-3-7 14:38",
    domainId: 1,
  },
  {
    instanceCode: "instance-002",
    instanceName: "用户行为分析实例",
    domainCode: "domain-002",
    instanceStatus: 1,
    statusText: "运行中",
    volumnSize: 500,
    diskPartition: "本地磁盘E",
    creatorUserId: "腾讯科技",
    createdAtText: "2025-4-15 10:20",
    domainId: 2,
  },
];

const MOCK_FILES = [
  { id: "1", name: "文件A.crypt", size: 100, encrypted: true, selected: true },
  { id: "2", name: "文件B.crypt", size: 200, encrypted: true, selected: true },
  { id: "3", name: "文件C.crypt", size: 50, encrypted: true, selected: false },
];

const MOCK_SEND_TASKS = [
  { id: "1", fileName: "文件A.crypt", targetInstance: "公共数据集共享", progress: 50, speed: "10MB/s", status: "transferring" },
  { id: "2", fileName: "文件B.crypt", targetInstance: "公共数据集共享", progress: 30, speed: "8MB/s", status: "transferring" },
  { id: "3", fileName: "文件A.crypt", targetInstance: "用户行为分析实例", progress: 0, speed: "", status: "waiting" },
];

const MOCK_RECEIVE_REQUESTS = [
  {
    id: "1",
    source: "XX公司",
    files: [{ name: "data.crypt", size: 100 }],
    targetInstance: "公共数据集共享",
    targetStatus: "运行中",
    storagePath: "~/安全柜/data/",
  },
  {
    id: "2",
    source: "YY公司",
    files: [{ name: "file1.crypt", size: 50 }, { name: "file2.crypt", size: 80 }],
    targetInstance: "用户行为分析实例",
    targetStatus: "运行中",
    storagePath: "~/安全柜/data/",
  },
];

const MOCK_RECEIVE_TASKS = [
  { id: "1", fileName: "data.crypt", targetInstance: "公共数据集共享", progress: 50, speed: "10MB/s", status: "transferring" },
  { id: "2", fileName: "file1.crypt", targetInstance: "用户行为分析实例", progress: 30, speed: "8MB/s", status: "transferring" },
  { id: "3", fileName: "file2.crypt", targetInstance: "用户行为分析实例", progress: 0, speed: "", status: "waiting" },
];

function FileSendTab() {
  const [files, setFiles] = useState(MOCK_FILES);
  const [selectedInstance, setSelectedInstance] = useState<InstanceInfo | null>(MOCK_INSTANCES[0]);
  const [showInstanceModal, setShowInstanceModal] = useState(false);
  const [tasks, setTasks] = useState(MOCK_SEND_TASKS);
  const fileInputRef = useRef<HTMLInputElement>(null);
  const dropZoneRef = useRef<HTMLDivElement>(null);

  const handleFileSelect = () => {
    fileInputRef.current?.click();
  };

  const handleFileChange = (e: React.ChangeEvent<HTMLInputElement>) => {
    const newFiles = Array.from(e.target.files || []).map((f, i) => ({
      id: `new-${i}`,
      name: f.name,
      size: Math.round(f.size / (1024 * 1024)),
      encrypted: f.name.endsWith(".crypt"),
      selected: true,
    }));
    setFiles(prev => [...prev, ...newFiles]);
  };

  const handleDragOver = (e: React.DragEvent) => {
    e.preventDefault();
  };

  const handleDrop = (e: React.DragEvent) => {
    e.preventDefault();
    const newFiles = Array.from(e.dataTransfer.files || []).map((f, i) => ({
      id: `drop-${i}`,
      name: f.name,
      size: Math.round(f.size / (1024 * 1024)),
      encrypted: f.name.endsWith(".crypt"),
      selected: true,
    }));
    setFiles(prev => [...prev, ...newFiles]);
  };

  const toggleFileSelect = (id: string) => {
    setFiles(prev => prev.map(f => f.id === id ? { ...f, selected: !f.selected } : f));
  };

  const handleInstanceSelect = (instance: InstanceInfo) => {
    setSelectedInstance(instance);
    setShowInstanceModal(false);
  };

  const handleSendRequest = () => {
    const selectedFiles = files.filter(f => f.selected);
    if (!selectedInstance || selectedFiles.length === 0) return;

    const newTasks = selectedFiles.map(f => ({
      id: `task-${Date.now()}-${f.id}`,
      fileName: f.name,
      targetInstance: selectedInstance.instanceName,
      progress: 0,
      speed: "",
      status: "waiting" as const,
    }));
    setTasks(prev => [...newTasks, ...prev]);
  };

  return (
    <div style={{ display: "flex", flexDirection: "column", gap: 24 }}>
      <div style={{
        border: "2px dashed #d9d9d9",
        borderRadius: 8,
        padding: "48px 24px",
        textAlign: "center",
        cursor: "pointer",
        transition: "border-color 0.2s",
      }}
        onClick={handleFileSelect}
        onDragOver={handleDragOver}
        onDrop={handleDrop}
        ref={dropZoneRef}
      >
        <svg width="48" height="48" viewBox="0 0 24 24" fill="none" stroke="#999999" strokeWidth="1.5" strokeLinecap="round" strokeLinejoin="round" style={{ marginBottom: 12 }}>
          <path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4" />
          <polyline points="7 10 12 15 17 10" />
          <line x1="12" y1="15" x2="12" y2="3" />
        </svg>
        <div style={{ fontSize: "var(--font-body)", color: "var(--text-label)" }}>
          拖拽加密文件到此处，或点击选择文件
        </div>
        <input
          ref={fileInputRef}
          type="file"
          multiple
          accept=".crypt"
          onChange={handleFileChange}
          style={{ display: "none" }}
        />
      </div>

      <div>
        <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", marginBottom: 8 }}>
          已选择文件列表：
        </div>
        <div style={{
          background: "#FFFFFF",
          borderRadius: 8,
          border: "1px solid var(--border)",
          overflow: "hidden",
        }}>
          {files.map((file) => (
            <div
              key={file.id}
              style={{
                display: "flex",
                alignItems: "center",
                padding: "12px 16px",
                borderBottom: "1px solid var(--border)",
                gap: 12,
              }}
            >
              <input
                type="checkbox"
                checked={file.selected}
                onChange={() => toggleFileSelect(file.id)}
                style={{ width: 16, height: 16 }}
              />
              <div style={{ flex: 1, fontSize: "var(--font-body)", color: "var(--text-label)" }}>
                {file.name}
              </div>
              <div style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)" }}>
                {file.size}MB
              </div>
              <div style={{
                fontSize: "var(--font-caption)",
                color: "#00c950",
                padding: "2px 8px",
                background: "#f6ffed",
                borderRadius: 4,
              }}>
                已加密
              </div>
            </div>
          ))}
        </div>
      </div>

      <button
        onClick={() => setShowInstanceModal(true)}
        style={{
          width: "fit-content",
          height: 36,
          padding: "0 20px",
          borderRadius: "var(--radius-button)",
          background: "var(--color-primary)",
          color: "var(--color-primary-text)",
          border: "none",
          cursor: "pointer",
          fontSize: "var(--font-body)",
          fontWeight: 500,
        }}
      >
        选择目标实例
      </button>

      {selectedInstance && (
        <div style={{
          background: "#FFFFFF",
          borderRadius: 8,
          border: "1px solid var(--border)",
          padding: 24,
        }}>
          <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", marginBottom: 12 }}>
            目标实例信息：
          </div>
          <div style={{ display: "flex", flexDirection: "column", gap: 8 }}>
            <div>
              <span style={{ color: "var(--text-caption)", marginRight: 12 }}>实例名称：</span>
              <span style={{ color: "var(--text-label)" }}>{selectedInstance.instanceName}</span>
            </div>
            <div>
              <span style={{ color: "var(--text-caption)", marginRight: 12 }}>使用方：</span>
              <span style={{ color: "var(--text-label)" }}>{selectedInstance.creatorUserId}</span>
            </div>
            <div>
              <span style={{ color: "var(--text-caption)", marginRight: 12 }}>状态：</span>
              <span style={{ color: "#00c950", display: "flex", alignItems: "center", gap: 4 }}>
                {selectedInstance.statusText}
                <svg width="14" height="14" viewBox="0 0 24 24" fill="#00c950" stroke="#00c950" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <polyline points="20 6 9 17 4 12" />
                </svg>
                在线
              </span>
            </div>
          </div>
        </div>
      )}

      <button
        onClick={handleSendRequest}
        style={{
          width: "fit-content",
          height: 36,
          padding: "0 20px",
          borderRadius: "var(--radius-button)",
          background: "var(--color-primary)",
          color: "var(--color-primary-text)",
          border: "none",
          cursor: "pointer",
          fontSize: "var(--font-body)",
          fontWeight: 500,
        }}
      >
        发送传输请求
      </button>

      <div>
        <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", marginBottom: 8 }}>
          传输任务列表：
        </div>
        <div style={{
          background: "#FFFFFF",
          borderRadius: 8,
          border: "1px solid var(--border)",
          overflow: "hidden",
        }}>
          {tasks.map((task) => (
            <div
              key={task.id}
              style={{
                padding: "16px",
                borderBottom: "1px solid var(--border)",
              }}
            >
              <div style={{
                fontSize: "var(--font-body)",
                color: "var(--text-label)",
                marginBottom: 8,
              }}>
                {task.fileName} → {task.targetInstance}
              </div>
              {task.status === "transferring" && (
                <>
                  <div style={{
                    height: 8,
                    background: "#f0f0f0",
                    borderRadius: 4,
                    overflow: "hidden",
                    marginBottom: 4,
                  }}>
                    <div
                      style={{
                        height: "100%",
                        background: "var(--color-primary)",
                        borderRadius: 4,
                        width: `${task.progress}%`,
                        transition: "width 0.5s",
                      }}
                    />
                  </div>
                  <div style={{
                    display: "flex",
                    justifyContent: "space-between",
                    fontSize: "var(--font-caption)",
                    color: "var(--text-caption)",
                  }}>
                    <span>{task.progress}%</span>
                    <span>{task.speed}</span>
                  </div>
                </>
              )}
              {task.status === "waiting" && (
                <div style={{ fontSize: "var(--font-caption)", color: "#f0b100" }}>
                  等待对方接收...
                </div>
              )}
            </div>
          ))}
        </div>
      </div>

      <button
        style={{
          width: "fit-content",
          height: 36,
          padding: "0 20px",
          borderRadius: "var(--radius-button)",
          background: "#FFFFFF",
          color: "var(--text-label)",
          border: "1px solid var(--border)",
          cursor: "pointer",
          fontSize: "var(--font-body)",
        }}
      >
        最小化
      </button>

      {showInstanceModal && (
        <div style={{
          position: "fixed",
          inset: 0,
          background: "rgba(0, 0, 0, 0.5)",
          display: "flex",
          alignItems: "center",
          justifyContent: "center",
          zIndex: 1000,
        }}>
          <div style={{
            width: 550,
            background: "#FFFFFF",
            borderRadius: 8,
            padding: 24,
            boxShadow: "0 4px 20px rgba(0, 0, 0, 0.15)",
          }}>
            <div style={{
              display: "flex",
              justifyContent: "space-between",
              alignItems: "center",
              marginBottom: 20,
            }}>
              <h3 style={{ fontSize: "18px", fontWeight: 600, margin: 0 }}>选择目标实例</h3>
              <button
                onClick={() => setShowInstanceModal(false)}
                style={{
                  border: "none",
                  background: "none",
                  cursor: "pointer",
                  fontSize: 20,
                  color: "#999999",
                }}
              >
                ×
              </button>
            </div>
            <div style={{ maxHeight: 300, overflowY: "auto" }}>
              {MOCK_INSTANCES.filter(i => i.statusText === "运行中").map((instance) => (
                <div
                  key={instance.instanceCode}
                  onClick={() => handleInstanceSelect(instance)}
                  style={{
                    padding: 16,
                    border: `1px solid ${selectedInstance?.instanceCode === instance.instanceCode ? "var(--color-primary)" : "var(--border)"}`,
                    borderRadius: 8,
                    marginBottom: 8,
                    cursor: "pointer",
                    background: selectedInstance?.instanceCode === instance.instanceCode ? "var(--color-secondary)" : "#FFFFFF",
                  }}
                >
                  <div style={{ fontSize: "var(--font-body)", color: "var(--text-label)", fontWeight: 500 }}>
                    {instance.instanceName}
                  </div>
                  <div style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)", marginTop: 4 }}>
                      {instance.creatorUserId}
                    </div>
                  <div style={{
                    display: "inline-block",
                    fontSize: "var(--font-caption)",
                    color: "#00c950",
                    padding: "2px 8px",
                    background: "#f6ffed",
                    borderRadius: 4,
                    marginTop: 8,
                  }}>
                    {instance.statusText}
                  </div>
                </div>
              ))}
            </div>
          </div>
        </div>
      )}
    </div>
  );
}

function FileReceiveTab() {
  const [requests, setRequests] = useState(MOCK_RECEIVE_REQUESTS);
  const [tasks, setTasks] = useState(MOCK_RECEIVE_TASKS);

  const handleAccept = (requestId: string, acceptAll = false) => {
    const request = requests.find(r => r.id === requestId);
    if (!request) return;

    const newTasks = request.files.map(f => ({
      id: `recv-${Date.now()}-${f.name}`,
      fileName: f.name,
      targetInstance: request.targetInstance,
      progress: 0,
      speed: "",
      status: "waiting" as const,
    }));
    setTasks(prev => [...newTasks, ...prev]);

    if (acceptAll) {
      setRequests(prev => prev.filter(r => r.id !== requestId));
    }
  };

  const handleReject = (requestId: string) => {
    setRequests(prev => prev.filter(r => r.id !== requestId));
  };

  return (
    <div style={{ display: "flex", flexDirection: "column", gap: 24 }}>
      <div>
        <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", marginBottom: 8 }}>
          待接收请求列表：
        </div>
        <div style={{ display: "flex", flexDirection: "column", gap: 12 }}>
          {requests.map((request) => (
            <div
              key={request.id}
              style={{
                background: "#FFFFFF",
                borderRadius: 8,
                border: "1px solid var(--border)",
                padding: 20,
              }}
            >
              <div style={{ fontSize: "var(--font-body)", color: "var(--text-label)", fontWeight: 500, marginBottom: 12 }}>
                请求{request.id}
                {request.files.length > 1 && <span style={{ color: "var(--text-caption)", fontWeight: 400 }}>（多文件）</span>}
              </div>
              <div style={{ display: "flex", flexDirection: "column", gap: 6, marginBottom: 16 }}>
                <div>
                  <span style={{ color: "var(--text-caption)", marginRight: 12 }}>来源：</span>
                  <span style={{ color: "var(--text-label)" }}>{request.source}</span>
                </div>
                <div>
                  <span style={{ color: "var(--text-caption)", marginRight: 12 }}>文件：</span>
                  <span style={{ color: "var(--text-label)" }}>
                    {request.files.map(f => `${f.name} (${f.size}MB)`).join(", ")}
                  </span>
                </div>
                <div>
                  <span style={{ color: "var(--text-caption)", marginRight: 12 }}>目标实例：</span>
                  <span style={{ color: "var(--text-label)" }}>{request.targetInstance}（{request.targetStatus}）</span>
                </div>
                <div>
                  <span style={{ color: "var(--text-caption)", marginRight: 12 }}>存储位置：</span>
                  <span style={{ color: "var(--text-label)" }}>{request.storagePath}</span>
                </div>
              </div>
              <div style={{ display: "flex", gap: 12, justifyContent: "flex-end" }}>
                {request.files.length > 1 ? (
                  <button
                    onClick={() => handleAccept(request.id, true)}
                    style={{
                      height: 32,
                      padding: "0 16px",
                      borderRadius: 4,
                      background: "var(--color-primary)",
                      color: "var(--color-primary-text)",
                      border: "none",
                      cursor: "pointer",
                      fontSize: "var(--font-body)",
                    }}
                  >
                    接收全部
                  </button>
                ) : (
                  <button
                    onClick={() => handleAccept(request.id)}
                    style={{
                      height: 32,
                      padding: "0 16px",
                      borderRadius: 4,
                      background: "var(--color-primary)",
                      color: "var(--color-primary-text)",
                      border: "none",
                      cursor: "pointer",
                      fontSize: "var(--font-body)",
                    }}
                  >
                    接收
                  </button>
                )}
                <button
                  onClick={() => handleReject(request.id)}
                  style={{
                    height: 32,
                    padding: "0 16px",
                    borderRadius: 4,
                    background: "#FFFFFF",
                    color: "var(--text-label)",
                    border: "1px solid var(--border)",
                    cursor: "pointer",
                    fontSize: "var(--font-body)",
                  }}
                >
                  拒绝
                </button>
              </div>
            </div>
          ))}
        </div>
      </div>

      <div>
        <div style={{ fontSize: "var(--font-body)", color: "var(--text-caption)", marginBottom: 8 }}>
          接收任务列表：
        </div>
        <div style={{
          background: "#FFFFFF",
          borderRadius: 8,
          border: "1px solid var(--border)",
          overflow: "hidden",
        }}>
          {tasks.map((task) => (
            <div
              key={task.id}
              style={{
                padding: "16px",
                borderBottom: "1px solid var(--border)",
              }}
            >
              <div style={{
                fontSize: "var(--font-body)",
                color: "var(--text-label)",
                marginBottom: 8,
              }}>
                {task.fileName} → {task.targetInstance}
              </div>
              {task.status === "transferring" && (
                <>
                  <div style={{
                    height: 8,
                    background: "#f0f0f0",
                    borderRadius: 4,
                    overflow: "hidden",
                    marginBottom: 4,
                  }}>
                    <div
                      style={{
                        height: "100%",
                        background: "var(--color-primary)",
                        borderRadius: 4,
                        width: `${task.progress}%`,
                        transition: "width 0.5s",
                      }}
                    />
                  </div>
                  <div style={{
                    display: "flex",
                    justifyContent: "space-between",
                    fontSize: "var(--font-caption)",
                    color: "var(--text-caption)",
                  }}>
                    <span>{task.progress}%</span>
                    <span>{task.speed}</span>
                  </div>
                </>
              )}
              {task.status === "waiting" && (
                <div style={{ fontSize: "var(--font-caption)", color: "#f0b100" }}>
                  等待开始...
                </div>
              )}
            </div>
          ))}
        </div>
      </div>

      <button
        style={{
          width: "fit-content",
          height: 36,
          padding: "0 20px",
          borderRadius: "var(--radius-button)",
          background: "#FFFFFF",
          color: "var(--text-label)",
          border: "1px solid var(--border)",
          cursor: "pointer",
          fontSize: "var(--font-body)",
        }}
      >
        最小化
      </button>
    </div>
  );
}

export default function FileTransferPage() {
  const navigate = useNavigate();
  const [activeTab, setActiveTab] = useState("send");

  return (
    <div style={{ display: "flex", flexDirection: "column", minHeight: "calc(100vh - 64px)" }}>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          文件传输
        </h1>
      </header>

      <div style={{ display: "flex", gap: 4, marginBottom: 24, borderBottom: "1px solid var(--border)" }}>
        <button
          onClick={() => setActiveTab("send")}
          style={{
            padding: "12px 24px",
            background: activeTab === "send" ? "#FFFFFF" : "transparent",
            border: "none",
            borderBottom: activeTab === "send" ? "2px solid var(--color-primary)" : "none",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            fontWeight: activeTab === "send" ? 600 : 400,
            color: activeTab === "send" ? "var(--color-primary)" : "var(--text-caption)",
          }}
        >
          文件发送
        </button>
        <button
          onClick={() => setActiveTab("receive")}
          style={{
            padding: "12px 24px",
            background: activeTab === "receive" ? "#FFFFFF" : "transparent",
            border: "none",
            borderBottom: activeTab === "receive" ? "2px solid var(--color-primary)" : "none",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            fontWeight: activeTab === "receive" ? 600 : 400,
            color: activeTab === "receive" ? "var(--color-primary)" : "var(--text-caption)",
          }}
        >
          文件接收
        </button>
      </div>

      {activeTab === "send" ? <FileSendTab /> : <FileReceiveTab />}

      <div style={{ marginTop: "auto", paddingTop: 24, borderTop: "1px solid var(--border)" }}>
        <button
          onClick={() => navigate("/transfer-history")}
          style={{
            width: "100%",
            height: 40,
            borderRadius: "var(--radius-button)",
            background: "#FFFFFF",
            color: "var(--color-primary)",
            border: "1px solid var(--color-primary)",
            cursor: "pointer",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            display: "flex",
            alignItems: "center",
            justifyContent: "center",
            gap: 8,
          }}
        >
          <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
            <polyline points="1 4 1 10 7 10" />
            <path d="M3.51 15a9 9 0 1 0 2.13-9.36L1 10" />
          </svg>
          查看历史传输记录
        </button>
      </div>
    </div>
  );
}