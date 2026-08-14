import { useEffect, useState } from "react";
import logoSvg from "../assets/数据安全柜icon.png";
import { versionApi } from "../api/client";
import { useT } from "../i18n";
import { USER_AGREEMENT_URL, VERSION_HISTORY_URL } from "../config/appLinks";

export default function AboutPage() {
  const t = useT();
  const [version, setVersion] = useState("");
  useEffect(() => {
    versionApi.get().then((r) => setVersion(r.version)).catch(() => undefined);
  }, []);

  return (
    <div style={{ display: "flex", flexDirection: "column", height: "100%" }}>
      {/* 顶部标题 */}
      <h1 style={{ fontSize: "24px", fontWeight: "bold", color: "#000", margin: 0, marginBottom: 40 }}>
        {t("about.title")}
      </h1>

      {/* 中间内容区域 - 居中 */}
      <div style={{
        flex: 1,
        display: "flex",
        flexDirection: "column",
        alignItems: "center",
        justifyContent: "center",
      }}>
        {/* 产品logo */}
        <img
          src={logoSvg}
          alt={t("app.title")}
          style={{ width: 100, height: 100, marginBottom: 16 }}
        />

        {/* 主标题 */}
        <div style={{ fontSize: "24px", fontWeight: "bold", color: "var(--color-primary)", marginBottom: 8 }}>
          {t("app.consoleTitle")}
        </div>

        {/* 版本号取自 /api/version（编译期注入的 DV_VERSION），不再手写死数字。
            web 应用打开即最新版本，没有安装包版本概念，故不放"检查更新"按钮。 */}
        <div style={{ fontSize: "18px", color: "#000" }}>
          {t("about.version", { version: version || "…" })}
        </div>
      </div>

      {/* 底部页脚 */}
      <div style={{
        textAlign: "center",
        paddingTop: 24,
        paddingBottom: 8,
      }}>
        <div style={{ marginBottom: 4 }}>
          <span
            onClick={() => window.open(USER_AGREEMENT_URL, "_blank", "noopener,noreferrer")}
            style={{
              fontSize: "14px",
              color: "var(--color-primary)",
              textDecoration: "underline",
              cursor: "pointer",
              transition: "color 120ms",
            }}
            onMouseEnter={(e) => { e.currentTarget.style.color = "var(--link-hover)"; }}
            onMouseLeave={(e) => { e.currentTarget.style.color = "var(--color-primary)"; }}
          >{t("about.userAgreement")}</span>
          <span style={{ fontSize: "14px", color: "#ccc", margin: "0 4px" }}>|</span>
          <span
            onClick={() => window.open(VERSION_HISTORY_URL, "_blank", "noopener,noreferrer")}
            style={{
              fontSize: "14px",
              color: "var(--color-primary)",
              textDecoration: "underline",
              cursor: "pointer",
              transition: "color 120ms",
            }}
            onMouseEnter={(e) => { e.currentTarget.style.color = "var(--link-hover)"; }}
            onMouseLeave={(e) => { e.currentTarget.style.color = "var(--color-primary)"; }}
          >{t("about.versionHistory")}</span>
        </div>
        <div style={{ fontSize: "12px", color: "#999", marginBottom: 2 }}>
          {t("about.copyright")}
        </div>
        <div style={{ fontSize: "12px", color: "#999", marginBottom: 2 }}>
          {t("about.icp")}
        </div>
        <div style={{ fontSize: "12px", color: "#999" }}>
          {t("about.blockchainRecord")}
        </div>
      </div>
    </div>
  );
}
