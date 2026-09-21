import { useState } from "react";
import { useNavigate } from "react-router-dom";
import { domainApi, userApi, type SessionInfo } from "../api/client";
import { errorText } from "../api/useAsyncAction";
import { Toast } from "../components/ui";
import { AddVisibleUserModal } from "../components/AddVisibleUserModal";
import { useT } from "../i18n";
import type { MsgKey } from "../i18n/zh";

/**
 * 名称校验规则取自 Qt 端 SecurityDomainForm.qml 的 domainNameError。
 *
 * 返回的是词典键而不是文案：校验函数不在组件里，取不到 hook；而且规则本身
 * （长度、字符集）与语言无关。正则里的 `一-鿿` 是**数据规则**——安全域名允许
 * 用中文，跟界面语言没有关系，不要跟着翻译动它。
 */
function domainNameErrorKey(trimmed: string): MsgKey | null {
  if (trimmed.length === 0) return null;
  if (trimmed.length < 2 || trimmed.length > 32) return "domainCreate.nameLengthError";
  if (!/^[A-Za-z0-9_\-一-鿿]+$/.test(trimmed)) return "domainCreate.nameCharsError";
  return null;
}

/** 费用承担方，值与 payType 同源：1 = 创建方，2 = 使用方（见 bridge::PayerText）。 */
const PAY_TYPE_CREATOR = 1;
const PAY_TYPE_USER = 2;

export default function DomainCreatePage({ session, onDomainCreated }: { session?: SessionInfo | null; onDomainCreated?: () => void }) {
  const t = useT();
  const navigate = useNavigate();
  const [domainName, setDomainName] = useState("");
  const [nameFocused, setNameFocused] = useState(false);
  const [nameHovered, setNameHovered] = useState(false);
  // 默认不选中：对应 Qt 端 SecurityDomainForm.qml 的 payer: ""——费用承担方虽然
  // 有默认惯例，但谁掏钱必须是用户主动点出来的，不能替他们悄悄选好。
  // 存 payType 数值而不是中文文案："使用方" 这种串一旦进了 state，切到英文
  // 界面后 payer === "使用方" 就永远为假，提交上去的付费方会静默变成创建方。
  const [payer, setPayer] = useState<number | null>(null);
  const [showPayerTooltip, setShowPayerTooltip] = useState(false);
  const [visibleUsers, setVisibleUsers] = useState<{ id: string; account: string; name: string }[]>([]);
  const [description, setDescription] = useState("");
  const [descFocused, setDescFocused] = useState(false);
  const [descHovered, setDescHovered] = useState(false);
  const [showUserModal, setShowUserModal] = useState(false);
  const [submitting, setSubmitting] = useState(false);
  const [submitError, setSubmitError] = useState("");

  const trimmedName = domainName.trim();
  const nameErrorKey = domainNameErrorKey(trimmedName);
  const nameError = nameErrorKey ? t(nameErrorKey) : "";
  const isDisabled = !trimmedName || !!nameError || payer === null || submitting;

  const handleSubmit = async () => {
    if (isDisabled) return;
    setSubmitting(true);
    setSubmitError("");
    try {
      // payType：2 = 使用者，1 = 创建者（与 dv domain create --payer 同源，见
      // src/cli/commands/domain/create_command.cpp 与 bridge::PayerText）。
      const result = await domainApi.create({
        name: domainName.trim(),
        payType: payer ?? PAY_TYPE_CREATOR,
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
        {t("nav.createDomain")}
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
              <span style={{ color: "var(--required-marker)" }}>*</span>{t("domainCreate.nameLabel")}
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
                placeholder={t("domainCreate.namePlaceholder")}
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
              <span style={{ color: "var(--required-marker)" }}>*</span>{t("domainCreate.payerLabel")}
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
                    {t("domainCreate.payerTooltip")}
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
                    value={PAY_TYPE_CREATOR}
                    checked={payer === PAY_TYPE_CREATOR}
                    onChange={() => setPayer(PAY_TYPE_CREATOR)}
                    style={{
                      width: 16,
                      height: 16,
                      accentColor: "var(--color-primary)",
                    }}
                  />
                  {t("payer.creator")}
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
                    value={PAY_TYPE_USER}
                    checked={payer === PAY_TYPE_USER}
                    onChange={() => setPayer(PAY_TYPE_USER)}
                    style={{
                      width: 16,
                      height: 16,
                      accentColor: "var(--color-primary)",
                    }}
                  />
                  {t("payer.user")}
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
              {t("domainCreate.visibleUsersLabel")}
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
                onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "#E8F0FE"; }}
                onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "#FFFFFF"; }}
              >
                <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round">
                  <path d="M16 21v-2a4 4 0 0 0-4-4H6a4 4 0 0 0-4 4v2" />
                  <circle cx="9" cy="7" r="4" />
                  <line x1="19" y1="8" x2="19" y2="14" />
                  <line x1="16" y1="11" x2="22" y2="11" />
                </svg>
                {t("visibleUser.addTitle")}
              </button>

              {visibleUsers.length > 0 && (
                <div style={{ border: "1px solid var(--border-field)", borderRadius: 6, overflow: "hidden", marginTop: 8 }}>
                  <div style={{ display: "flex", minHeight: 40, alignItems: "center", padding: "0 8px", borderBottom: "1px solid rgba(0,0,0,0.1)" }}>
                    <div style={{ flex: 1, fontSize: "16px", color: "var(--text-label)", fontWeight: 500, textAlign: "left", paddingLeft: 8 }}>{t("domainCreate.colAccount")}</div>
                    <div style={{ flex: 1, fontSize: "16px", color: "var(--text-label)", fontWeight: 500, textAlign: "left", paddingLeft: 48 }}>{t("domainCreate.colName")}</div>
                    <div style={{ width: 96, fontSize: "16px", color: "var(--text-label)", fontWeight: 500, textAlign: "right" }}>{t("common.actions")}</div>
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
                        >{t("common.remove")}</span>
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
              {t("domainCreate.descriptionLabel")}
            </label>
            <div style={{ flex: 1 }}>
              <textarea
                value={description}
                onChange={(e) => setDescription(e.target.value)}
                onFocus={() => setDescFocused(true)}
                onBlur={() => setDescFocused(false)}
                onMouseEnter={() => setDescHovered(true)}
                onMouseLeave={() => setDescHovered(false)}
                placeholder={t("domainCreate.descriptionPlaceholder")}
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
            {submitting ? t("domainCreate.submitting") : t("nav.createDomain")}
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
