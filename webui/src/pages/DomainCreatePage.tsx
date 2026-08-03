import { useState } from "react";
import { useNavigate } from "react-router-dom";
import { domainApi, userApi } from "../api/client";
import { errorText } from "../api/useAsyncAction";
import { Toast } from "../components/ui";
import { AddVisibleUserModal } from "../components/AddVisibleUserModal";

export default function DomainCreatePage({ onDomainCreated }: { onDomainCreated?: () => void }) {
  const navigate = useNavigate();
  const [domainName, setDomainName] = useState("");
  const [payer, setPayer] = useState("使用者");
  const [visibleUsers, setVisibleUsers] = useState<{ id: string; account: string; name: string }[]>([]);
  const [description, setDescription] = useState("");
  const [showUserModal, setShowUserModal] = useState(false);
  const [submitting, setSubmitting] = useState(false);
  const [submitError, setSubmitError] = useState("");

  const isDisabled = !domainName.trim() || submitting;

  const handleSubmit = async () => {
    if (isDisabled) return;
    setSubmitting(true);
    setSubmitError("");
    try {
      // payType：2 = 使用者，1 = 创建者（与 dv domain create --payer 同源，见
      // src/cli/commands/domain/create_command.cpp 与 bridge::PayerText）。
      const result = await domainApi.create({
        name: domainName.trim(),
        payType: payer === "使用者" ? 2 : 1,
        remarks: description.trim() || undefined,
        users: visibleUsers.map((u) => u.account),
      });
      // 让外壳重新拉取，而不是把一个前端合成的对象塞进列表：创建者、公钥、
      // 创建时间等字段都由后端生成，本地拼出来的必然与真实记录不一致。
      onDomainCreated?.();
      navigate(`/domains/${result.domainCode}`);
    } catch (e) {
      setSubmitError(errorText(e));
    } finally {
      setSubmitting(false);
    }
  };

  const handleRemoveUser = (id: string) => {
    setVisibleUsers(visibleUsers.filter(user => user.id !== id));
  };

  const handleAddUser = async (account: string) => {
    // 账号是否存在必须现场经 Casdoor 核实（同安全域详情页"添加"按钮 /
    // domainApi.addUser 走的 ResolveVisibleUser 校验路径），不能在前端臆造格式
    // 规则——之前那条"长度 > 15 即不存在"的规则就是假的，也不能把校验推迟到
    // 最终创建时才做，否则这个弹窗看起来"随便输入都能添加成功"。失败时直接
    // throw，AddVisibleUserModal 会原样展示后端报错并保持弹窗打开。
    const resolved = await userApi.resolve(account);
    setVisibleUsers([...visibleUsers, {
      id: `${account}-${visibleUsers.length}`,
      account: resolved.account || account,
      name: resolved.displayName || resolved.authUserName || account,
    }]);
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
            {submitting ? "创建中…" : "创建安全域"}
          </button>
        </div>
      </div>

      <Toast message={submitError} onClose={() => setSubmitError("")} />

      <AddVisibleUserModal
        open={showUserModal}
        existingAccounts={visibleUsers.map((u) => u.account)}
        onAdd={handleAddUser}
        onClose={() => setShowUserModal(false)}
      />
    </div>
  );
}