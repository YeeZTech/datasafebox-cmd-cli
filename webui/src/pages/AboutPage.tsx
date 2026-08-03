import { useEffect, useState } from "react";
import logoSvg from "../assets/数据安全柜icon.png";
import { versionApi } from "../api/client";
import { USER_AGREEMENT_URL, VERSION_HISTORY_URL } from "../config/appLinks";

export default function AboutPage() {
  const [version, setVersion] = useState("");
  useEffect(() => {
    versionApi.get().then((r) => setVersion(r.version)).catch(() => undefined);
  }, []);

  return (
    <div style={{ display: "flex", flexDirection: "column", height: "100%" }}>
      {/* 顶部标题 */}
      <h1 style={{ fontSize: "24px", fontWeight: "bold", color: "#000", margin: 0, marginBottom: 40 }}>
        关于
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
          alt="数据安全柜"
          style={{ width: 100, height: 100, marginBottom: 16 }}
        />

        {/* 主标题 */}
        <div style={{ fontSize: "24px", fontWeight: "bold", color: "var(--color-primary)", marginBottom: 8 }}>
          数据安全柜控制台
        </div>

        {/* 版本号取自 /api/version（编译期注入的 DV_VERSION），不再手写死数字。
            web 应用打开即最新版本，没有安装包版本概念，故不放"检查更新"按钮。 */}
        <div style={{ fontSize: "18px", color: "#000" }}>
          当前版本：{version || "…"}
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
          >用户协议</span>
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
          >历史版本</span>
        </div>
        <div style={{ fontSize: "12px", color: "#999", marginBottom: 2 }}>
          Copyright &copy; YeeZTech 北京熠智科技有限公司 版权所有
        </div>
        <div style={{ fontSize: "12px", color: "#999", marginBottom: 2 }}>
          京公网安备11010802038645号 | 京ICP备20022436号-3 | 京EDI证京B2-20220639号
        </div>
        <div style={{ fontSize: "12px", color: "#999" }}>
          区块链备案号：京网备1101082276223860002X号
        </div>
      </div>
    </div>
  );
}
