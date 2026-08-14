import { useState } from "react";
import { useNavigate } from "react-router-dom";
import { domainApi, userApi, type SessionInfo } from "../api/client";
import { errorText } from "../api/useAsyncAction";
import { Toast } from "../components/ui";
import { AddVisibleUserModal } from "../components/AddVisibleUserModal";

/** 名称校验规则与错误文案取自 Qt 端 SecurityDomainForm.qml 的 domainNameError。 */
function domainNameError(trimmed: string): string {
  if (trimmed.length === 0) return "";
  if (trimmed.length < 2 || trimmed.length > 32) return "名称必须介于2到32个字符之间";
  if (!/^[A-Za-z0-9_\-一-鿿]+$/.test(trimmed)) return "名称包含非法字符，仅支持中文、英文、数字、_和-";
  return "";
}

export default function DomainCreatePage({ session, onDomainCreated }: { session?: SessionInfo | null; onDomainCreated?: () => void }) {
  const navigate = useNavigate();
  const [domainName, setDomainName] = useState("");
  const [nameFocused, setNameFocused] = useState(false);
  const [nameHovered, setNameHovered] = useState(false);
  // 默认不选中：对应 Qt 端 SecurityDomainForm.qml 的 payer: ""——费用承担方虽然
  // 有默认惯例，但谁掏钱必须是用户主动点出来的，不能替他们悄悄选好。
  const [payer, setPayer] = useState("");
  const [showPayerTooltip, setShowPayerTooltip] = useState(false);
  const [visibleUsers, setVisibleUsers] = useState<{ id: string; account: string; name: string }[]>([]);
  const [description, setDescription] = useState("");
  const [descFocused, setDescFocused] = useState(false);
  const [descHovered, setDescHovered] = useState(false);
  const [showUserModal, setShowUserModal] = useState(false);
  const [submitting, setSubmitting] = useState(false);
  const [submitError, setSubmitError] = useState("");

  const trimmedName = domainName.trim();
  const nameError = domainNameError(trimmedName);
  const isDisabled = !trimmedName || !!nameError || !payer || submitting;

  const handleSubmit = async () => {
    if (isDisabled) return;
    setSubmitting(true);
    setSubmitError("");
    try {
      // payType：2 = 使用者，1 = 创建者（与 dv domain create --payer 同源，见
      // src/cli/commands/domain/create_command.cpp 与 bridge::PayerText）。
      const result = await domainApi.create({
        name: domainName.trim(),
        payType: payer === "使用方" ? 2 : 1,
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

  const nameBoxBackground = nameFocused || domainName.length > 0 ? "#FFFFFF" : (nameHovered ? "#e9eef6" : "#FFFFFF");
  const descBoxBackground = descFocused || description.length > 0 ? "#FFFFFF" : (descHovered ? "#e9eef6" : "#FFFFFF");

  return (
    <div style={{
      margin: "-32px",
      // 负外边距把内容容器的 32px 内边距顶掉做通栏白底，高度也得跟着按容器算：
      // 写死 100vh 的话，顶部多出提示条时白底会超出一屏，多滚出一条。
      minHeight: "calc(100% + 64px)",
      background: "#FFFFFF",
      padding: "24px 32px",
      boxSizing: "border-box",
    }}>
      <h1 style={{ fontSize: "24px", fontWeight: "bold", color: "var(--text-heading)", margin: 0, marginBottom: 32 }}>
        创建安全域
      </h1>

      <div style={{
        maxWidth: 680,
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
            gap: 40,
          }}>
            <label style={{
              width: 110,
              textAlign: "right",
              fontSize: "14px",
              color: "var(--text-label)",
              paddingTop: 8,
              flexShrink: 0,
            }}>
              <span style={{ color: "var(--required-marker)" }}>*</span>名称：
            </label>
            <div style={{ flex: 1 }}>
              <input
                type="text"
                value={domainName}
                onChange={(e) => setDomainName(e.target.value)}
                onFocus={() => setNameFocused(true)}
                onBlur={() => setNameFocused(false)}
                onMouseEnter={() => setNameHovered(true)}
                onMouseLeave={() => setNameHovered(false)}
                placeholder="请输入安全域名称"
                style={{
                  width: "100%",
                  height: 36,
                  padding: "0 12px",
                  borderRadius: 8,
                  border: `1px solid ${nameError ? "var(--required-marker)" : "var(--border-field)"}`,
                  background: nameBoxBackground,
                  fontSize: "14px",
                  color: "var(--text-label)",
                  outline: "none",
                  boxSizing: "border-box",
                  transition: "background-color 180ms, border-color 180ms",
                }}
              />
              {nameError && (
                <div style={{ fontSize: "12px", color: "var(--text-error)", marginTop: 4 }}>{nameError}</div>
              )}
            </div>
          </div>

          <div style={{
            display: "flex",
            alignItems: "flex-start",
            gap: 40,
          }}>
            <label style={{
              width: 110,
              textAlign: "right",
              fontSize: "14px",
              color: "var(--text-label)",
              paddingTop: 8,
              flexShrink: 0,
              whiteSpace: "nowrap",
            }}>
              <span style={{ color: "var(--required-marker)" }}>*</span>费用承担方：
              <span
                style={{
                  position: "relative",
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
                }}
                onMouseEnter={() => setShowPayerTooltip(true)}
                onMouseLeave={() => setShowPayerTooltip(false)}
              >
                ?
                {showPayerTooltip && (
                  <div style={{
                    position: "absolute",
                    top: "100%",
                    left: 0,
                    marginTop: 8,
                    padding: "8px 12px",
                    background: "var(--color-primary)",
                    color: "var(--color-primary-text)",
                    fontSize: "var(--font-caption)",
                    borderRadius: 4,
                    whiteSpace: "nowrap",
                    textAlign: "left",
                    zIndex: 100,
                    boxShadow: "0 2px 8px rgba(0,0,0,0.15)",
                  }}>
                    创建安全域实例将产生费用（1元/GB·月）。费用可由安全域创建者或实例使用者承担。
                  </div>
                )}
              </span>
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
                    value="创建方"
                    checked={payer === "创建方"}
                    onChange={(e) => setPayer(e.target.value)}
                    style={{
                      width: 16,
                      height: 16,
                      accentColor: "var(--color-primary)",
                    }}
                  />
                  创建方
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
                    value="使用方"
                    checked={payer === "使用方"}
                    onChange={(e) => setPayer(e.target.value)}
                    style={{
                      width: 16,
                      height: 16,
                      accentColor: "var(--color-primary)",
                    }}
                  />
                  使用方
                </label>
              </div>
            </div>
          </div>

          <div style={{
            display: "flex",
            alignItems: "flex-start",
            gap: 40,
          }}>
            <label style={{
              width: 110,
              textAlign: "right",
              fontSize: "14px",
              color: "var(--text-label)",
              paddingTop: 8,
              flexShrink: 0,
            }}>
              可见用户：
            </label>
            <div style={{ flex: 1 }}>
              <button
                onClick={() => setShowUserModal(true)}
                style={{
                  width: "100%",
                  height: 36,
                  padding: "0 12px",
                  borderRadius: 6,
                  border: "1px solid var(--border-field)",
                  background: "#FFFFFF",
                  fontSize: "16px",
                  fontWeight: 500,
                  color: "var(--text-secondary)",
                  cursor: "pointer",
                  display: "flex",
                  alignItems: "center",
                  justifyContent: "center",
                  gap: 6,
                  transition: "background-color 180ms",
                }}
                onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#e9eef6"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
              >
                <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <path d="M16 21v-2a4 4 0 0 0-4-4H6a4 4 0 0 0-4 4v2" />
                  <circle cx="9" cy="7" r="4" />
                  <line x1="19" y1="8" x2="19" y2="14" />
                  <line x1="16" y1="11" x2="22" y2="11" />
                </svg>
                添加可见用户
              </button>

              {visibleUsers.length > 0 && (
                <div style={{ border: "1px solid var(--border-field)", borderRadius: 6, overflow: "hidden", marginTop: 8 }}>
                  <div style={{ display: "flex", minHeight: 40, alignItems: "center", padding: "0 8px", borderBottom: "1px solid rgba(0,0,0,0.1)" }}>
                    <div style={{ flex: 1, fontSize: "16px", color: "var(--text-label)", fontWeight: 500, textAlign: "left", paddingLeft: 8 }}>账号</div>
                    <div style={{ flex: 1, fontSize: "16px", color: "var(--text-label)", fontWeight: 500, textAlign: "left", paddingLeft: 48 }}>名称</div>
                    <div style={{ width: 96, fontSize: "16px", color: "var(--text-label)", fontWeight: 500, textAlign: "right" }}>操作</div>
                  </div>
                  {visibleUsers.map((user, i) => (
                    <div
                      key={user.id}
                      style={{
                        display: "flex", alignItems: "center", minHeight: 37, padding: "0 8px",
                        borderBottom: i < visibleUsers.length - 1 ? "1px solid rgba(0,0,0,0.1)" : "none",
                      }}
                    >
                      <div style={{ flex: 1, fontSize: "16px", color: "var(--text-label)", textAlign: "left", paddingLeft: 8 }}>{user.account}</div>
                      <div style={{ flex: 1, fontSize: "16px", color: "var(--text-label)", textAlign: "left", paddingLeft: 48 }}>{user.name}</div>
                      <div style={{ width: 96, textAlign: "right" }}>
                        <span
                          onClick={() => handleRemoveUser(user.id)}
                          style={{
                            display: "inline-block",
                            color: "var(--required-marker)",
                            cursor: "pointer",
                            fontSize: "16px",
                            padding: "2px 4px",
                            borderRadius: 4,
                            transition: "background-color 180ms, color 180ms",
                          }}
                          onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "rgba(251,44,54,0.1)"; }}
                          onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "transparent"; }}
                        >移除</span>
                      </div>
                    </div>
                  ))}
                </div>
              )}
            </div>
          </div>

          <div style={{
            display: "flex",
            alignItems: "flex-start",
            gap: 40,
          }}>
            <label style={{
              width: 110,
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
                onFocus={() => setDescFocused(true)}
                onBlur={() => setDescFocused(false)}
                onMouseEnter={() => setDescHovered(true)}
                onMouseLeave={() => setDescHovered(false)}
                placeholder="请描述安全域的用途等信息，以便其他用户了解该安全域的用途。"
                maxLength={500}
                style={{
                  width: "100%",
                  height: 200,
                  padding: "8px 12px",
                  borderRadius: 6,
                  border: "1px solid var(--border-field)",
                  background: descBoxBackground,
                  fontSize: "14px",
                  color: "var(--text-label)",
                  outline: "none",
                  resize: "none",
                  boxSizing: "border-box",
                  transition: "background-color 180ms",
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
              background: isDisabled ? "var(--btn-disabled)" : "var(--color-primary)",
              color: isDisabled ? "var(--btn-text-disabled)" : "var(--color-primary-text)",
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
        currentUserAccount={session?.userName}
        onAdd={handleAddUser}
        onClose={() => setShowUserModal(false)}
      />
    </div>
  );
}
