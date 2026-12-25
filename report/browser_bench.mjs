// Runs komvos_bench in the installed Chrome, in a Web Worker as on the site.
// Reads jobs as JSON from standard input and prints their results. Used by measure.py.
import { createServer } from "node:http";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";

const { chromium } = createRequire(new URL("../web/package.json", import.meta.url))("playwright-core");
const jobs = JSON.parse(readFileSync(0, "utf8"));
const files = {
  "/": ["text/html", "<!doctype html><title>Benchmark</title>"],
  "/worker.mjs": ["text/javascript", `
    import create from "./komvos_bench.mjs";
    const bench = await create();
    onmessage = ({ data }) => postMessage(data.netlist === undefined
      ? bench.benchEquations(data.kind, data.size, data.method)
      : bench.benchRun(data.netlist, data.method));
    postMessage("ready");`],
  "/komvos_bench.mjs": ["text/javascript", readFileSync(new URL("../build-wasm/komvos_bench.mjs", import.meta.url))],
  "/komvos_bench.wasm": ["application/wasm", readFileSync(new URL("../build-wasm/komvos_bench.wasm", import.meta.url))],
};
const server = createServer((request, response) => {
  const file = files[request.url];
  response.writeHead(file ? 200 : 404, { "content-type": file?.[0] ?? "text/plain" }).end(file?.[1]);
});
await new Promise((ready) => server.listen(0, "127.0.0.1", ready));

const browser = await chromium.launch({ channel: "chrome" });
try {
  const page = await browser.newPage();
  page.setDefaultTimeout(120_000);
  await page.goto(`http://127.0.0.1:${server.address().port}/`);
  const results = await page.evaluate(async (jobs) => {
    const worker = new Worker("/worker.mjs", { type: "module" });
    const answer = () => new Promise((resolve, reject) => {
      worker.onmessage = ({ data }) => resolve(data);
      worker.onerror = (event) => reject(new Error(event.message || "the worker failed"));
    });
    await answer();
    // One compiled copy for all jobs. Its first calls run in a slower version of
    // the code while Chrome optimises it, so let it settle before measuring.
    for (let i = 0; i < 2; i++)
      for (const job of jobs) {
        worker.postMessage(job);
        await answer();
      }
    const out = [];
    for (const job of jobs) {
      worker.postMessage(job);
      out.push(JSON.parse(await answer()));
    }
    return out;
  }, jobs);
  console.log(JSON.stringify({ browser: `Chrome ${browser.version()}`, results }));
} finally {
  await browser.close();
  server.close();
}
