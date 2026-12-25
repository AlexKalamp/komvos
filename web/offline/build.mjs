// Writes the service worker for a finished build.
import { createHash } from "node:crypto";
import { readdirSync, readFileSync, writeFileSync } from "node:fs";
import { join, sep } from "node:path";

// Fonts in the older format are never used by a browser that has service workers.
const skip = /^(sw\.js|barlow-font-license\.txt|.*\.woff)$/;

/** @param {string} folder the finished site */
export function writeServiceWorker(folder) {
  const files = Object.fromEntries(readdirSync(folder, { recursive: true, withFileTypes: true })
    .filter((entry) => entry.isFile())
    .map((entry) => join(entry.parentPath, entry.name).slice(join(folder, sep).length).split(sep).join("/"))
    .filter((path) => !skip.test(path))
    .sort()
    .map((path) => [path, `sha256-${createHash("sha256").update(readFileSync(join(folder, path))).digest("base64")}`]));
  const source = readFileSync(new URL("./service-worker.js", import.meta.url), "utf8");
  const list = JSON.stringify(files, null, 1);
  const version = createHash("sha256").update(list).update(source).digest("hex").slice(0, 12);
  writeFileSync(join(folder, "sw.js"), `const VERSION = "${version}";\nconst FILES = ${list};\n\n${source}`);
}
