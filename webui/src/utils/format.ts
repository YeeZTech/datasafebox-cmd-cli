/**
 * 字节数 → 人类可读大小（如 "12MB"/"1.1GB"）。
 *
 * 只在前端**自己算出**的字节数上使用（如作业进度里的 processed/total）。凡是后端
 * 已经给了 sizeText 的地方（目录项、块设备）一律直接用后端的文案——同一个容量在
 * 三个页面各算一遍，就会出现三套舍入规则。
 */
export function formatBytes(bytes: number): string {
  if (!bytes || bytes <= 0) return "0B";
  const units = ["B", "KB", "MB", "GB", "TB"];
  let value = bytes;
  let unitIndex = 0;
  while (value >= 1024 && unitIndex < units.length - 1) {
    value /= 1024;
    unitIndex += 1;
  }
  const formatted = unitIndex === 0 || value >= 10 ? Math.round(value).toString() : value.toFixed(1);
  return `${formatted}${units[unitIndex]}`;
}

/**
 * 固定字符数中间截断（如 "A178…0065"），用于表格里容易挤爆列宽的 ID/名称。
 * 与 Qt 端 CenteredTooltipText._fixedMiddleTruncate 同一套规则：全角字符记 2、
 * 半角记 1，保留头尾各 beforeChars/afterChars 个显示单位，其余折叠成一个省略号，
 * 以便同一条 ID 在两端都能截出可辨识的样子。
 */
export function truncateMiddle(value: string, beforeChars = 4, afterChars = 4): string {
  const charUnits = (s: string) => {
    let w = 0;
    for (let i = 0; i < s.length; i++) w += s.charCodeAt(i) > 127 ? 2 : 1;
    return w;
  };
  if (charUnits(value) <= beforeChars + afterChars) return value;

  let w = 0, i = 0;
  while (i < value.length) {
    const cw = value.charCodeAt(i) > 127 ? 2 : 1;
    if (w + cw > beforeChars) break;
    w += cw;
    i++;
  }
  const head = value.slice(0, i);

  w = 0;
  let j = value.length - 1;
  while (j >= 0) {
    const cw = value.charCodeAt(j) > 127 ? 2 : 1;
    if (w + cw > afterChars) break;
    w += cw;
    j--;
  }
  return `${head}…${value.slice(j + 1)}`;
}
