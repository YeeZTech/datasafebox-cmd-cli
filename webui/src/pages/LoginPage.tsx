// 登录页。与数据安全柜控制台（QT）一致：打开页面即自动跳转到三方登录，
// 登录完账号中心按 state 把授权码送回网关的 /api/auth/callback，网关换好
// session、种上 cookie 后整页跳回首页——全程不需要用户手动填写授权码。
import { useEffect, useState } from "react";

import { ApiError, authApi } from "../api/client";
import { Button, Card, ErrorNotice } from "../components/ui";
import { useT } from "../i18n";
import logo from "../assets/SafeLogoRounded.svg";

export default function LoginPage() {
  const t = useT();
  const [error, setError] = useState("");

  function startLogin() {
    setError("");
    authApi.loginUrl()
      .then((r) => { window.location.assign(r.authUrl); })
      .catch((e: ApiError) => setError(e.message));
  }

  useEffect(() => {
    // 回调失败时网关会跳回 /?error=...；此时不再自动重试，避免和用户之间
    // 反复弹回三方登录页。
    const callbackError = new URLSearchParams(window.location.search).get("error");
    if (callbackError) {
      setError(callbackError);
      window.history.replaceState(null, "", window.location.pathname);
      return;
    }
    startLogin();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  return (
    <div style={{
      minHeight: "100vh", display: "flex", alignItems: "center", justifyContent: "center",
      background: "var(--bg-gray)",
    }}>
      <div style={{ width: 460 }}>
        <div style={{ textAlign: "center", marginBottom: 24 }}>
          <img src={logo} alt="" width={96} height={96} />
          <h1 style={{ fontSize: "var(--font-h1)", color: "var(--color-primary)", margin: "12px 0 0" }}>
            {t("app.title")}
          </h1>
        </div>
        <Card>
          {error ? (
            <>
              <ErrorNotice message={error} />
              <Button variant="primary" onClick={startLogin}>{t("login.retry")}</Button>
            </>
          ) : (
            <p style={{ color: "var(--text-caption)", textAlign: "center", margin: 0 }}>
              {t("login.redirecting")}
            </p>
          )}
        </Card>
      </div>
    </div>
  );
}
