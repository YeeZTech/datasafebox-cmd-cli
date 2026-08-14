// 扫出**非注释位置**残留的中文字面量。
//
// 存在的理由：漏译分两种，tsc 只拦得住一种。en.ts 少一个键会编译失败（它的类型是
// Record<MsgKey, string>），但"某处 JSX 还硬编码着中文、压根没走 t()"编译器是看不见的
// ——那种界面切到英文后会中英混杂。改造前这里有 660 处，改完应当归零。
//
// 由 `npm run build` 在 tsc 之前调用；也可以单独跑 `node scripts/check-i18n.mjs`。

import { readFileSync, readdirSync, statSync } from "node:fs";
import { join, relative } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(fileURLToPath(new URL(".", import.meta.url)), "..");
const srcDir = join(root, "src");

const CJK = /[\u4e00-\u9fff]/;

/**
 * 允许保留中文的位置。每条都得有理由——这张表变长就说明有人在绕开 i18n。
 */
const ALLOW = [
  // 词典本身。zh.ts 是中文的家，en.ts 里的 ICP/公网安备号是备案原文，按规定不译。
  { file: /^src\/i18n\/(zh|en)\.ts$/ },
  // 语言选项标签：语言名用它自己那门语言书写，刻意不进词典。
  // 同桌面端 SettingsPage.qml:60-61 的约定。
  { file: /^src\/i18n\/index\.tsx$/, line: /简体中文/ },
  // 安全域名允许含中文，这是**数据规则**，与界面语言无关。
  { file: /^src\/pages\/DomainCreatePage\.tsx$/, line: /A-Za-z0-9_/ },
  // 资源文件名（产品 logo）。不可见于界面，改名的收益不抵改动面。
  { line: /^\s*import .* from "[^"]*\.(png|svg|jpg)";?$/ },
];

/** 去掉块注释与行尾行注释，避免把中文注释当成漏译。 */
function stripComments(source) {
  const withoutBlocks = source.replace(/\/\*[\s\S]*?\*\//g, (m) => m.replace(/[^\n]/g, " "));
  return withoutBlocks
    .split("\n")
    .map((line) => {
      // 简易处理：只在行首缩进后紧跟 // 时整行判为注释，或去掉不在字符串内的行尾注释。
      const trimmed = line.trimStart();
      if (trimmed.startsWith("//")) return "";
      const idx = findLineCommentStart(line);
      return idx === -1 ? line : line.slice(0, idx);
    })
    .join("\n");
}

/** 找到不在字符串/模板串里的 `//` 位置；找不到返回 -1。 */
function findLineCommentStart(line) {
  let quote = null;
  for (let i = 0; i < line.length; i++) {
    const ch = line[i];
    if (quote) {
      if (ch === "\\") i++;
      else if (ch === quote) quote = null;
      continue;
    }
    if (ch === '"' || ch === "'" || ch === "`") { quote = ch; continue; }
    if (ch === "/" && line[i + 1] === "/") return i;
  }
  return -1;
}

function walk(dir, out = []) {
  for (const entry of readdirSync(dir)) {
    const full = join(dir, entry);
    if (statSync(full).isDirectory()) walk(full, out);
    else if (/\.(ts|tsx)$/.test(entry)) out.push(full);
  }
  return out;
}

const findings = [];
for (const file of walk(srcDir)) {
  const rel = relative(root, file).split("\\").join("/");
  if (ALLOW.some((rule) => rule.file?.test(rel) && !rule.line)) continue;
  const lines = stripComments(readFileSync(file, "utf8")).split("\n");
  lines.forEach((line, i) => {
    if (!CJK.test(line)) return;
    const allowed = ALLOW.some((rule) =>
      (!rule.file || rule.file.test(rel)) && rule.line?.test(line));
    if (!allowed) findings.push(`${rel}:${i + 1}  ${line.trim()}`);
  });
}

if (findings.length > 0) {
  console.error(`发现 ${findings.length} 处未走 i18n 的中文字面量：\n`);
  for (const f of findings) console.error("  " + f);
  console.error("\n请把它们移进 src/i18n/zh.ts 并用 t() 取用（确属例外的加进本脚本的 ALLOW）。");
  process.exit(1);
}

// ---- 占位符一致性 ----
//
// tsc 保证 en.ts 不缺键，但保证不了 zh 写着 "共 {count} 条"、en 写成 "All items"
// ——那种漏译不会报错，只会让英文界面**静默丢掉一个数字**。这里逐条比对占位符集合。

/** 从词典源码里粗解析出 key → 文案。值可能换行，但都是单条字符串字面量。 */
function parseDict(path) {
  const source = readFileSync(path, "utf8");
  const dict = new Map();
  const re = /"([\w.]+)":\s*("(?:[^"\\]|\\.)*")/g;
  let m;
  while ((m = re.exec(source)) !== null) dict.set(m[1], JSON.parse(m[2]));
  return dict;
}

function placeholders(text) {
  return new Set(Array.from(text.matchAll(/\{(\w+)\}/g), (m) => m[1]));
}

const zh = parseDict(join(srcDir, "i18n/zh.ts"));
const en = parseDict(join(srcDir, "i18n/en.ts"));
const mismatches = [];
for (const [key, zhText] of zh) {
  const enText = en.get(key);
  if (enText === undefined) continue;  // 缺键交给 tsc 报，这里只管占位符
  const a = placeholders(zhText);
  const b = placeholders(enText);
  const missing = [...a].filter((p) => !b.has(p));
  const extra = [...b].filter((p) => !a.has(p));
  if (missing.length || extra.length) {
    mismatches.push(`${key}  zh={${[...a].join(",")}}  en={${[...b].join(",")}}`);
  }
}

if (mismatches.length > 0) {
  console.error(`发现 ${mismatches.length} 条中英占位符不一致：\n`);
  for (const m of mismatches) console.error("  " + m);
  console.error("\n占位符不匹配会让某一种语言静默丢掉变量内容。");
  process.exit(1);
}

console.log(`check-i18n: 未发现残留的中文字面量；${zh.size} 条词条占位符一致。`);
