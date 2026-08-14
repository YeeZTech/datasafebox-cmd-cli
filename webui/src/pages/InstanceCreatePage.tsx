import { useEffect, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";

import { ApiError, domainApi, instanceApi, type BlockDevice, type DomainInfo } from "../api/client";
import { errorText } from "../api/useAsyncAction";
import { DiskPicker } from "../components/DiskPicker";
import { ServerFilePicker } from "../components/FilePicker";
import { Card, ErrorNotice, Toast } from "../components/ui";
import { useT } from "../i18n";

const LABEL_STYLE = {
  fontSize: "var(--font-body)",
  color: "var(--text-caption)",
  width: 120,
  textAlign: "right" as const,
  whiteSpace: "nowrap" as const,
  marginRight: 20,
};

const FIELD_STYLE = {
  flex: 1,
  height: 36,
  padding: "0 12px",
  borderRadius: "var(--radius-button)",
  border: "1px solid var(--border-field)",
  background: "var(--bg-gray)",
  fontSize: "var(--font-body)",
  color: "var(--text-label)",
  outline: "none",
  boxSizing: "border-box" as const,
};

/**
 * 默认授权期限：当前时间往后 60 天。
 *
 * 与 `dv instance create` 的默认值一致（kDefaultExpireDays），但这里**预填进输入框
 * 让用户看见并可改**，而不是静默套用——实例授权是长期权限，用户必须看到期限。
 * 网关同样刻意拒绝代填（expireDate 必填）。
 */
function defaultExpireDate(): string {
  const date = new Date();
  date.setDate(date.getDate() + 60);
  const month = String(date.getMonth() + 1).padStart(2, "0");
  const day = String(date.getDate()).padStart(2, "0");
  return `${date.getFullYear()}-${month}-${day}`;
}

export default function InstanceCreatePage({ domains, onInstanceCreated }: { domains: DomainInfo[]; onInstanceCreated?: () => void }) {
  const t = useT();
  const { code = "" } = useParams();
  const navigate = useNavigate();
  const [domain, setDomain] = useState<DomainInfo | null>(null);
  const [error, setError] = useState("");
  const [submitError, setSubmitError] = useState("");
  const [submitting, setSubmitting] = useState(false);

  const [instanceName, setInstanceName] = useState("");
  const [diskPartition, setDiskPartition] = useState("");
  const [diskHint, setDiskHint] = useState("");
  const [whitelistPath, setWhitelistPath] = useState("");
  const [expireDate, setExpireDate] = useState(defaultExpireDate);
  const [showDiskPicker, setShowDiskPicker] = useState(false);
  const [showProcessPicker, setShowProcessPicker] = useState(false);

  useEffect(() => {
    setError("");
    const localDomain = domains.find((d) => d.domainCode === code);
    if (localDomain) {
      setDomain(localDomain);
      return;
    }
    // 取不到就报错。原先这里会静默回退到 domains[0]，于是用户看着 A 域的名字，
    // 实例却建到了 B 域上。
    domainApi.detail(code).then(setDomain).catch((e: ApiError) => setError(e.message));
  }, [code, domains]);

  const canSubmit =
    !!instanceName.trim() && !!diskPartition.trim() && !!expireDate.trim() && !submitting;

  const handleSubmit = async () => {
    if (!canSubmit || !domain) return;
    setSubmitting(true);
    setSubmitError("");
    try {
      const result = await instanceApi.create({
        domainCode: domain.domainCode,
        instanceName: instanceName.trim(),
        diskPartition: diskPartition.trim(),
        whitelistPath: whitelistPath.trim() || undefined,
        expireDate: expireDate.trim(),
      });
      onInstanceCreated?.();
      navigate(`/instances/${result.instanceCode}`);
    } catch (e) {
      setSubmitError(errorText(e));
    } finally {
      setSubmitting(false);
    }
  };

  const pickDisk = (device: BlockDevice) => {
    setDiskPartition(device.path);
    setDiskHint([device.sizeText, device.model, device.fsType || t("diskPicker.noFilesystem")].filter(Boolean).join(" · "));
  };

  if (error) return <ErrorNotice message={error} />;
  if (!domain) return <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)" }}>{t("common.loading")}</div>;

  return (
    <div style={{ display: "flex", flexDirection: "column", minHeight: "100%" }}>
      <header style={{ marginBottom: 32 }}>
        <h1 style={{ fontSize: "var(--font-h1)", color: "var(--text-heading)", margin: 0 }}>
          {t("instanceCreate.title")}
        </h1>
      </header>

      <div style={{ flex: 1 }}>
        <Card>
          <div style={{ display: "flex", flexDirection: "column", gap: 16, padding: "0 80px" }}>
            <div style={{ display: "flex", alignItems: "center" }}>
              <span style={LABEL_STYLE}>{t("instanceCreate.domainLabel")}</span>
              <span style={{ fontSize: "var(--font-body)", color: "var(--text-label)", fontWeight: 500 }}>
                {domain.domainName}
              </span>
            </div>

            <div style={{ display: "flex", alignItems: "center" }}>
              <span style={LABEL_STYLE}>
                <span style={{ color: "#fb2c36", marginRight: 2 }}>*</span>{t("instanceCreate.nameLabel")}
              </span>
              <div style={{ display: "flex", flex: 1, maxWidth: 400 }}>
                <input
                  type="text"
                  value={instanceName}
                  onChange={(e) => setInstanceName(e.target.value)}
                  placeholder={t("instanceCreate.namePlaceholder")}
                  style={FIELD_STYLE}
                />
              </div>
            </div>

            <div style={{ display: "flex", alignItems: "center" }}>
              <span style={LABEL_STYLE}>
                <span style={{ color: "#fb2c36", marginRight: 2 }}>*</span>{t("instanceCreate.diskLabel")}
              </span>
              <div style={{ display: "flex", flex: 1, maxWidth: 400 }}>
                <input
                  type="text"
                  value={diskPartition}
                  onChange={(e) => { setDiskPartition(e.target.value); setDiskHint(""); }}
                  placeholder={t("instanceCreate.diskPlaceholder")}
                  style={FIELD_STYLE}
                />
                <button
                  onClick={() => setShowDiskPicker(true)}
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
                    whiteSpace: "nowrap",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary-hover)"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
                  onMouseDown={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary-pressed)"; }}
                  onMouseUp={(e) => { e.currentTarget.style.backgroundColor = "var(--color-primary-hover)"; }}
                >
                  {t("instanceCreate.selectDisk")}
                </button>
              </div>
            </div>
            {diskHint && (
              <div style={{ marginLeft: 140, fontSize: "var(--font-caption)", color: "var(--text-caption)", marginTop: -12 }}>
                {diskHint}
              </div>
            )}

            <div style={{ display: "flex", alignItems: "center" }}>
              <span style={LABEL_STYLE}>
                <span style={{ color: "#fb2c36", marginRight: 2 }}>*</span>{t("instanceCreate.expireLabel")}
              </span>
              <div style={{ display: "flex", flex: 1, alignItems: "center", gap: 12 }}>
                <input
                  type="date"
                  value={expireDate}
                  onChange={(e) => setExpireDate(e.target.value)}
                  style={{ ...FIELD_STYLE, flex: "0 0 200px" }}
                />
                <span style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)", whiteSpace: "nowrap" }}>
                  {t("instanceCreate.expireHint")}
                </span>
              </div>
            </div>

            <div style={{ display: "flex", alignItems: "center" }}>
              <span style={LABEL_STYLE}>{t("instanceCreate.whitelistLabel")}</span>
              <div style={{ display: "flex", flex: 1, maxWidth: 400, gap: 8, alignItems: "center" }}>
                <div
                  style={{ ...FIELD_STYLE, display: "flex", alignItems: "center", overflow: "hidden" }}
                  title={whitelistPath}
                >
                  <span style={{
                    fontSize: "var(--font-body)",
                    color: whitelistPath ? "var(--text-label)" : "#8c8c8c",
                    whiteSpace: "nowrap", overflow: "hidden", textOverflow: "ellipsis",
                  }}>
                    {whitelistPath || t("instanceCreate.whitelistUnset")}
                  </span>
                </div>
                <button
                  onClick={() => setShowProcessPicker(true)}
                  style={{
                    height: 36,
                    padding: "0 16px",
                    borderRadius: "var(--radius-button)",
                    background: "transparent",
                    color: "var(--text-label)",
                    border: "1px solid var(--border-field)",
                    cursor: "pointer",
                    fontSize: "var(--font-body)",
                    whiteSpace: "nowrap",
                    transition: "background-color 120ms",
                  }}
                  onMouseEnter={(e) => { e.currentTarget.style.backgroundColor = "var(--btn-secondary-hover)"; }}
                  onMouseLeave={(e) => { e.currentTarget.style.backgroundColor = "transparent"; }}
                  onMouseDown={(e) => { e.currentTarget.style.backgroundColor = "var(--btn-secondary-pressed)"; }}
                  onMouseUp={(e) => { e.currentTarget.style.backgroundColor = "var(--btn-secondary-hover)"; }}
                >
                  {t("instanceCreate.addProcess")}
                </button>
              </div>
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
              {t("instanceCreate.hint")}
            </div>
          </div>
        </Card>
      </div>

      <div style={{ display: "flex", justifyContent: "center", marginTop: 32 }}>
        <button
          disabled={!canSubmit}
          onClick={() => { void handleSubmit(); }}
          style={{
            height: 36,
            padding: "0 32px",
            borderRadius: "var(--radius-button)",
            background: canSubmit ? "var(--color-primary)" : "#CAD5E2",
            color: canSubmit ? "var(--color-primary-text)" : "#FFFFFF",
            border: "none",
            cursor: canSubmit ? "pointer" : "not-allowed",
            fontSize: "var(--font-body)",
            fontWeight: 500,
            transition: "background-color 0.2s, cursor 0.2s",
          }}
          onMouseEnter={(e) => { if (canSubmit) e.currentTarget.style.backgroundColor = "var(--color-primary-hover)"; }}
          onMouseLeave={(e) => { if (canSubmit) e.currentTarget.style.backgroundColor = "var(--color-primary)"; }}
          onMouseDown={(e) => { if (canSubmit) e.currentTarget.style.backgroundColor = "var(--color-primary-pressed)"; }}
          onMouseUp={(e) => { if (canSubmit) e.currentTarget.style.backgroundColor = "var(--color-primary-hover)"; }}
        >
          {submitting ? t("instanceCreate.submitting") : t("instanceCreate.submit")}
        </button>
      </div>

      <DiskPicker open={showDiskPicker} onPick={pickDisk} onClose={() => setShowDiskPicker(false)} />
      <ServerFilePicker
        open={showProcessPicker}
        mode="file"
        title={t("instanceCreate.pickMainProgram")}
        initialPath="/usr/bin"
        confirmLabel={t("common.add")}
        onPick={setWhitelistPath}
        onClose={() => setShowProcessPicker(false)}
      />
      <Toast message={submitError} onClose={() => setSubmitError("")} />
    </div>
  );
}
