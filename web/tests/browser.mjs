// Opens the built site in the installed Chrome and uses it like a person would.
// Run "npm run build" first.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { chromium } from "playwright-core";
import { preview } from "vite";

// Served from a subfolder, as GitHub Pages does.
const server = await preview({ base: "/komvos/", preview: { port: 4179 } });
const url = "http://localhost:4179/komvos/";
const browser = await chromium.launch({ channel: "chrome" });
const shots = process.env.SCREENSHOTS;
const problems = [];

/** A new visitor: empty storage, one page, and helpers to use it. */
async function visit({ width = 1200, height = 760, link = url, options = {}, prepare = async () => {} } = {}) {
  const context = await browser.newContext({ viewport: { width, height }, permissions: ["clipboard-read", "clipboard-write"], ...options });
  const page = await context.newPage();
  page.setDefaultTimeout(5000);
  page.on("pageerror", (error) => problems.push(String(error)));
  page.on("console", (message) => message.type() === "error" && problems.push(message.text()));
  page.on("response", (response) => response.status() >= 400 && problems.push(`${response.status()}: ${response.url()}`));
  await prepare(page);
  await page.goto(link);
  await page.locator("#status p").first().waitFor();
  const at = (x, y) => page.evaluate(([gx, gy]) => {
    const canvas = document.getElementById("canvas");
    const p = new DOMPoint(gx * 20, gy * 20).matrixTransform(canvas.getScreenCTM());
    return [p.x, p.y];
  }, [x, y]);
  const click = async (x, y) => page.mouse.click(...await at(x, y));
  const drag = async (from, to) => {
    await page.mouse.move(...await at(...from));
    const target = await at(...to);
    await page.mouse.down();
    await page.mouse.move(...target, { steps: 8 });
    await page.mouse.up();
  };
  const says = (text) => page.locator("#status", { hasText: text }).waitFor();
  const reading = (term) => page.locator("#panel dt", { hasText: term }).locator("xpath=following-sibling::dd[1]").textContent();
  const example = async (name) => {
    await page.getByRole("button", { name: "Examples" }).click();
    await page.getByRole("button", { name }).click();
  };
  const part = (name) => page.locator(`[data-part="${name}"]`);
  return { context, page, at, click, drag, says, reading, example, part };
}

const checks = {
  async "a first visit shows a solved example"() {
    const { page, says, part, reading } = await visit();
    await says("Solved.");
    await part("R5").click();
    assert.equal(await reading("Current, left to right"), "129.032 µA");
    assert.equal(await reading("Voltage across"), "645.161 mV");
    if (shots) await page.screenshot({ path: `${shots}/m3-light.png` });
  },

  async "drawing a divider from nothing, with mouse and keys"() {
    const { page, click, says, example, part, reading } = await visit();
    await example("Blank circuit");
    await says("Choose a part");
    await page.keyboard.press("v");
    await click(-5, 0);
    await page.keyboard.press("r");
    await page.keyboard.press("Space"); // turn it upright
    await click(3, -3);
    await click(3, 3);
    await page.keyboard.press("w");
    await click(-5, -2); // V1 + to the top of R1, with one corner
    await click(3, -5);
    await click(3, -1); // R1 to R2
    await click(3, 1);
    await click(3, 5); // R2 back to V1, by way of a corner on the empty grid
    await click(-5, 5);
    await click(-5, 2);
    await says("Press Run");
    await page.getByRole("button", { name: "Run" }).click();
    await says("The circuit has no ground.");
    assert.equal(await page.locator(".volts").count(), 0);
    await page.keyboard.press("g");
    await click(-1, 5); // onto the lower wire
    await says("Solved."); // still live, so no second Run
    await page.keyboard.press("Escape");
    await part("R2").click();
    assert.equal(await reading("Voltage across"), "2.5 V");
    // Results follow typing.
    await page.locator("#value").fill("3 kΩ");
    await page.locator("#panel dd", { hasText: "3.75 V" }).waitFor();
    // An unusable value is explained, and the last good one stays.
    await page.locator("#value").fill("4k7");
    await page.getByText("Use a number such as").waitFor();
    assert.equal(await reading("Voltage across"), "3.75 V");
    await page.locator("#value").fill("5M");
    await page.getByText("Read as 5 mΩ. For mega, type meg.").waitFor();
    await page.keyboard.press("Enter");
    await page.getByRole("button", { name: "Undo" }).click(); // one step for all that typing
    await page.locator("#panel dd", { hasText: "2.5 V" }).waitFor();
  },

  async "drawing with the keyboard alone"() {
    const { page, says, example, part } = await visit();
    await example("Blank circuit");
    await page.locator("#canvas").focus();
    const press = async (...keys) => { for (const key of keys) await page.keyboard.press(key); };
    await press("i", "ArrowRight", "ArrowLeft", "Enter", "r", "Space");
    await press(...Array(4).fill("ArrowRight"), "Enter");
    assert.equal(await part("R1").count(), 1);
    await press("w", "ArrowUp", "ArrowUp", "Enter", ...Array(4).fill("ArrowLeft"), "Enter");
    await press(...Array(4).fill("ArrowDown"), "Enter", ...Array(4).fill("ArrowRight"), "Enter");
    await press("g", "Enter", "Escape", "Control+Enter");
    await says("Solved.");
  },

  async "moving a part keeps it wired, and undo puts it back"() {
    const { page, drag, says, part } = await visit();
    await says("Solved.");
    const before = await page.locator("#canvas .w").count();
    await drag([12, 5], [12, 8]);
    await says("Solved.");
    await part("R5").click();
    await page.locator("#panel dd", { hasText: "129.032 µA" }).waitFor();
    assert.notEqual(await page.locator("#canvas .w").count(), before);
    await page.locator("#canvas").focus();
    await page.keyboard.press("Control+z");
    assert.equal(await page.locator("#canvas .w").count(), before);
    await page.keyboard.press("Control+Shift+z");
    assert.notEqual(await page.locator("#canvas .w").count(), before);
  },

  async "deleting a wire that breaks the circuit removes the results"() {
    const { page, click, says, example } = await visit();
    await example("Current source, three resistors");
    await says("Solved.");
    await click(3, 0); // the wire from I1
    await page.keyboard.press("Delete");
    await says("no path to ground except through a current source");
    assert.equal(await page.locator(".volts, .flow").count(), 0);
    await page.keyboard.press("Control+z");
    await says("Solved.");
  },

  async "a mistake is explained and marked on the drawing"() {
    const { page, says, example } = await visit();
    await example("Mistake: sources in parallel");
    await says("V1, V2 form a loop");
    assert.equal(await page.locator("#status.bad").count(), 1);
    assert.equal(await page.locator('[data-part="V1"] [style*="--bad"]').count() > 0, true);
    assert.equal(await page.locator('[data-part="R1"] [style*="--bad"]').count(), 0);
    if (shots) await page.screenshot({ path: `${shots}/m3-mistake.png` });
  },

  async "the circuit is still there after closing the page"() {
    const { context, page, part } = await visit();
    await part("R5").click();
    await page.locator("#value").fill("7k");
    await page.locator("#title").fill("Mine <b>&");
    await page.close();
    const again = await context.newPage();
    again.setDefaultTimeout(5000);
    await again.goto(url);
    await again.locator('[data-part="R5"][aria-label*="7 kΩ"]').waitFor();
    assert.equal(await again.locator("#title").inputValue(), "Mine <b>&");
  },

  async "a link carries the circuit and leaves your own alone"() {
    const { page, example, says } = await visit();
    await example("4-bit R-2R ladder");
    await says("Solved.");
    if (shots) await page.screenshot({ path: `${shots}/m3-ladder.png` });
    await page.getByRole("button", { name: "Share" }).click();
    await page.locator("#share-note", { hasText: "whole circuit" }).waitFor();
    await page.getByRole("button", { name: "Copy link" }).click();
    await page.getByRole("button", { name: "Copied" }).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/m3-share.png` });
    const link = await page.evaluate(() => navigator.clipboard.readText());
    assert.match(link, /^http:\/\/localhost:4179\/komvos\/#c=[\w-]+$/);

    const friend = await visit();
    await friend.part("R5").click();
    await friend.page.locator("#value").fill("7k");
    await friend.page.locator("#value").blur();
    await friend.page.goto(link);
    await friend.part("RB3").waitFor();
    await friend.says("Solved.");
    await friend.page.goto(url + "?again");
    await friend.page.locator('[data-part="R5"][aria-label*="7 kΩ"]').waitFor();
    await friend.page.goto(`${url}#c=broken`);
    await friend.says("This link is damaged");
  },

  async "files can be downloaded and opened again"() {
    const { page, example, says, part } = await visit();
    await example("Voltage divider");
    const save = async (name) => {
      if (!(await page.locator("#share").isVisible())) await page.getByRole("button", { name: "Share" }).click();
      const [file] = await Promise.all([page.waitForEvent("download"), page.getByRole("button", { name }).click()]);
      return { name: file.suggestedFilename(), path: await file.path() };
    };
    const netlist = await save("Download netlist for SPICE");
    assert.equal(readFileSync(netlist.path, "utf8"), "* Voltage divider\nV1 n1 0 10\nR1 n1 n2 1k\nR2 n2 0 3k\n.end\n");
    const circuit = await save("Download circuit");
    assert.equal(circuit.name, "voltage-divider.komvos.json");
    await page.keyboard.press("Escape");
    await example("Blank circuit");
    await page.locator("#file").setInputFiles(circuit.path);
    await part("R2").waitFor();
    await says("Solved.");
    await page.locator("#file").setInputFiles({ name: "x.json", mimeType: "application/json", buffer: Buffer.from("{}") });
    await says("This is not a Komvos circuit.");
    await part("R2").waitFor();
  },

  async "a slow start can be cancelled, and the next run works"() {
    let release;
    const held = new Promise((resolve) => (release = resolve));
    const { page, says } = await visit({
      prepare: (p) => p.route("**/*.wasm", async (route) => { await held; await route.continue().catch(() => {}); }),
    });
    await page.getByRole("button", { name: "Cancel" }).click();
    await says("Press Run");
    release();
    await page.getByRole("button", { name: "Run" }).click();
    await says("Solved.");
  },

  async "a phone can open and run a circuit, but not change the drawing"() {
    const { page, says, part, drag } = await visit({ width: 360, height: 740, options: { hasTouch: true, colorScheme: "dark" } });
    await says("Solved.");
    assert.equal(await page.locator("#tools").isVisible(), false);
    const place = () => part("R5").locator("rect").getAttribute("x");
    const before = await place();
    await drag([12, 5], [12, 8]);
    assert.equal(await place(), before);
    await part("R5").tap();
    await page.locator("#panel h2", { hasText: "R5" }).waitFor();
    const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
    assert.ok(overflow <= 0, `page is ${overflow}px too wide`);
    if (shots) await page.screenshot({ path: `${shots}/m3-phone.png` });
  },
};

let failed = 0;
try {
  // Each check is a separate visitor, so several can run at once.
  const queue = Object.entries(checks);
  await Promise.all(Array.from({ length: 4 }, async () => {
    for (let next = queue.shift(); next; next = queue.shift()) {
      const [name, check] = next;
      try {
        await check();
        console.log(`ok: ${name}`);
      } catch (error) {
        ++failed;
        console.log(`FAILED: ${name}\n  ${String(error.stack).split("\n").filter((l) => !l.includes("node_modules")).slice(0, 14).join("\n  ")}`);
      }
    }
  }));
  if (problems.length > 0) {
    ++failed;
    console.log("FAILED: errors in the console\n  " + problems.join("\n  "));
  } else console.log("ok: no errors in the console");
} finally {
  await browser.close();
  await server.close();
}
process.exitCode = failed ? 1 : 0;
