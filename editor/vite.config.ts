import { svelte } from "@sveltejs/vite-plugin-svelte";
import { defineConfig } from "vitest/config";

export default defineConfig({
  plugins: [svelte()],
  // Relative asset paths: the build is loaded from disk by WKWebView (macOS) and WebView2 (Windows).
  base: "./",
  // Strings and board profiles live outside this folder (../i18n, ../boards).
  server: { fs: { allow: [".."] } },
  // The icon library (Lucide) is one lazily loaded chunk of about 0.9 MB, read from disk only when it is opened.
  build: { chunkSizeWarningLimit: 1000 },
  test: { include: ["src/**/*.test.ts"] },
  // Component tests mount real components, which need Svelte's browser build.
  resolve: process.env.VITEST ? { conditions: ["browser"] } : undefined,
});
