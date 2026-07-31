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
