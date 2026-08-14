import { useState } from "react";

import { LANGS, useLang, useT, type Lang } from "../i18n";

/**
 * 设置页。对应桌面客户端的 qml/Pages/settings/SettingsPage.qml：
 * 语言一段用分段胶囊开关，选中项白底 + 1px 描边 + 主色加粗字，hover 浅灰，
 * 120ms 过渡。
 *
 * 桌面端那页还有一段「缓存路径」（本地解密文件的落盘位置），web 端没有本地
 * 文件系统概念，故只保留语言这一段。
 */

function LanguageOption({ code, label, selected, onSelect }: {
  code: Lang;
  label: string;
  selected: boolean;
  onSelect: (code: Lang) => void;
}) {
  const [hovered, setHovered] = useState(false);
  return (
    <button
      type="button"
      role="radio"
      aria-checked={selected}
      onClick={() => onSelect(code)}
      onMouseEnter={() => setHovered(true)}
      onMouseLeave={() => setHovered(false)}
      style={{
        height: 28,
        padding: "0 14px",
        borderRadius: 6,
        background: selected ? "#FFFFFF" : hovered ? "var(--color-secondary)" : "transparent",
        border: selected ? "1px solid var(--border)" : "1px solid transparent",
        color: selected ? "var(--color-primary)" : "var(--text-caption)",
        fontSize: "var(--font-body)",
        fontWeight: selected ? 600 : 400,
        cursor: selected ? "default" : "pointer",
        transition: "background-color 120ms, color 120ms",
        whiteSpace: "nowrap",
      }}
    >
      {label}
    </button>
  );
}

export default function SettingsPage() {
  const t = useT();
  const { lang, setLang } = useLang();

  return (
    <div style={{ display: "flex", flexDirection: "column", minHeight: "100%" }}>
      <h1 style={{ fontSize: "var(--font-h1)", fontWeight: "bold", color: "var(--text-heading)", margin: 0, marginBottom: 40 }}>
        {t("settings.title")}
      </h1>

      <section style={{ display: "flex", flexDirection: "column", gap: 14 }}>
        <h2 style={{ fontSize: "var(--font-h2)", fontWeight: 600, color: "var(--text-heading)", margin: 0 }}>
          {t("settings.language")}
        </h2>

        <div style={{ display: "flex", alignItems: "center", gap: 10, flexWrap: "wrap" }}>
          <span style={{ fontSize: "var(--font-h3)", color: "var(--text-caption)" }}>
            {t("settings.interfaceLanguage")}
          </span>

          {/* 分段胶囊开关。语言名一律用它自己那门语言书写，不进词典——
              用户看不懂当前界面语言时，也得能认出自己要的那一项。
              同 SettingsPage.qml:60-61 的约定。 */}
          <div
            role="radiogroup"
            aria-label={t("settings.language")}
            style={{
              display: "inline-flex",
              gap: 2,
              padding: 3,
              height: 36,
              alignItems: "center",
              borderRadius: 8,
              background: "var(--bg-gray)",
              border: "1px solid var(--border)",
            }}
          >
            {LANGS.map((item) => (
              <LanguageOption
                key={item.code}
                code={item.code}
                label={item.label}
                selected={lang === item.code}
                onSelect={setLang}
              />
            ))}
          </div>
        </div>

        <p style={{ fontSize: "var(--font-caption)", color: "var(--text-caption)", margin: 0 }}>
          {t("settings.languageHint")}
        </p>
      </section>
    </div>
  );
}
