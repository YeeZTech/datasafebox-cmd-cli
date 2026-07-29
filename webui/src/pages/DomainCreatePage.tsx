import { useState } from "react";
import { useNavigate } from "react-router-dom";
import type { DomainInfo } from "../api/client";

export default function DomainCreatePage({ onDomainCreated }: { onDomainCreated?: (domain: DomainInfo) => void }) {
  const navigate = useNavigate();
  const [domainName, setDomainName] = useState("");
  const [payer, setPayer] = useState("使用者");
  const [visibleUsers, setVisibleUsers] = useState<{ id: string; account: string; name: string }[]>([]);
  const [description, setDescription] = useState("");
  const [showUserModal, setShowUserModal] = useState(false);
  const [newAccount, setNewAccount] = useState("");
  const [showUserError, setShowUserError] = useState(false);

  const isDisabled = !domainName.trim();

  const handleSubmit = () => {
    if (!isDisabled) {
      const domainCode = "domain-" + Date.now().toString(36);
      const now = new Date();
      const createdAtText = `${now.getFullYear()}-${now.getMonth() + 1}-${now.getDate()} ${now.getHours()}:${String(now.getMinutes()).padStart(2, "0")}`;
      const newDomain: DomainInfo = {
        domainCode,
        domainName: domainName.trim(),
        remarks: description.trim() || "",
        payType: payer === "使用者" ? 1 : 2,
        payerText: payer,
        domainType: 1,
        domainStatus: 1,
        statusText: "运行中",
        syncStatus: 0,
        isArchived: false,
        creatorUserId: "user-001",
        creatorUserName: "admin",
        creatorDisplayName: "上海数据科技有限公司",
        visibleUsers: visibleUsers.map(u => ({
          account: u.account,
          authUserId: u.account,
          authUserName: u.name,
          displayName: u.name,
        })),
        createdAt: Date.now(),
        createdAtText,
        updatedAtText: createdAtText,
        domainPubKey: "-----BEGIN PUBLIC KEY-----...",
      };
      onDomainCreated?.(newDomain);
      navigate(`/domains/${domainCode}`);
    }
  };

  const handleRemoveUser = (id: string) => {
    setVisibleUsers(visibleUsers.filter(user => user.id !== id));
  };

  const handleAddUser = () => {
    const trimmed = newAccount.trim();
    if (!trimmed) return;
    // 账号字符大于 15 时显示错误提示
    if (trimmed.length > 15) {
      setShowUserError(true);
      return;
    }
    setVisibleUsers([...visibleUsers, {
      id: Date.now().toString(),
      account: trimmed,
      name: trimmed,
    }]);
    setNewAccount("");
    setShowUserModal(false);
    setShowUserError(false);
  };

  return (
    <div style={{
      margin: "-32px",
      minHeight: "calc(100vh - 64px)",
      background: "#FFFFFF",
      padding: "24px 32px",
      boxSizing: "border-box",
    }}>
      <h1 style={{ fontSize: "24px", fontWeight: "bold", color: "var(--text-heading)", margin: 0, marginBottom: 32 }}>
        创建安全域
      </h1>

      <div style={{
        maxWidth: 900,
        margin: "0 auto",
      }}>
        <div style={{
          display: "flex",
          flexDirection: "column",
          gap: 36,
        }}>
          <div style={{
            display: "flex",
            alignItems: "flex-start",
            gap: 24,
          }}>
            <label style={{
              width: 140,
              textAlign: "right",
              fontSize: "14px",
              color: "var(--text-label)",
              paddingTop: 8,
              flexShrink: 0,
            }}>
              <span style={{ color: "#ff4d4f" }}>*</span>安全域名称：
            </label>
            <div style={{ flex: 1 }}>
              <input
                type="text"
                value={domainName}
                onChange={(e) => setDomainName(e.target.value)}
                placeholder="请输入安全域名称"
                style={{
                  width: "100%",
                  height: 36,
                  padding: "0 12px",
                  borderRadius: 4,
                  border: "1px solid #e8e8e8",
                  background: "#FFFFFF",
                  fontSize: "14px",
                  color: "var(--text-label)",
                  outline: "none",
                  boxSizing: "border-box",
                }}
              />
            </div>
          </div>

          <div style={{
            display: "flex",
            alignItems: "flex-start",
            gap: 24,
          }}>
            <label style={{
              width: 140,
              textAlign: "right",
              fontSize: "14px",
              color: "var(--text-label)",
              paddingTop: 8,
              flexShrink: 0,
            }}>
              <span style={{ color: "#ff4d4f" }}>*</span>费用承担方：
              <span
                style={{
                  display: "inline-flex",
                  alignItems: "center",
                  justifyContent: "center",
                  width: 16,
                  height: 16,
                  borderRadius: "50%",
                  background: "var(--bg-gray)",
                  color: "var(--text-caption)",
                  fontSize: "12px",
                  marginLeft: 4,
                  cursor: "help",
                  position: "relative",
                }}
                title="安全域实例化后产生的费用由谁支付"
              >?</span>
            </label>
            <div style={{ flex: 1 }}>
              <div style={{ display: "flex", gap: 24, paddingTop: 4 }}>
                <label style={{
                  display: "flex",
                  alignItems: "center",
                  gap: 6,
                  cursor: "pointer",
                  fontSize: "14px",
                  color: "var(--text-label)",
                }}>
                  <input
                    type="radio"
                    name="payer"
                    value="创建者"
                    checked={payer === "创建者"}
                    onChange={(e) => setPayer(e.target.value)}
                    style={{
                      width: 16,
                      height: 16,
                      accentColor: "var(--color-primary)",
                    }}
                  />
                  创建者
                </label>
                <label style={{
                  display: "flex",
                  alignItems: "center",
                  gap: 6,
                  cursor: "pointer",
                  fontSize: "14px",
                  color: "var(--text-label)",
                }}>
                  <input
                    type="radio"
                    name="payer"
                    value="使用者"
                    checked={payer === "使用者"}
                    onChange={(e) => setPayer(e.target.value)}
                    style={{
                      width: 16,
                      height: 16,
                      accentColor: "var(--color-primary)",
                    }}
                  />
                  使用者
                </label>
              </div>
            </div>
          </div>

          <div style={{
            display: "flex",
            alignItems: "flex-start",
            gap: 24,
          }}>
            <label style={{
              width: 140,
              textAlign: "right",
              fontSize: "14px",
              color: "var(--text-label)",
              paddingTop: 8,
              flexShrink: 0,
            }}>
              安全域可见用户：
            </label>
            <div style={{ flex: 1 }}>
              <div style={{ border: "1px solid #e8e8e8", borderRadius: 4, overflow: "hidden" }}>
                <div style={{ display: "flex", background: "#f5f7fa", borderBottom: "1px solid #e8e8e8", minHeight: 40, alignItems: "center", padding: "0 16px" }}>
                  <div style={{ flex: 1, fontSize: "14px", color: "#666", fontWeight: 500, textAlign: "left" }}>账号</div>
                  <div style={{ flex: 1, fontSize: "14px", color: "#666", fontWeight: 500, textAlign: "center" }}>名称</div>
                  <div style={{ flex: 1, fontSize: "14px", color: "#666", fontWeight: 500, textAlign: "right" }}>操作</div>
                </div>
                {visibleUsers.length > 0 && (
                  visibleUsers.map((user) => (
                    <div key={user.id} style={{ display: "flex", alignItems: "center", minHeight: 40, borderBottom: "1px solid #f0f0f0", padding: "0 16px" }}>
                      <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)", textAlign: "left" }}>{user.account}</div>
                      <div style={{ flex: 1, fontSize: "14px", color: "var(--text-label)", textAlign: "center" }}>{user.name}</div>
                      <div style={{ flex: 1, fontSize: "14px", textAlign: "right" }}>
                        <button
                          onClick={() => handleRemoveUser(user.id)}
                          style={{
                            border: "none",
                            background: "none",
                            color: "#ff4d4f",
                            cursor: "pointer",
                            fontSize: "14px",
                            padding: 0,
                          }}
                        >移除</button>
                      </div>
                    </div>
                  ))
                )}
              </div>
              <button
                onClick={() => setShowUserModal(true)}
                style={{
                  width: "100%",
                  height: 36,
                  marginTop: 8,
                  padding: "0 12px",
                  borderRadius: 4,
                  border: "1px solid #e8e8e8",
                  background: "#FFFFFF",
                  fontSize: "14px",
                  color: "var(--text-label)",
                  cursor: "pointer",
                  transition: "border-color 120ms, background-color 120ms",
                }}
                onMouseEnter={(e) => {
                  e.currentTarget.style.borderColor = "var(--color-primary)";
                  e.currentTarget.style.backgroundColor = "#E8F0FE";
                }}
                onMouseLeave={(e) => {
                  e.currentTarget.style.borderColor = "#e8e8e8";
                  e.currentTarget.style.backgroundColor = "#FFFFFF";
                }}
                onMouseDown={(e) => {
                  e.currentTarget.style.backgroundColor = "#D0E0FA";
                }}
                onMouseUp={(e) => {
                  e.currentTarget.style.backgroundColor = "#FFFFFF";
                }}
              >
                添加可见用户
              </button>
            </div>
          </div>

          <div style={{
            display: "flex",
            alignItems: "flex-start",
            gap: 24,
          }}>
            <label style={{
              width: 140,
              textAlign: "right",
              fontSize: "14px",
              color: "var(--text-label)",
              paddingTop: 8,
              flexShrink: 0,
            }}>
              描述：
            </label>
            <div style={{ flex: 1 }}>
              <textarea
                value={description}
                onChange={(e) => setDescription(e.target.value)}
                placeholder="请输入安全域描述"
                maxLength={500}
                style={{
                  width: "100%",
                  height: 200,
                  padding: "8px 12px",
                  borderRadius: 4,
                  border: "1px solid #e8e8e8",
                  background: "#FFFFFF",
                  fontSize: "14px",
                  color: "var(--text-label)",
                  outline: "none",
                  resize: "none",
                  boxSizing: "border-box",
                }}
              />
              <div style={{
                textAlign: "right",
                fontSize: "12px",
                color: "var(--text-caption)",
                marginTop: 4,
              }}>
                {description.length}/500
              </div>
            </div>
          </div>
        </div>

        <div style={{
          display: "flex",
          justifyContent: "center",
          marginTop: 48,
          paddingTop: 24,
          borderTop: "1px solid #f0f0f0",
        }}>
          <button
            onClick={handleSubmit}
            disabled={isDisabled}
            style={{
              height: 36,
              padding: "0 48px",
              borderRadius: "var(--radius-button)",
              background: isDisabled ? "#f5f5f5" : "var(--color-primary)",
              color: isDisabled ? "#8c8c8c" : "var(--color-primary-text)",
              border: "none",
              cursor: isDisabled ? "not-allowed" : "pointer",
              fontSize: "var(--font-body)",
              fontWeight: 500,
              transition: "background-color 120ms",
            }}
            onMouseEnter={(e) => {
              if (!isDisabled) {
                e.currentTarget.style.backgroundColor = "#2A6A9A";
              }
            }}
            onMouseLeave={(e) => {
              if (!isDisabled) {
                e.currentTarget.style.backgroundColor = "var(--color-primary)";
              }
            }}
            onMouseDown={(e) => {
              if (!isDisabled) {
                e.currentTarget.style.backgroundColor = "#063367";
              }
            }}
            onMouseUp={(e) => {
              if (!isDisabled) {
                e.currentTarget.style.backgroundColor = "var(--color-primary)";
              }
            }}
          >
            创建安全域
          </button>
        </div>
      </div>

      {showUserModal && (
        <div style={{
          position: "fixed",
          inset: 0,
          background: "rgba(0, 0, 0, 0.5)",
          display: "flex",
          alignItems: "center",
          justifyContent: "center",
          zIndex: 1000,
        }}
          onClick={() => { setShowUserModal(false); setShowUserError(false); }}>
          <div onClick={(e) => e.stopPropagation()} style={{
            width: 550,
            background: "#FFFFFF",
            borderRadius: 8,
            padding: 32,
            boxShadow: "0 4px 20px rgba(0,0,0,0.15)",
          }}>
            {/* Header */}
            <div style={{
              display: "flex",
              alignItems: "center",
              justifyContent: "space-between",
              marginBottom: 24,
            }}>
              <h3 style={{ fontSize: "20px", fontWeight: "bold", color: "var(--text-heading)", margin: 0 }}>
                添加可见用户
              </h3>
              <button
                onClick={() => { setShowUserModal(false); setShowUserError(false); }}
                style={{
                  border: "none",
                  background: "none",
                  cursor: "pointer",
                  fontSize: "22px",
                  color: "#999",
                  padding: "0 4px",
                  lineHeight: 1,
                }}
              >×</button>
            </div>

            {/* Body */}
            <div style={{ marginBottom: 16 }}>
              <label style={{ display: "block", fontSize: "16px", color: "var(--text-label)", fontWeight: 500, marginBottom: 8 }}>典枢号：</label>
              <input
                type="text"
                value={newAccount}
                onChange={(e) => { setNewAccount(e.target.value); setShowUserError(false); }}
                placeholder="请输对方的典枢号以添加可见用户"
                style={{
                  width: "100%",
                  height: 40,
                  padding: "0 12px",
                  borderRadius: 4,
                  border: showUserError ? "1px solid #ff4d4f" : "1px solid var(--color-primary)",
                  background: "#FFFFFF",
                  fontSize: "14px",
                  color: "var(--text-label)",
                  outline: "none",
                  boxSizing: "border-box",
                }}
              />
              {/* 帮助链接 */}
              <div style={{ display: "flex", alignItems: "center", gap: 6, marginTop: 8 }}>
                <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="var(--color-primary)" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <circle cx="12" cy="12" r="10" />
                  <path d="M12 16v-4" />
                  <path d="M12 8h.01" />
                </svg>
                <a
                  href="#"
                  style={{ fontSize: "14px", color: "var(--color-primary)", textDecoration: "underline", cursor: "pointer" }}
                  onClick={(e) => e.preventDefault()}
                >
                  什么是典枢号？
                </a>
              </div>
              {/* 错误提示 */}
              {showUserError && (
                <div style={{
                  display: "flex",
                  alignItems: "center",
                  gap: 6,
                  marginTop: 8,
                }}>
                  <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="#ff4d4f" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                    <circle cx="12" cy="12" r="10" />
                    <line x1="12" y1="8" x2="12" y2="12" />
                    <line x1="12" y1="16" x2="12.01" y2="16" />
                  </svg>
                  <span style={{ fontSize: "14px", color: "#ff4d4f" }}>该账号不存在，请检查后重新输入</span>
                </div>
              )}
            </div>

            {/* Footer */}
            <div style={{ display: "flex", justifyContent: "flex-end", gap: 12, paddingTop: 8 }}>
              <button
                onClick={() => { setShowUserModal(false); setShowUserError(false); }}
                style={{
                  height: 36,
                  padding: "0 24px",
                  borderRadius: 4,
                  background: "#FFFFFF",
                  color: "var(--text-label)",
                  border: "1px solid #e8e8e8",
                  cursor: "pointer",
                  fontSize: "14px",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
                onMouseDown={(e) => { e.currentTarget.style.backgroundColor = "#D0E0FA"; }}
                onMouseUp={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
              >取消</button>

              {/* 添加按钮 */}
              <button
                onClick={handleAddUser}
                disabled={!newAccount.trim()}
                style={{
                  height: 36,
                  padding: "0 24px",
                  borderRadius: 4,
                  border: "none",
                  cursor: newAccount.trim() ? "pointer" : "not-allowed",
                  fontSize: "14px",
                  background: newAccount.trim() ? "var(--color-primary)" : "#a0aec0",
                  color: "#FFFFFF",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => {
                  if (newAccount.trim()) {
                    e.currentTarget.style.backgroundColor = "#2A6A9A";
                  }
                }}
                onMouseLeave={(e) => {
                  if (newAccount.trim()) {
                    e.currentTarget.style.backgroundColor = "var(--color-primary)";
                  }
                }}
                onMouseDown={(e) => {
                  if (newAccount.trim()) {
                    e.currentTarget.style.backgroundColor = "#063367";
                  }
                }}
                onMouseUp={(e) => {
                  if (newAccount.trim()) {
                    e.currentTarget.style.backgroundColor = "var(--color-primary)";
                  }
                }}
              >添加</button>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}