// Opens the built site without a connection, and moves it to a new version.
// Run "npm run build" first.
import assert from "node:assert/strict";
import { cpSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { createServer } from "node:http";
import { tmpdir } from "node:os";
import { extname, join } from "node:path";
import { chromium } from "playwright-core";
import { writeServiceWorker } from "../offline/build.mjs";

const built = new URL("../dist", import.meta.url).pathname;
const work = mkdtempSync(join(tmpdir(), "komvos-offline-"));
const browser = await chromium.launch({ channel: "chrome" });
const shots = process.env.SCREENSHOTS;
const types = { ".html": "text/html", ".js": "text/javascript", ".css": "text/css", ".wasm": "application/wasm", ".svg": "image/svg+xml",
  ".png": "image/png", ".woff2": "font/woff2", ".webmanifest": "application/manifest+json" };

/** A copy of the site that calls itself something else, with new file names as after a real change. */
function version(name) {
  const folder = join(work, name);
  cpSync(built, folder, { recursive: true });
  const html = readFileSync(join(folder, "index.html"), "utf8");
  const script = /assets\/(index-[\w-]+)\.js/.exec(html)[1];
  const code = readFileSync(join(folder, `assets/${script}.js`), "utf8");
  const worker = /worker-[\w-]+\.js/.exec(code)[0];
  cpSync(join(folder, "assets", worker), join(folder, "assets", `worker-${name}.js`));
  rmSync(join(folder, "assets", worker));
  writeFileSync(join(folder, `assets/index-${name}.js`), code.replaceAll(worker, `worker-${name}.js`));
  rmSync(join(folder, `assets/${script}.js`));
  writeFileSync(join(folder, "index.html"), html.replace(script, `index-${name}`).replace("<html", `<html data-version="${name}"`));
  writeServiceWorker(folder);
  return folder;
}
const one = version("one"), two = version("two"), three = version("three");
// While version two is being published: its list of files, but the old page.
const mixed = join(work, "mixed");
cpSync(two, mixed, { recursive: true });
cpSync(join(one, "index.html"), join(mixed, "index.html"));

/** Serves a folder at /komvos/, as GitHub Pages does, until it is switched off. */
async function host(folder) {
  const site = { folder, url: "", missing: [], off: () => new Promise((done) => { server.close(done); server.closeAllConnections(); }) };
  const server = createServer((request, response) => {
    const path = decodeURIComponent(new URL(request.url, "http://x").pathname).replace(/^\/komvos\//, "") || "index.html";
    try {
      const body = readFileSync(join(site.folder, path));
      response.writeHead(200, { "content-type": types[extname(path)] ?? "text/plain", "cache-control": "max-age=600" }).end(body);
    } catch {
      site.missing.push(path);
      response.writeHead(404).end();
    }
  });
  await new Promise((ready) => server.listen(0, "127.0.0.1", ready));
  site.url = `http://127.0.0.1:${server.address().port}/komvos/`;
  return site;
}

async function visit(site, context) {
  context ??= await browser.newContext({ viewport: { width: 1100, height: 700 } });
  const page = await context.newPage();
  page.setDefaultTimeout(8000);
  await page.goto(site.url);
  await solved(page);
  return { context, page };
}
const solved = (page) => page.locator("#status", { hasText: "Solved" }).waitFor();
const saved = (page) => page.locator("#offline:not([hidden])").waitFor({ state: "attached" });
const example = async (page, name) => {
  await page.getByRole("button", { name: "Examples" }).click();
  await page.locator("#examples button", { hasText: new RegExp(`^${name}`) }).first().click();
  await solved(page);
};
const look = (page) => page.evaluate(async () => { await (await navigator.serviceWorker.ready).update().catch(() => {}); });
const caches = (page) => page.evaluate(async () => (await window.caches.keys()).filter((name) => name !== "komvos-state").length);
/** The link is compressed in the background, so it appears a moment after the menu. */
const sharedLink = async (page) => (await page.waitForFunction(() => document.getElementById("link").value)).jsonValue();
const running = (page) => page.locator("html").getAttribute("data-version");
const notice = (page) => page.getByRole("button", { name: "Load it" });

const checks = {
  async "works after one visit with the server switched off"() {
    const site = await host(one);
    const { context, page } = await visit(site);
    await saved(page);
    await page.close();
    await site.off();
    const again = (await visit(site, context)).page;
    await example(again, "Bridge rectifier"); // a transient
    await example(again, "Fifth-order radio filter"); // AC
    await again.getByRole("button", { name: "Show the maths" }).click(); // starts a second solver
    await again.locator("#maths", { hasText: "Current balance at" }).waitFor();
    const fonts = await again.evaluate(async () => { await document.fonts.ready; return [...document.fonts].some((f) => f.status === "loaded"); });
    assert.ok(fonts, "the typeface did not load");
    await again.getByRole("button", { name: "Share" }).click();
    assert.ok(await again.getByText("works offline").isVisible());
    if (shots) await again.screenshot({ path: `${shots}/m8-offline.png` });
    // A shared link opens too.
    const link = await sharedLink(again);
    const linked = await context.newPage();
    await linked.goto(link);
    await linked.locator("#status", { hasText: "Solved at" }).waitFor();
  },

  async "a new version waits, then loads with the circuit in place"() {
    const site = await host(one);
    const { context, page } = await visit(site);
    await saved(page);
    const other = (await visit(site, context)).page;
    await example(page, "Voltage divider");
    await example(other, "Half-wave rectifier"); // tabs share the saved circuit: this one was last
    site.folder = two;
    await look(page);
    await notice(page).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/m8-update.png` });
    assert.equal(await running(page), "one", "nothing changes without asking");
    await Promise.all([page.waitForEvent("load"), notice(page).click()]);
    assert.equal(await running(page), "two");
    await solved(page);
    assert.equal(await page.locator("#title").inputValue(), "Voltage divider");
    assert.equal(await notice(page).count(), 0);

    // The other tab still runs version one, whose files have left the server.
    assert.equal(await running(other), "one");
    await notice(other).waitFor();
    await other.getByRole("button", { name: "Show the maths" }).click(); // starts a solver from its old file
    await other.locator("#maths", { hasText: "Current balance at" }).waitFor();
    await Promise.all([other.waitForEvent("load"), notice(other).click()]);
    assert.equal(await running(other), "two");
    await solved(other);
    assert.equal(await other.locator("#title").inputValue(), "Half-wave rectifier");
    assert.deepEqual(site.missing.filter((path) => path !== "favicon.ico"), []);

    // Old versions do not pile up.
    site.folder = three;
    await look(page);
    await notice(page).waitFor();
    await Promise.all([page.waitForEvent("load"), notice(page).click()]);
    assert.equal(await running(page), "three");
    assert.equal(await caches(page), 2);
    await site.off();
  },

  async "a half-published version is not used"() {
    const site = await host(one);
    const { page } = await visit(site);
    await saved(page);
    site.folder = mixed;
    await look(page);
    await page.waitForFunction(async () => { const r = await navigator.serviceWorker.ready; return !r.installing && !r.waiting; });
    assert.equal(await notice(page).count(), 0);
    assert.equal(await caches(page), 1);
    await page.reload();
    await solved(page);
    assert.equal(await running(page), "one");
    // Once it is complete, it is offered.
    site.folder = two;
    await look(page);
    await notice(page).waitFor();
    await site.off();
  },

  async "a circuit from a link survives the update without replacing your own"() {
    const site = await host(one);
    const { context, page } = await visit(site);
    await saved(page);
    await example(page, "Resonance");
    await page.getByRole("button", { name: "Share" }).click();
    const link = await sharedLink(page);
    await page.keyboard.press("Escape");
    await example(page, "Voltage divider");
    const linked = await context.newPage();
    linked.setDefaultTimeout(8000);
    await linked.goto(link);
    await linked.locator("#status", { hasText: "Solved at" }).waitFor();
    site.folder = two;
    await look(linked);
    await Promise.all([linked.waitForEvent("load"), notice(linked).click()]);
    await linked.locator("#status", { hasText: "Solved at" }).waitFor();
    assert.equal(await linked.locator("#title").inputValue(), "Resonance");
    const own = (await visit(site, context)).page;
    assert.equal(await own.locator("#title").inputValue(), "Voltage divider");
    await site.off();
  },

  async "Chrome finds nothing that prevents installing"() {
    const site = await host(one);
    const { context, page } = await visit(site);
    await saved(page);
    const devtools = await context.newCDPSession(page);
    const { errors, data } = await devtools.send("Page.getAppManifest");
    assert.deepEqual(errors, []);
    const manifest = JSON.parse(data);
    for (const { src, sizes } of manifest.icons) {
      const size = await page.evaluate(async (url) => { const image = await createImageBitmap(await (await fetch(url)).blob()); return `${image.width}x${image.height}`; }, src);
      assert.equal(size, sizes, src);
    }
    const { installabilityErrors } = await devtools.send("Page.getInstallabilityErrors");
    // The check runs in a private window, where nothing can be installed.
    assert.deepEqual(installabilityErrors.map((e) => e.errorId).filter((id) => id !== "in-incognito"), []);
    await site.off();
  },

  async "the install button appears when the browser offers it"() {
    const site = await host(one);
    const { page } = await visit(site);
    await page.getByRole("button", { name: "Share" }).click();
    assert.equal(await page.locator("#install").isVisible(), false);
    await page.evaluate(() => {
      const offer = new Event("beforeinstallprompt", { cancelable: true });
      offer.prompt = async () => { window.asked = true; };
      window.dispatchEvent(offer);
    });
    await page.getByRole("button", { name: "Install as an app" }).click();
    assert.equal(await page.evaluate(() => window.asked), true);
    await page.locator("#install").waitFor({ state: "hidden" });
    await site.off();
  },
};

let failed = 0;
try {
  await Promise.all(Object.entries(checks).map(async ([name, check]) => {
    try {
      await check();
      console.log(`ok: ${name}`);
    } catch (error) {
      ++failed;
      console.log(`FAILED: ${name}\n  ${String(error.stack).split("\n").filter((l) => !l.includes("node_modules")).slice(0, 14).join("\n  ")}`);
    }
  }));
} finally {
  await browser.close();
  rmSync(work, { recursive: true });
}
process.exit(failed ? 1 : 0);
