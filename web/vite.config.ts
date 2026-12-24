import { defineConfig } from "vite";

export default defineConfig({
  // Relative links, so the site works under any folder, as on GitHub Pages.
  base: "./",
  worker: { format: "es" },
  // The example circuits come from ../validation.
  server: { fs: { allow: [".."] } },
});
