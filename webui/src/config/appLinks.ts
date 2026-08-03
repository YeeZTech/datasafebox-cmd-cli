// 与桌面客户端保持一致的外部链接（对应 DataSafeboxClientQT 的
// src/config/AppConfig.h：PROD_PROFILE / TEST_PROFILE / HELP_DOCS_URL 等常量）。
// env 只会是 "prod" 或 "test"（见 cli_config::CurrentEnvId()），非 test 一律按 prod 处理。

const USER_CENTER_URL: Record<"prod" | "test", string> = {
  prod: "https://dianshudata.com/userCenter/userInfo",
  test: "https://test.dianshudata.com/userCenter/userInfo",
};

const WALLET_URL: Record<"prod" | "test", string> = {
  prod: "https://dsbox.dianshudata.com/wallet",
  test: "https://test-dsbox.dianshudata.com/wallet",
};

export const HELP_DOCS_URL = "https://help.yeez.tech/docs/dsbox";
export const USER_AGREEMENT_URL = "https://dianshudata.com/user-protocol";
export const VERSION_HISTORY_URL = "https://help.yeez.tech/docs/2026dsdox-client-update-history";

export function userCenterUrl(env: string | undefined): string {
  return USER_CENTER_URL[env === "test" ? "test" : "prod"];
}

export function walletUrl(env: string | undefined): string {
  return WALLET_URL[env === "test" ? "test" : "prod"];
}
