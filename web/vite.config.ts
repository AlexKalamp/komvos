import { defineConfig } from "vite";
import { writeServiceWorker } from "./offline/build.mjs";

export default defineConfig({
  // Relative links, so the site works under any folder, as on GitHub Pages.
  base: "./",
  worker: { format: "es" },
  plugins: [{
    name: "komvos-offline",
    apply: "build",
    // After every file is written, because the service worker lists them all.
    writeBundle: { order: "post", sequential: true, handler: ({ dir }) => writeServiceWorker(dir!) },
  }],
  // The example circuits come from ../validation.
  server: { fs: { allow: [".."] } },
});
