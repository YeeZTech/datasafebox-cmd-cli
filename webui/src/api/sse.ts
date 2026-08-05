// EventSource 的重连治理。
//
// 浏览器对 EventSource 的默认行为是**无限次**自动重连（约每 3s 一次，无退避）。
// 服务端一旦繁忙、重启或达到长连接上限，每个开着的页面都会变成一台稳定的重连
// 打桩机：本来只是"慢"的服务会被这些重试彻底压死，而且服务端每接一次都要重新
// 走一遍鉴权。给它一个上限，超过就彻底关掉，用户刷新页面即可重来。

/** 连续失败多少次后放弃重连。 */
const kMaxStreamRetries = 5;

export interface StreamRetryOptions {
  /** 每次连接出错时调用（包含仍会自动重试的那些）。 */
  onError?: () => void;
  /** 放弃重连、连接已彻底关闭时调用。 */
  onGiveUp?: () => void;
}

/**
 * 给 EventSource 装上重连上限，返回可直接用作 useEffect 清理函数的 closer。
 *
 * onerror 并不区分"连不上"与"连上后断了"，因此这里以 onopen 作为成功信号把
 * 计数清零：偶发的一次断开不消耗配额，只有**连续**失败才会触发放弃。
 */
export function limitStreamRetries(source: EventSource, opts?: StreamRetryOptions): () => void {
  let failures = 0;

  source.onopen = () => {
    failures = 0;
  };

  source.onerror = () => {
    opts?.onError?.();
    // CLOSED 表示浏览器（或我们自己）已经关闭连接，不会再重连，无需计数。
    if (source.readyState === EventSource.CLOSED) {
      opts?.onGiveUp?.();
      return;
    }
    failures += 1;
    if (failures >= kMaxStreamRetries) {
      source.close();
      opts?.onGiveUp?.();
    }
  };

  return () => source.close();
}
