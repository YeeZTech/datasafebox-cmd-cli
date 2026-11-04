import { useEffect, useState } from "react";
import { BlockDevice, fsApi } from "../api/client";
import { errorText } from "../api/useAsyncAction";
import { useT } from "../i18n";
import { Button, Modal } from "./ui";

// 磁盘选择器（对应 dv instance create --disk）。
//
// 实例数据只能放在 LUKS 加密盘上，创建流程会**格式化**选中的分区，因此不可用的行
// 一律禁用并把原因直接写在行里——"为什么这块盘选不了"就是这个弹窗的全部价值。
export function DiskPicker({ open, onPick, onClose }: {
  open: boolean;
  onPick: (device: BlockDevice) => void;
  onClose: () => void;
}) {
  const t = useT();
  const [devices, setDevices] = useState<BlockDevice[]>([]);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState("");
  const [selected, setSelected] = useState<BlockDevice | null>(null);

  useEffect(() => {
    if (!open) {
      setDevices([]);
      setSelected(null);
      setLoading(true);
      return;
    }
    let active = true;
    setDevices([]);
    setLoading(true);
    setError("");
    setSelected(null);
    fsApi.disks()
      .then((result) => { if (active) setDevices(result.devices ?? []); })
      .catch((e) => { if (active) { setDevices([]); setSelected(null); setError(errorText(e)); } })
      .finally(() => { if (active) setLoading(false); });
    return () => { active = false; };
  }, [open]);

  if (!open) return null;

  return (
    <Modal
      open={open}
      title={t("diskPicker.title")}
      width={680}
      onClose={onClose}
      footer={
        <>
          <Button onClick={onClose}>{t("common.cancel")}</Button>
          <Button variant="primary" disabled={!selected || loading || !!error} onClick={() => { if (selected && !loading && !error) { onPick(selected); onClose(); } }}>
            {t("common.select")}
          </Button>
        </>
      }
    >
      {error && (
        <div style={{
          padding: "10px 12px", marginBottom: 12, borderRadius: 4,
          background: "var(--bg-error, #fef2f2)", color: "var(--text-error, #b91c1c)", fontSize: "13px",
        }}>{error}</div>
      )}

      <div style={{
        padding: "10px 12px", marginBottom: 12, borderRadius: 4,
        background: "#fffbe6", color: "#874d00", fontSize: "12px", lineHeight: 1.6,
      }}>
        {t("diskPicker.formatWarning")}
      </div>

      <div style={{ maxHeight: 360, overflowY: "auto", border: "1px solid var(--border-separator, #e8e8e8)", borderRadius: 4 }}>
        {loading ? (
          <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)", fontSize: "13px" }}>{t("common.loading")}</div>
        ) : devices.length === 0 ? (
          <div style={{ padding: "40px 0", textAlign: "center", color: "var(--text-caption)", fontSize: "13px" }}>
            {t("diskPicker.empty")}
          </div>
        ) : (
          devices.map((device) => {
            const isSelected = selected?.path === device.path;
            return (
              <div
                key={device.path}
                onClick={() => { if (device.eligible && !loading && !error) setSelected(device); }}
                style={{
                  display: "flex", alignItems: "center", gap: 12,
                  padding: "12px", fontSize: "13px",
                  cursor: device.eligible ? "pointer" : "not-allowed",
                  background: isSelected ? "#E8F0FE" : "transparent",
                  color: device.eligible ? "var(--text-label)" : "#b0b0b0",
                  borderBottom: "1px solid var(--border-separator, #f2f2f2)",
                  transition: "background-color 120ms",
                }}
                onMouseEnter={(e) => { if (device.eligible && !isSelected) e.currentTarget.style.backgroundColor = "#f2f7fd"; }}
                onMouseLeave={(e) => { if (!isSelected) e.currentTarget.style.backgroundColor = "transparent"; }}
              >
                <div style={{ flex: 1 }}>
                  <div style={{ fontFamily: "ui-monospace, SFMono-Regular, Menlo, monospace" }}>{device.path}</div>
                  <div style={{ fontSize: "12px", color: "var(--text-caption)", marginTop: 2 }}>
                    {[device.model, device.fsType || t("diskPicker.noFilesystem"), device.label].filter(Boolean).join(" · ")}
                    {device.removable ? ` · ${t("diskPicker.removable")}` : ""}
                  </div>
                </div>
                <div style={{ width: 90, textAlign: "right" }}>{device.sizeText}</div>
                <div style={{ width: 190, textAlign: "right", fontSize: "12px", color: device.eligible ? "#1a7f45" : "#b45309" }}>
                  {device.eligible ? t("diskPicker.eligible") : device.ineligibleReason}
                </div>
              </div>
            );
          })
        )}
      </div>
    </Modal>
  );
}
