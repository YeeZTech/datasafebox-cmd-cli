import { defineConfig } from "vite";
import react from "@vitejs/plugin-react";

// 构建产物由 dvwebd 直接托管（--static-root），因此 base 用相对路径。
// 开发期把 /api 代理到本机网关，前端可用 Vite 热更新而无需重新构建。
export default defineConfig({
  plugins: [react()],
  // history 路由必须用绝对 base：SPA 深链回退到 index.html 后，相对路径会把
  // ./assets 解析到当前子路由下（/domains/assets/...）而 404。
  base: "/",
  build: { outDir: "dist", emptyOutDir: true },
  server: {
    proxy: {
      "/api": {
        target: process.env.DVWEBD_ORIGIN ?? "http://127.0.0.1:8080",
        changeOrigin: false,
      },
    },
  },
});
