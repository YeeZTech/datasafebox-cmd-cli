import { createContext, useCallback, useContext, useEffect, useMemo, useState } from "react";
import type { ReactNode } from "react";

import { en } from "./en";
import { zh, type MsgKey } from "./zh";

/**
 * 界面多语言。做法参考桌面客户端的 LanguageManager
 * （DataSafeboxClientQT/src/core/LanguageManager.cpp）：语言常量只有两个，
 * 切换后整个界面立刻重刷，不需要重启/刷新页面。Qt 那边靠 QQmlEngine::retranslate()
 * 重新求值所有 qsTr 绑定，这里靠 context 变更触发 React 重渲染。
 *
 * 与桌面端刻意不同的一点：**不拿中文串当翻译键**。Qt 的 Colors.qml:177-203
 * 是一串 `if (s === "运行中") return qsTr("Running")`，网关一改文案就静默失配，
 * 而且它自己就漏了 `未知状态(%1)` 分支——英文界面下照样漏中文。这里所有状态
 * 文案都从 JSON 里的数值码派生（见 utils/status.ts），中文串不参与任何判定。
 *
 * ## 已知限制：这些位置仍会显示中文
 *
 * 以下都是后端/守护进程生成的**自由文本**，没有数值兄弟字段，客户端无从翻译：
 *
 * - `ApiError.message` —— 来自网关（src/web/api_routes.cpp 多处）、守护进程
 *   （src/daemon/dvagent_service.cpp）、以及 Java 后端透传的 resultDesc
 *   （src/bridge/backend_client.cpp:95-97）。
 * - `BlockDevice.ineligibleReason`、`JobEvent.message`、`EncryptRecord.error`、
 *   `TransferRecord.error`。
 * - `MessageInfo.content` —— 服务端推送的消息中心正文。桌面端同样原样透传
 *   （DsccBridge.cpp:789），两端一致。
 *
 * ApiError.code 已是 0-7 的语义码（见 api/client.ts 顶部），将来若要覆盖，
 * 可加一张 code→文案表兜底最常见的几类。
 */

export type Lang = "zh-CN" | "en";

/**
 * 可选语言。**标签不翻译**——语言名用它自己那门语言书写，这样用户在看不懂
 * 当前界面语言时也能找到自己的那一项。同桌面端 SettingsPage.qml:60-61 的约定。
 */
export const LANGS: ReadonlyArray<{ code: Lang; label: string }> = [
  { code: "zh-CN", label: "简体中文" },
  { code: "en", label: "English" },
];

const kStorageKey = "dsbox.lang";

const DICTS: Record<Lang, Record<MsgKey, string>> = { "zh-CN": zh, en };

function isLang(value: unknown): value is Lang {
  return value === "zh-CN" || value === "en";
}

function readStoredLang(): Lang {
  try {
    const saved = window.localStorage.getItem(kStorageKey);
    if (isLang(saved)) return saved;
  } catch {
    // 隐私模式/禁用存储时 localStorage 访问会抛异常，不能让它掀翻整个应用。
  }
  // 默认中文，且**不跟随 navigator.language**：这是内网管理台，浏览器语言
  // 是英文并不代表使用者想看英文界面。桌面端跟随系统语言，这里刻意不一致。
  return "zh-CN";
}

function interpolate(template: string, params?: Record<string, string | number>): string {
  if (!params) return template;
  return template.replace(/\{(\w+)\}/g, (whole, name: string) =>
    params[name] === undefined ? whole : String(params[name]));
}

function translate(lang: Lang, key: MsgKey, params?: Record<string, string | number>): string {
  // 回落到中文而不是回落到键名：真出现漏译时，用户看到的是一句能读懂的中文，
  // 而不是 "domain.detail.title" 这种调试串。tsc 会先一步拦住漏译（en.ts 的
  // 类型是 Record<MsgKey, string>），这里只是运行期的最后一道兜底。
  const template = DICTS[lang][key] ?? zh[key] ?? key;
  return interpolate(template, params);
}

export type TFunc = (key: MsgKey, params?: Record<string, string | number>) => string;

/**
 * 模块级当前语言，供 React 树之外的代码取文案（api/client.ts 的超时/网络错误、
 * useAsyncAction 的兜底文案等）。组件内一律用 useT()——那条路径才会在语言
 * 切换时触发重渲染。
 */
let activeLang: Lang = readStoredLang();

/** 非组件环境下取文案。组件内请用 useT()。 */
export function tr(key: MsgKey, params?: Record<string, string | number>): string {
  return translate(activeLang, key, params);
}

interface I18nValue {
  lang: Lang;
  setLang: (next: Lang) => void;
  t: TFunc;
}

const I18nContext = createContext<I18nValue | null>(null);

export function I18nProvider({ children }: { children: ReactNode }) {
  const [lang, setLangState] = useState<Lang>(readStoredLang);

  const setLang = useCallback((next: Lang) => {
    activeLang = next;
    try {
      window.localStorage.setItem(kStorageKey, next);
    } catch {
      // 存不下就只在本次会话内生效，不影响切换本身。
    }
    setLangState(next);
  }, []);

  // index.html 里写死的是默认语言（lang="zh-CN" + 中文 title），换语言后
  // 这两处要跟着走：<html lang> 影响朗读器与浏览器翻译提示，title 是标签页文字。
  useEffect(() => {
    activeLang = lang;
    document.documentElement.lang = lang;
    document.title = translate(lang, "app.title");
  }, [lang]);

  const t = useCallback<TFunc>((key, params) => translate(lang, key, params), [lang]);
  const value = useMemo<I18nValue>(() => ({ lang, setLang, t }), [lang, setLang, t]);

  return <I18nContext.Provider value={value}>{children}</I18nContext.Provider>;
}

function useI18n(): I18nValue {
  const value = useContext(I18nContext);
  // 这是开发期的编程错误（忘了挂 Provider），不是给用户看的文案——它自己也取不到
  // t()，所以写成英文，免得成为 check-i18n 的一条例外。
  if (!value) throw new Error("useT/useLang must be used inside <I18nProvider>");
  return value;
}

export function useT(): TFunc {
  return useI18n().t;
}

export function useLang(): { lang: Lang; setLang: (next: Lang) => void } {
  const { lang, setLang } = useI18n();
  return { lang, setLang };
}
