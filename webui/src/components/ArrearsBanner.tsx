import type { ArrearsOverview } from "../api/client";
import { walletUrl } from "../config/appLinks";

/**
 * 账号欠费/停服提示条，对应桌面客户端 main.qml 的 arrearsAlertPopup
 * （qml/main.qml:1396-1487）：不可关闭，登录后一旦命中就一直挂在主内容区顶部。
 *
 * 与桌面端唯一的实现差异：那边是 Overlay 上的悬浮 Popup，得靠 contentTopOffset
 * 逐页补 topMargin 才不遮内容；这里直接放进正常文档流，视觉结果一致但不用手算偏移。
 *
 * 文案取自 translations/qml_zh_cn.ts:2230-2236，一字不改。停服优先于欠费——
 * isPaused 为真时 isArrears 必然也为真（余额已是负数），先说更严重的那件事。
 */

const BILL_LINK_TEXT = "我的账单";

function messageFor(arrears: ArrearsOverview): [string, string] | null {
  if (arrears.isPaused) {
    return ['您的账户已暂停，相关功能不可用。请尽快在"', '"中充值以确保业务连续性。'];
  }
  if (arrears.isArrears) {
    return ['您的账户已欠费，相关服务即将暂停。请尽快在"', '"中充值，以确保业务连续性。'];
  }
  return null;
}

export default function ArrearsBanner({ arrears, env }: {
  arrears: ArrearsOverview | null;
  env: string | undefined;
}) {
  const parts = arrears ? messageFor(arrears) : null;
  if (!parts) return null;
  const [before, after] = parts;

  return (
    <div
      role="alert"
      style={{
        display: "flex",
        alignItems: "center",
        gap: 8,
        padding: "10px 16px",
        // 自带外边距：提示条挂在 main 的内容容器之外（App.tsx），左右对齐各页面
        // 32px 的内边距，下方留 16px 与页面首行拉开距离。
        margin: "32px 32px 16px",
        background: "#fff0f0",
        border: "1px solid #fca5a5",
        borderRadius: 8,
        color: "#b91c1c",
        fontSize: "var(--font-caption)",
        lineHeight: 1.5,
      }}
    >
      {/* 描边圆形警告图标，与 Qt 端同款（纯边框 + 居中感叹号，不用实心图标） */}
      <span
        aria-hidden
        style={{
          flexShrink: 0,
          width: 20,
          height: 20,
          borderRadius: "50%",
          border: "1.5px solid #b91c1c",
          display: "inline-flex",
          alignItems: "center",
          justifyContent: "center",
          fontWeight: "bold",
          lineHeight: 1,
        }}
      >!</span>
      <span>
        {before}
        <a
          href={walletUrl(env)}
          target="_blank"
          rel="noopener noreferrer"
          style={{ color: "#b91c1c", textDecoration: "underline" }}
        >{BILL_LINK_TEXT}</a>
        {after}
      </span>
    </div>
  );
}
