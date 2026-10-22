// Render the production start-progress JSX without starting the app or services.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";
import { runInNewContext } from "node:vm";
import React from "react";
import { renderToStaticMarkup } from "react-dom/server";
import ts from "typescript";

const require = createRequire(import.meta.url);
const source = readFileSync(new URL("../src/pages/InstanceDetailPage.tsx", import.meta.url), "utf8");
const page = ts.createSourceFile("InstanceDetailPage.tsx", source, ts.ScriptTarget.Latest, true, ts.ScriptKind.TSX);
const progressBlocks = [];
function visit(node) {
  if (ts.isJsxExpression(node) && node.expression && ts.isBinaryExpression(node.expression) &&
      node.expression.operatorToken.kind === ts.SyntaxKind.AmpersandAmpersandToken &&
      node.expression.left.getText(page) === "watching") {
    progressBlocks.push(node.expression.right.getText(page));
  }
  ts.forEachChild(node, visit);
}
visit(page);
assert.equal(progressBlocks.length, 1, "expected one authorized-instance start-progress block");

function evaluate(source, fileName) {
  const exports = {};
  const result = ts.transpileModule(source, {
    fileName,
    compilerOptions: { module: ts.ModuleKind.CommonJS, jsx: ts.JsxEmit.ReactJSX, target: ts.ScriptTarget.ES2020 },
  });
  runInNewContext(result.outputText, {
    exports, require,
    Card: ({ children }) => React.createElement("section", null, children),
  }, { filename: fileName });
  return exports;
}
const { render } = evaluate(`export function render(instance, status, t) { return ${progressBlocks[0]}; }`, "progress.tsx");
let cases = 0;
for (const lang of ["zh", "en"]) {
  const dictionary = evaluate(readFileSync(new URL(`../src/i18n/${lang}.ts`, import.meta.url), "utf8"), `${lang}.ts`)[lang];
  const t = (key, params = {}) => {
    assert.equal(typeof dictionary[key], "string", `missing ${lang} translation: ${key}`);
    return dictionary[key].replace(/\{(\w+)\}/g, (_, name) => String(params[name]));
  };
  for (const storageMode of ["directory", "encrypted_device", undefined]) {
    for (const running of [false, true]) {
      const path = "/temporary/instance-root";
      const html = renderToStaticMarkup(render({ storageMode, mounted: storageMode !== "directory", accessActive: running }, { running, mountPoint: path }, t));
      const mounted = t("instance.mountedAt", { path });
      if (storageMode === "directory") {
        assert.ok(!html.includes(mounted), `${lang}: a directory must never claim to be mounted`);
        if (running) assert.ok(html.includes(t("instance.directoryActiveAt", { path })));
        else assert.ok(!html.includes(path), `${lang}: do not claim active-at-root while stopped`);
      } else {
        assert.ok(html.includes(mounted), `${lang}: preserve encrypted-device mount wording`);
      }
      cases++;
    }
  }
  const html = renderToStaticMarkup(render({ storageMode: "directory" }, null, t));
  assert.ok(html.includes(t("instance.waitingRunning")));
  assert.ok(!html.includes("undefined"));
  cases++;
}
console.log(`directory start-progress regression: ${cases} rendering cases passed`);
