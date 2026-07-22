// 登录页。默认走"粘贴授权码"：与 dv auth login 完全相同的流程——网关给出
// Casdoor 授权链接，用户在浏览器完成登录后把授权码回填。
// 若部署时配置了 --redirect-uri（该地址须已在 Casdoor 注册），网关会返回
// mode="redirect"，此时直接跳转即可，无需回填。
import { useEffect, useState } from "react";

import { ApiError, authApi, type SessionInfo } from "../api/client";
import { Button, Card, ErrorNotice } from "../components/ui";
import logo from "../assets/SafeLogoRounded.svg";

export default function LoginPage({ onLoggedIn }: { onLoggedIn: (s: SessionInfo) => void }) {
  const [authUrl, setAuthUrl] = useState("");
  const [mode, setMode] = useState<"paste" | "redirect">("paste");
  const [code, setCode] = useState("");
  const [error, setError] = useState("");
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    authApi.loginUrl()
      .then((r) => { setAuthUrl(r.authUrl); setMode(r.mode); })
      .catch((e: ApiError) => setError(e.message));
  }, []);

  async function submit() {
    setBusy(true);
    setError("");
    try {
      onLoggedIn(await authApi.submitCode(code.trim()));
    } catch (e) {
      setError(e instanceof ApiError ? e.message : String(e));
    } finally {
      setBusy(false);
    }
  }

  return (
    <div style={{
      minHeight: "100vh", display: "flex", alignItems: "center", justifyContent: "center",
      background: "var(--bg-gray)",
    }}>
      <div style={{ width: 460 }}>
        <div style={{ textAlign: "center", marginBottom: 24 }}>
          <img src={logo} alt="" width={96} height={96} />
          <h1 style={{ fontSize: "var(--font-h1)", color: "var(--color-primary)", margin: "12px 0 0" }}>
            数据安全柜
          </h1>
        </div>
        <Card>
          {error && <ErrorNotice message={error} />}
          {!authUrl && !error && <p style={{ color: "var(--text-caption)" }}>正在获取登录链接…</p>}
          {authUrl && (
            <>
              <p style={{ color: "var(--text-label)", marginTop: 0 }}>
                请点击下方链接完成三方登录
                {mode === "paste" ? "，并将页面给出的授权码回填到此处：" : "："}
              </p>
              <p style={{ wordBreak: "break-all" }}>
                <a href={authUrl} target="_blank" rel="noreferrer">{authUrl}</a>
              </p>
              {mode === "paste" && (
                <>
                  <input
                    value={code}
                    onChange={(e) => setCode(e.target.value)}
                    placeholder="授权码"
                    style={{
                      width: "100%", height: 36, padding: "0 12px", marginBottom: 16,
                      border: "1px solid var(--border-field)",
                      borderRadius: "var(--radius-button)", fontSize: "var(--font-body)",
                    }}
                  />
                  <Button variant="primary" disabled={busy || !code.trim()} onClick={submit}>
                    {busy ? "登录中…" : "登录"}
                  </Button>
                </>
              )}
            </>
          )}
        </Card>
      </div>
    </div>
  );
}
