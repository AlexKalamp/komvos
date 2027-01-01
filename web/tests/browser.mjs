// Opens the built site in the installed Chrome and uses it like a person would.
// Run "npm run build" first. Give a word to run only the checks with it in their name.
import assert from "node:assert/strict";
import { AsyncLocalStorage } from "node:async_hooks";
import { readFileSync } from "node:fs";
import { availableParallelism } from "node:os";
import { chromium } from "playwright-core";
import { preview } from "vite";

// Served from a subfolder, as GitHub Pages does.
const server = await preview({ base: "/komvos/", preview: { port: 4179 } });
const url = "http://localhost:4179/komvos/";
const browser = await chromium.launch({ channel: "chrome" });
const shots = process.env.SCREENSHOTS;
const problems = [];
/** The visitors of the check that is running, closed when it ends. A page left open keeps its solver, and live mode keeps running. */
const visitors = new AsyncLocalStorage();

const model = (name) => new URL(`../../validation/models/${name}`, import.meta.url).pathname;

/** A new visitor: empty storage, one page, and helpers to use it. */
async function visit({ width = 1200, height = 760, link = url, options = {}, prepare = async () => {} } = {}) {
  const context = await browser.newContext({ viewport: { width, height }, permissions: ["clipboard-read", "clipboard-write"], ...options });
  visitors.getStore().push(context);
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
  const says = (text, timeout = 5000) => page.locator("#status", { hasText: text }).waitFor({ timeout });
  const reading = (term) => page.locator("#panel dt", { hasText: term }).locator("xpath=following-sibling::dd[1]").textContent();
  const example = async (name) => {
    await page.getByRole("button", { name: "Examples" }).click();
    // By how the title starts.
    await page.locator("#examples button", { hasText: new RegExp(`^${name.replace(/[()]/g, "\\$&")}`) }).first().click();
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
    const netlist = await save("Download netlist");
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

  async "a transient: curves, cursor, and the drawing at that moment"() {
    const { page, says, example, part, reading } = await visit();
    await example("Charging a capacitor");
    await says("Solved from 0 to 5 ms");
    await part("C1").click();
    const plot = page.locator("#waves");
    const box = await plot.boundingBox();
    const x = (share) => box.x + 58 + share * (box.width - 72), y = box.y + box.height / 2;
    await page.mouse.click(x(0.2), y); // one time constant
    await page.mouse.move(10, 10); // the cursor stays where it was clicked
    await page.locator("#cursor", { hasText: "At 1" }).waitFor();
    await page.locator("#panel dd", { hasText: "at 1" }).waitFor();
    const volts = Number.parseFloat(await reading("Voltage across"));
    assert.ok(Math.abs(volts - 5 * (1 - Math.exp(-1))) < 0.02, `${volts} V after one time constant`);
    if (shots) await page.screenshot({ path: `${shots}/m4-rc.png` });
    // Dragging measures an interval.
    await page.mouse.move(x(0.2), y);
    await page.mouse.down();
    await page.mouse.move(x(0.6), y, { steps: 5 });
    await page.mouse.up();
    assert.match(await page.locator("#cursor").textContent(), /Interval (2|1\.99\d|2\.00\d) ms, or (500|49\d\.?\d*|50\d\.?\d*) Hz/);
    // And by keyboard, from the end.
    await plot.focus();
    await page.keyboard.press("End");
    await page.mouse.move(10, 10);
    assert.equal(await page.locator("#cursor").textContent(), "At 5 ms");
    await page.keyboard.press("Shift+ArrowLeft");
    assert.equal(await page.locator("#cursor").textContent(), "At 4.975 ms. Interval 25 µs, or 40 kHz");
    // Curves can be hidden and shown.
    assert.equal(await page.locator("[data-trace]").count(), 3);
    await page.locator('[data-signal="I(C1)"]').click();
    assert.equal(await page.locator("[data-trace]").count(), 2);
  },

  async "stop time, start and file: chosen, changed, saved and exported"() {
    const { page, says, example } = await visit();
    await example("A circuit that rings");
    await says("Solved from 0 to 1 ms");
    const stop = page.locator("#stop");
    await stop.fill("");
    await says("Solved from 0 to 1 ms"); // the solver's own choice
    await page.locator('#stop[placeholder="1 ms (chosen for you)"]').waitFor();
    await stop.fill("-3");
    await page.getByText("The time must be greater than zero.").waitFor();
    await stop.fill("200 µs");
    await says("Solved from 0 to 200 µs");
    await page.keyboard.press("Enter");
    await page.locator("#start").selectOption("steady");
    await page.waitForFunction(() => !document.querySelector("#plot.pending"));
    const csv = page.waitForEvent("download");
    await page.getByRole("button", { name: "Download CSV" }).click();
    const rows = readFileSync(await (await csv).path(), "utf8").trim().split("\n");
    assert.equal(rows[0], "time,V(n1),V(n2),V(n3),I(V1),I(R1),I(L1),I(C1)");
    const last = rows.at(-1).split(",").map(Number);
    assert.equal(last[0], 200e-6);
    assert.ok(Math.abs(last[3] - 5) < 1e-6, "already settled");
    await page.getByRole("button", { name: "Share" }).click();
    const file = page.waitForEvent("download");
    await page.getByRole("button", { name: "Download netlist" }).click();
    assert.match(readFileSync(await (await file).path(), "utf8"), /^\.tran 0\.000002 0\.0002$/m);
    await page.reload();
    await says("Solved from 0 to 200 µs");
    assert.equal(await page.locator("#start").inputValue(), "steady");
  },

  async "a source can change shape, and a capacitor can start charged"() {
    const { page, says, example, part, click } = await visit();
    await example("Charging a capacitor");
    await says("Solved from 0 to 5 ms");
    await part("V1").click();
    await page.locator("#shape").selectOption("pulse");
    await page.getByLabel("Repeats every").fill("100u");
    await page.getByText("The pulse must repeat no sooner").waitFor();
    await page.getByLabel("Repeats every").fill("2m");
    await page.locator('[data-part="V1"][aria-label*="0 V to 5 V pulses"]').waitFor();
    if (shots) await page.screenshot({ path: `${shots}/m4-pulse.png` });
    await part("C1").click();
    await page.getByLabel("Starting voltage").fill("2");
    await page.locator('[data-part="C1"][aria-label*="1 µF, from 2 V"]').waitFor();
    await page.locator("#waves").focus();
    await page.keyboard.press("Home");
    await page.locator("#panel dd", { hasText: /^2 V$/ }).waitFor();
    // DC treats the capacitor as open.
    await page.getByRole("button", { name: "DC", exact: true }).click();
    await says("Solved. Currents balance");
    assert.equal(await page.locator("#plot").isVisible(), false);
    await page.locator("#canvas").focus();
    await page.keyboard.press("l");
    await click(5, -5);
    assert.equal(await part("L1").count(), 1);
  },

  async "a run that would take too many steps is explained, and leaves no curves"() {
    const { page, says, example } = await visit();
    await example("RC filter with a sine");
    await says("Solved from 0 to 5 ms");
    if (shots) await page.screenshot({ path: `${shots}/m4-sine.png` });
    await page.locator("#stop").fill("1000");
    await says("choose a shorter stop time");
    assert.equal(await page.locator("[data-trace]").count(), 0);
    assert.equal(await page.locator("#csv").isDisabled(), true);
  },

  async "the curves of a transistor: one for each value, with one on the drawing"() {
    const { page, says, example, part, reading } = await visit();
    await example("Sweep: the curves of a transistor");
    await says("Solved for 5 values of I1");
    assert.equal(await page.locator("[data-trace]").count(), 5);
    assert.deepEqual(await page.locator("#key button").allTextContents(), [1, 2, 3, 4, 5].map((n) => `I1 = ${10 * n} µA${n} mA`));
    await part("Q1").click();
    assert.equal(await reading("Collector current").catch(() => ""), "1 mA");
    // Another curve goes on the drawing, and the values there follow.
    await page.locator("#key button").nth(3).click();
    await page.locator("#panel dd", { hasText: /^4 mA/ }).waitFor();
    assert.equal(await page.locator(".trace.selected").getAttribute("data-run"), "3");
    if (shots) await page.screenshot({ path: `${shots}/sweep-transistor.png` });
    // Another voltage or current, for every curve.
    await page.locator('[data-signal="V(n2)"]').click();
    assert.equal(await page.locator("#key button").first().textContent().then((t) => /6\d\d(\.\d)? mV$/.test(t)), true);
    // The maths belongs to the curve on the drawing.
    await page.getByRole("button", { name: "Show the maths" }).click();
    await page.locator("#maths", { hasText: "I1 = 40 µA" }).waitFor();
  },

  async "a sweep from nothing: chosen, changed, explained, saved and exported"() {
    const { page, says, example, part } = await visit();
    await example("Voltage divider");
    await says("Solved.");
    await page.getByRole("button", { name: "Sweep", exact: true }).click();
    await says("Solved for 201 values of V1, from 0 V to 10 V");
    assert.equal(await page.locator("#along-to").getAttribute("placeholder"), "10 V");
    await page.locator("#along").selectOption("R2");
    await says("values of R2, from 300 Ω to 6 kΩ");
    await page.locator("#along-from").fill("0");
    await says("R2 must stay above zero.");
    assert.equal(await page.locator("[data-trace]").count(), 0);
    await page.locator("#along-from").fill("100");
    await says("values of R2, from 100 Ω to 6 kΩ");
    await page.locator("#curves").selectOption("values");
    await says("Solved for 3 values of R1");
    await page.locator("#values").fill("1k, 2 kΩ 3000");
    await says("Solved for 3 values of R1");
    assert.deepEqual(await page.locator("#key button span:nth-child(2)").allTextContents(), ["R1 = 1 kΩ", "R1 = 2 kΩ", "R1 = 3 kΩ"]);
    await page.locator("#values").fill("1 2 3 4 5 6 7 8 9");
    await says("Up to 8 values fit");
    await page.locator("#values").fill("2k 1k");
    await says("Solved for 2 values of R1");
    const [file] = await Promise.all([page.waitForEvent("download"), page.getByRole("button", { name: "Download CSV" }).click()]);
    const rows = readFileSync(await file.path(), "utf8").trim().split("\n");
    assert.equal(rows[0], "R1,R2,V(n1),V(n2),I(V1),I(R1),I(R2),P(R1),P(R2)");
    assert.equal(rows.length, 403);
    await page.getByRole("button", { name: "Share" }).click();
    const [netlist] = await Promise.all([page.waitForEvent("download"), page.getByRole("button", { name: "Download netlist" }).click()]);
    const text = readFileSync(await netlist.path(), "utf8");
    assert.match(text, /^\.dc R2 100 6000 29\.5$/m);
    assert.match(text, /^\.step R1 list 1000 2000$/m);
    await page.keyboard.press("Escape");
    // Over time there is no axis to sweep, and the choice of values stays.
    await page.getByRole("button", { name: "Transient" }).click();
    await says("Solved for 2 values of R1");
    assert.equal(await page.locator("#along").isVisible(), false);
    await page.reload();
    await says("Solved for 2 values of R1");
    // Deleting the swept part leaves a working page.
    await page.getByRole("button", { name: "DC", exact: true }).click();
    await part("R2").click();
    await page.keyboard.press("Delete");
    await page.locator('#along-from[placeholder="0 V"]').waitFor(); // V1 takes over, with limits of its own
    assert.equal(await page.locator("#along-from").inputValue(), "");
    await says("Solved for 2 values of R1. Currents balance");
    await page.getByRole("button", { name: "Sweep", exact: true }).click();
    await page.locator("#plot").waitFor({ state: "hidden" });
  },

  async "tolerances: a hundred random circuits, the same ones through a link"() {
    const { page, says, example } = await visit();
    await example("Tolerance: a radio filter from real parts");
    await says("Solved 101 times");
    assert.equal(await page.locator(".trace.loose").count(), 200); // size and phase
    const spread = () => page.locator("#key p").textContent();
    const first = await spread();
    assert.match(first, /^As drawn .+ lowest .+ average .+ highest .+/);
    if (shots) await page.screenshot({ path: `${shots}/sweep-tolerance.png` });
    await page.getByRole("button", { name: "Pick new parts" }).click();
    await page.waitForFunction((old) => { const now = document.querySelector("#key p")?.textContent; return now && now !== old; }, first);
    const second = await spread();
    await page.getByRole("button", { name: "Share" }).click();
    await page.getByRole("button", { name: "Copy link" }).click();
    await page.getByRole("button", { name: "Copied" }).waitFor();
    const link = await page.evaluate(() => navigator.clipboard.readText());
    const friend = await visit({ link });
    await friend.says("Solved 101 times");
    assert.equal(await friend.page.locator("#key p").textContent(), second);
    await page.keyboard.press("Escape");
    for (const box of ["#loose-C", "#loose-L"]) await page.locator(box).fill("");
    await says("No resistor, capacitor or coil here has a tolerance.");
  },

  async "a slow sweep reports its progress, and stops for a cancel or an edit"() {
    const { page, says, example } = await visit();
    await example("Bridge rectifier");
    await says("Solved from 0");
    await page.locator("#stop").fill("20");
    await says("Solved from 0 to 20 s", 20000);
    await page.getByRole("button", { name: "Sweep", exact: true }).click();
    await page.locator("#curves").selectOption("tolerance");
    await page.locator("#status", { hasText: /\d+ of 101/ }).waitFor({ timeout: 20000 });
    await page.getByRole("button", { name: "Cancel" }).click();
    await says("Press Run");
    await page.getByRole("button", { name: "Run" }).click();
    await page.locator("#status", { hasText: /\d+ of 101/ }).waitFor({ timeout: 20000 });
    await page.locator("#stop").fill("40m"); // does not wait for the old one
    await says("Solved 101 times", 10000);
  },

  async "a sweep on a phone fits the screen"() {
    const { page, says, example } = await visit({ width: 360, height: 740, options: { hasTouch: true } });
    await example("Tolerance: a radio filter from real parts");
    await says("Solved 101 times");
    const overflow = await page.evaluate(() => Math.max(document.documentElement.scrollWidth - innerWidth, ...[...document.querySelectorAll("#modes button, #plot button")].map((b) => b.getBoundingClientRect().right - innerWidth)));
    assert.ok(overflow <= 0, `page is ${overflow}px too wide`);
    await page.locator("#waves").scrollIntoViewIfNeeded();
    if (shots) await page.screenshot({ path: `${shots}/sweep-phone.png` });
  },

  async "a diode and a transistor, drawn from nothing"() {
    const { page, click, says, example, part, reading } = await visit();
    await example("Blank circuit");
    // V1 and R1 feed the base; the collector and R2 hang on the same source.
    const place = async (key, x, y, ...turns) => {
      await page.keyboard.press(key);
      for (const turn of turns) await page.keyboard.press(turn);
      await click(x, y);
      await page.keyboard.press("Escape");
    };
    await place("v", -8, 0);
    await place("d", -4, -6);
    await place("r", 4, -4, "Space");
    await place("r", 0, 0, "Space"); // the last turn is remembered, so turn it back
    await place("q", 4, 0);
    await place("g", 4, 4);
    await page.keyboard.press("w");
    for (const [x, y] of [[-8, -2], [-6, -6], [-2, -6], [4, -6], [-2, -6], [-2, 0], [4, 2], [4, 4], [-8, 2], [4, 4]]) await click(x, y);
    await page.keyboard.press("Escape");
    if (shots) await page.screenshot({ path: `${shots}/m5-drawn.png` });
    await page.getByRole("button", { name: "Run" }).click();
    await says("Solved.");
    await part("Q1").click();
    assert.equal(await reading("State"), "saturated (fully on)");
    await part("D1").click();
    const volts = Number.parseFloat(await reading("Voltage across"));
    assert.ok(volts > 600 && volts < 800, `${volts} mV across a conducting diode`);
    await page.getByLabel("Emission coefficient").fill("2");
    await page.locator("#panel dd", { hasText: /^1\.\d+ V$/ }).waitFor();
  },

  async "two MOSFETs, drawn from nothing"() {
    const { page, click, says, example, part, reading } = await visit();
    await example("Blank circuit");
    const place = async (key, x, y) => {
      await page.keyboard.press(key);
      await click(x, y);
      await page.keyboard.press("Escape");
    };
    // An inverter with a high input: the NMOS is on and the PMOS off.
    await place("p", 2, -4);
    await place("m", 2, 2);
    await place("v", 8, -1);
    await place("r", 6, 5);
    await place("g", 2, 6);
    await page.keyboard.press("w");
    for (const [x, y] of [[2, -6], [8, -3], [2, -2], [2, 0], [0, -4], [0, 2], [2, 4], [2, 6], [8, 1], [8, 5], [4, 5], [2, 5], [0, -4], [2, -6]]) await click(x, y);
    await page.keyboard.press("Escape");
    await page.getByRole("button", { name: "Run" }).click();
    await says("Solved.");
    if (shots) await page.screenshot({ path: `${shots}/mosfet-drawn.png` });
    await part("M1").click();
    assert.equal(await page.getByLabel("Threshold voltage").inputValue(), "-2");
    assert.equal(await reading("State"), "off");
    await part("M2").click();
    assert.equal(await reading("State"), "linear region (like a resistor)");
    await page.locator("#panel", { hasText: "you can draw one beside it" }).waitFor();
    await page.getByLabel("Threshold voltage").fill("6");
    await page.locator("#panel dd", { hasText: /^off$/ }).waitFor();
  },

  async "the MOSFET examples"() {
    const { page, says, example, part, reading } = await visit();
    for (const [name, file] of [["Current mirror", "mirror"], ["NAND gate", "nand"], ["CMOS inverter", "inverter"], ["Ring of three inverters", "ring"],
      ["Amplifier with a MOSFET", "amplifier"], ["Coil switched by a MOSFET", "coil"], ["Buck converter: 12 V to a lower voltage", "buck"],
      ["Gain of the MOSFET amplifier", "gain"]]) {
      await example(name);
      await says("Currents balance at every node.");
      await part("M1").click();
      assert.match(await reading("Gate to source"), /V$/);
      if (file === "ring") assert.equal(await page.locator("#legend button", { hasText: "I(M1" }).count(), 1); // the drain only
      if (shots) await page.screenshot({ path: `${shots}/mosfet-${file}.png` });
    }
  },

  async "parts that store charge"() {
    const { page, says, example, part, reading } = await visit();
    for (const [name, file, chosen] of [["Diode that is slow to turn off", "diode", "D1"], ["Transistor that is slow to turn off", "transistor", "Q1"],
      ["The same, with a speed-up capacitor", "speed-up", "Q1"], ["Power MOSFET with a slow gate", "miller", "M1"],
      ["Amplifier: how high it reaches", "bandwidth", "Q1"], ["Cascode", "cascode", "Q2"]]) {
      await example(name);
      await says("Currents balance at every node.");
      await part(chosen).click();
      if (file === "miller") {
        assert.match(await reading("Gate current"), /A$/);
        assert.equal(await page.locator("#legend button", { hasText: "I(M1.g)" }).count(), 1);
      }
      if (shots) await page.screenshot({ path: `${shots}/charge-${file}.png` });
    }
    // Without its charge, the diode is the simple one of before.
    await example("Diode that is slow to turn off");
    await part("D1").click();
    await page.locator("#panel", { hasText: "It stores charge" }).waitFor();
    assert.equal(await page.getByLabel("Storage time").isVisible(), false);
    await page.getByText("Charge and speed").click();
    await page.getByLabel("Storage time").fill("");
    await page.getByLabel("Junction capacitance").fill("");
    await page.locator("#panel", { hasText: "It stores no charge" }).waitFor();
    await says("Currents balance at every node.");
    await page.getByLabel("Grading").fill("2");
    await page.locator("#value-note", { hasText: "Grading must be from 0 to 0.9." }).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/charge-fields.png` });
  },

  async "a switch, an LED and a potentiometer, drawn from nothing"() {
    const { page, click, says, example, part, reading } = await visit();
    await example("Blank circuit");
    const place = async (key, x, y) => {
      await page.keyboard.press(key);
      await click(x, y);
      await page.keyboard.press("Escape");
    };
    await place("v", -8, 0);
    await place("s", -4, -4);
    await place("k", 2, 0); // its slider points right
    await place("e", 8, 2);
    await place("g", 0, 4);
    await page.keyboard.press("w");
    for (const [x, y] of [[-8, -2], [-6, -4], [-2, -4], [2, -2], [4, 0], [8, 0], [-8, 2], [0, 4], [2, 2], [0, 4], [8, 4], [0, 4]]) await click(x, y);
    await page.keyboard.press("Escape");
    await page.getByRole("button", { name: "Run" }).click();
    await says("Solved.");
    await part("D1").click();
    assert.equal(await page.locator(".glow").count(), 0);
    await part("S1").click();
    assert.equal(await reading("Position now"), "open");
    await page.getByLabel("Position").selectOption("closed");
    await page.locator("#panel dd", { hasText: /^closed$/ }).waitFor();
    await page.locator(".glow").waitFor();
    await part("RP1").click();
    await page.getByLabel("Slider position").fill("95 %");
    await page.locator('[data-part="RP1"][aria-label*="10 kΩ at 95 %"]').waitFor();
    assert.match(await reading("First end to slider"), /V$/);
    await part("D1").click();
    assert.equal(await page.getByLabel("Part", { exact: true }).inputValue(), "Red LED");
    const red = Number.parseFloat(await reading("Voltage across"));
    await page.getByLabel("Part", { exact: true }).selectOption("Blue LED");
    await page.locator('[data-part="D1"][aria-label*="Blue LED"]').waitFor();
    assert.ok(Number.parseFloat(await reading("Voltage across")) > red + 1);
    if (shots) await page.screenshot({ path: `${shots}/parts-drawn.png` });
    await page.getByLabel("Emission coefficient").fill("1.7");
    await page.waitForFunction(() => document.querySelector("#named").value === "");
    await page.getByRole("button", { name: "Undo" }).click();
    await page.getByRole("button", { name: "Undo" }).click(); // the menu is one step
    await page.locator('[data-part="D1"][aria-label*="Red LED"]').waitFor();
  },

  async "a transformer needs a ground on both sides, and says so by its own name"() {
    const { page, says, example, part, reading, click } = await visit();
    await example("Transformer: the range it passes");
    await says("Solved at");
    await part("T1").click();
    assert.match(await reading("Second coil, voltage"), /V$/);
    if (shots) await page.screenshot({ path: `${shots}/parts-transformer.png` });
    await part("G2").click();
    await page.keyboard.press("Delete");
    await says("both sides of a transformer need a ground");
    assert.doesNotMatch(await page.locator("#status").textContent(), /LT1/);
    await click(16, 8);
  },

  async "the examples of the new parts"() {
    const { page, says, example, part, reading } = await visit({ width: 1400, height: 860 });
    for (const [name, file, chosen, stop] of [["Light an LED", "led", "D1"], ["Steady voltage from a Zener diode", "zener", "D1"], ["A switch closes", "switch", "S1", "6 ms"],
      ["Push-pull output stage", "push-pull", "Q2", "3 ms"], ["Power supply: from the mains", "mains", "T1", "100 ms"], ["Flyback converter", "flyback", "T1", "50 µs"]]) {
      await example(name);
      await says(stop ? `Solved from 0 to ${stop}` : "Solved. Currents balance");
      await part(chosen).click();
      if (file === "push-pull") assert.match(await reading("State"), /off|active/);
      if (file === "switch") {
        assert.equal(await reading("Position now"), "closed");
        await page.locator("#waves").focus();
        await page.keyboard.press("Home");
        await page.locator("#panel dd", { hasText: /^open$/ }).waitFor();
      }
      if (shots) await page.screenshot({ path: `${shots}/parts-${file}.png` });
    }
    await example("Light an LED");
    await page.getByRole("button", { name: "Show the maths" }).click();
    await page.locator("#maths", { hasText: "D1.rs is the point inside D1" }).waitFor();
  },

  async "the new parts on a phone, in the dark"() {
    const { page, says, example, part } = await visit({ width: 360, height: 740, options: { hasTouch: true, colorScheme: "dark" } });
    await example("Light an LED");
    await says("Solved.");
    await part("D1").tap();
    const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
    assert.ok(overflow <= 0, `page is ${overflow}px too wide`);
    if (shots) await page.screenshot({ path: `${shots}/parts-phone.png` });
  },

  async "an op-amp, drawn from nothing"() {
    const { page, click, says, example, part, reading } = await visit();
    await example("Blank circuit");
    const place = async (key, x, y) => {
      await page.keyboard.press(key);
      await click(x, y);
      await page.keyboard.press("Escape");
    };
    // An inverting amplifier with two equal resistors, fed with 5 V.
    await place("v", -8, 1);
    await place("r", -4, -1);
    await place("x", 2, 0);
    await place("r", 2, -4);
    await place("g", 0, 4);
    await page.keyboard.press("w");
    for (const [x, y] of [[-8, -1], [-6, -1], [-2, -1], [0, -1], [0, -4], [0, -1], [4, -4], [4, 0], [0, 1], [0, 4], [-8, 3], [0, 4]]) await click(x, y);
    await page.keyboard.press("Escape");
    await page.getByRole("button", { name: "Run" }).click();
    await says("Solved.");
    await part("X1").click();
    assert.equal(await reading("State"), "amplifying");
    assert.equal(await reading("Output voltage"), "-4.99999 V"); // a gain of a million is not infinite
    assert.equal(await reading("Current, into the output"), "4.99999 mA");
    if (shots) await page.screenshot({ path: `${shots}/opamp-drawn.png` });
    await page.getByLabel("Lowest output").fill("-3");
    await page.locator("#panel dd", { hasText: "at its lowest output" }).waitFor();
    assert.equal(await reading("Output voltage"), "-3 V");
    await page.getByLabel("Highest output").fill("-4");
    await page.locator("#value-note", { hasText: "The lowest output must be below the highest." }).waitFor();
    // Turned round, it keeps its connections.
    await page.getByLabel("Highest output").fill("15");
    await page.getByRole("button", { name: "Rotate" }).click();
    await page.locator("#panel dd", { hasText: "at its lowest output" }).waitFor();
  },

  async "the op-amp examples"() {
    const { page, says, example, part } = await visit();
    for (const [name, file] of [["Inverting amplifier that clips", "clipping"], ["Schmitt trigger", "schmitt"],
      ["Oscillator with an op-amp", "oscillator"], ["Precision rectifier", "precision"], ["Filter with an op-amp (Sallen-Key)", "sallen-key"]]) {
      await example(name);
      await says("Currents balance at every node.");
      await part("X1").click();
      if (shots) await page.screenshot({ path: `${shots}/opamp-${file}.png` });
    }
    await example("Inverting amplifier that clips");
    await page.locator('[data-analysis="dc"]').click();
    await page.getByRole("button", { name: "Show the maths" }).click();
    await page.locator("#matrix th", { hasText: "Output of X1" }).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/opamp-maths.png` });
  },

  async "a rectifier, a switch and an amplifier"() {
    const { page, says, example, part, reading } = await visit();
    for (const [name, stop, file, chosen] of [["Bridge rectifier", "100 ms", "bridge", "D1"], ["Transistor switch", "3 ms", "switch", "Q1"],
      ["Common-emitter amplifier", "5 ms", "amplifier", "Q1"], ["Coil driver", "8 ms", "coil", "D1"],
      ["Half-wave rectifier", "60 ms", "half-wave", "D1"], ["Diode clipper", "3 ms", "clipper", "D2"]]) {
      await example(name);
      await says(`Solved from 0 to ${stop}`);
      await part(chosen).click();
      if (file === "amplifier") assert.equal(await reading("State"), "active (amplifying)");
      if (shots) await page.screenshot({ path: `${shots}/m5-${file}.png` });
    }
  },

  async "a diode straight across a source gets a warning"() {
    const { page, says, example, part } = await visit();
    await example("Half-wave rectifier");
    await says("Solved from 0 to 60 ms");
    await part("R1").click();
    await page.locator("#value").fill("1u");
    await says("D1 would carry");
    if (shots) await page.screenshot({ path: `${shots}/m5-warning.png` });
  },

  async "diodes on a phone, in the dark"() {
    const { page, says, example, part } = await visit({ width: 360, height: 740, options: { hasTouch: true, colorScheme: "dark" } });
    await example("Transistor switch");
    await says("Solved from 0 to 3 ms");
    await part("Q1").tap();
    const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
    assert.ok(overflow <= 0, `page is ${overflow}px too wide`);
    if (shots) await page.screenshot({ path: `${shots}/m5-phone.png` });
  },

  async "an AC sweep: curves, corner frequency, and sizes on the drawing"() {
    const { page, says, example, part, reading } = await visit();
    await example("Low-pass filter");
    await says("frequencies from 1 Hz to 1 MHz");
    assert.equal(await page.locator("[data-trace]").count(), 4); // two voltages, in dB and in degrees
    await part("C1").click();
    const box = await page.locator("#waves").boundingBox();
    const x = (hertz) => box.x + 58 + (Math.log10(hertz) / 6) * (box.width - 72), y = box.y + box.height / 2;
    await page.mouse.click(x(1591.5), y);
    await page.mouse.move(10, 10);
    await page.locator("#panel dd", { hasText: "kHz" }).waitFor();
    const [, size, angle] = /^([\d.]+) mV at (-[\d.]+)°$/.exec(await reading("Voltage across"));
    assert.ok(Math.abs(size - 707) < 6 && Math.abs(+angle + 45) < 0.5, `${size} mV at ${angle}°`);
    assert.equal(await page.locator(".flow").count(), 0); // an alternating current has no one direction
    if (shots) await page.screenshot({ path: `${shots}/m6-low-pass.png` });
    // One decade further, ten times less.
    await page.mouse.move(x(1e4), y);
    await page.mouse.down();
    await page.mouse.move(x(1e5), y, { steps: 5 });
    await page.mouse.up();
    assert.match(await page.locator("#cursor").textContent(), /or (10|9\.9\d+|10\.\d+) times$/);
    assert.match(await page.locator('[data-signal="V(n2)"]').textContent(), /\((-20|-19\.[89]\d*|-20\.[01]\d*) dB\)$/);
    // Limits, file and netlist.
    await page.locator("#from").fill("100");
    await says("frequencies from 100 Hz to 1 MHz");
    await page.locator("#to").fill("-5");
    await page.getByText("Frequencies must be greater than zero.").waitFor();
    await page.locator("#to").fill("10 kHz");
    await says("frequencies from 100 Hz to 10 kHz");
    await page.keyboard.press("Enter");
    const csv = page.waitForEvent("download");
    await page.getByRole("button", { name: "Download CSV" }).click();
    assert.match(readFileSync(await (await csv).path(), "utf8"), /^frequency,V\(n1\),V\(n1\) degrees,V\(n2\).*\n100,1,0,0\.99/);
    await page.getByRole("button", { name: "Share" }).click();
    const file = page.waitForEvent("download");
    await page.getByRole("button", { name: "Download netlist" }).click();
    assert.match(readFileSync(await (await file).path(), "utf8"), /V1 n1 0 0 AC 1\n[^]*\.ac dec 20 100 10000\n/);
    await page.reload();
    await says("frequencies from 100 Hz to 10 kHz");
  },

  async "AC without a signal says what to do, and the source can be given one"() {
    const { page, says, example, part } = await visit();
    await example("Charging a capacitor");
    await says("Solved from 0 to 5 ms");
    await part("V1").click();
    assert.equal(await page.getByLabel("AC amplitude").isVisible(), false);
    await page.getByRole("button", { name: "AC", exact: true }).click();
    await says("No source has an AC amplitude");
    assert.equal(await page.locator('[data-part="V1"] [style*="--bad"]').count() > 0, true);
    await page.getByLabel("AC amplitude").fill("1");
    await says("Solved at");
    await page.getByLabel("AC phase").fill("30°");
    await page.locator('[data-part="V1"][aria-label*="5 V, AC 1 V at 30°"]').waitFor();
    await page.getByRole("button", { name: "Transient" }).click();
    await says("Solved from 0 to 5 ms");
    await page.locator('[data-part="V1"][aria-label*="5 V"]').waitFor();
  },

  async "the AC examples"() {
    const { page, says, example } = await visit();
    for (const [name, file] of [["High-pass", "high-pass"], ["Resonance", "resonance"], ["Twin-T", "notch"], ["Fifth-order", "ladder"], ["Amplifier: gain", "amplifier"]]) {
      await example(name);
      await says("Solved at");
      if (shots) await page.screenshot({ path: `${shots}/m6-${file}.png` });
    }
  },

  async "the maths of a DC, a transient and an AC answer"() {
    const { page, says, example, part } = await visit();
    await example("Voltage divider");
    await page.getByRole("button", { name: "Show the maths" }).click();
    const matrix = page.locator("#matrix");
    await matrix.locator("th", { hasText: "Current balance at n2" }).waitFor();
    assert.deepEqual(await matrix.locator("tfoot td").allTextContents(), ["10 V", "7.5 V", "-2.5 mA", ""]);
    await matrix.getByRole("button", { name: "1.333 mS" }).click();
    await page.getByText("1.333 mS = 1 mS from R1 (1/R), 333.3 µS from R2 (1/R)").waitFor();
    await part("R1").click();
    assert.equal(await matrix.locator(".from-part").count(), 4);
    if (shots) await page.screenshot({ path: `${shots}/m6-maths-dc.png` });
    await page.locator("#value").fill("3k"); // follows edits
    await matrix.locator("tfoot td", { hasText: /^5 V$/ }).waitFor();

    await example("Charging a capacitor");
    await page.locator("#maths", { hasText: "that ends at 5 ms" }).waitFor();
    await page.locator("#waves").focus();
    await page.keyboard.press("Home");
    await page.locator("#maths", { hasText: "At the start" }).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/m6-maths-transient.png` });

    await example("Low-pass filter");
    await page.locator("#maths", { hasText: "At 1 kHz" }).waitFor();
    await matrix.locator("button", { hasText: "(1 + j0.6283) mS" }).click();
    await page.getByText("j628.3 µS from C1 (jωC)").waitFor();
    if (shots) await page.screenshot({ path: `${shots}/m6-maths-ac.png` });

    // Thirteen resistors in a row: too many equations for a table.
    const chain = { format: "komvos", version: 1, title: "Chain", wires: [], parts: [["V", "V1", 0, 2, 1, "5"], ["G", "G1", 0, 4, 0, ""], ["G", "G2", 52, 0, 0, ""],
      ...Array.from({ length: 13 }, (_, i) => ["R", `R${i + 1}`, 4 * i + 2, 0, 0, "1k"])] };
    await page.locator("#file").setInputFiles({ name: "chain.json", mimeType: "application/json", buffer: Buffer.from(JSON.stringify(chain)) });
    await page.locator("#maths", { hasText: "This circuit has 14 equations: 13 current balances" }).waitFor();
    await example("Mistake");
    await page.locator("#maths", { hasText: "Once the circuit is solved" }).waitFor();
    await page.getByRole("button", { name: "Show the maths" }).click();
    assert.equal(await page.locator("#lower").isVisible(), false);
  },

  async "step by step: read, copied as LaTeX, and kept while the answer changes"() {
    const { page, says, example } = await visit();
    await example("Voltage divider");
    await page.getByRole("button", { name: "Show the maths" }).click();
    await page.locator("#matrix").waitFor();
    await page.getByRole("button", { name: "Step by step" }).click();
    const step = (title) => page.locator("#steps li", { has: page.locator("h2", { hasText: title }) });
    await step("The general formula").waitFor();
    assert.equal(await page.locator("#matrix").count(), 0);
    // The browser draws a fraction: what is over the line is above what is under it.
    const [over, under] = await step("The general formula").locator("mfrac").last().evaluate((f) => [...f.children].map((c) => c.getBoundingClientRect().bottom));
    assert.ok(over < under, "the fraction is not drawn as one");
    const clipboard = () => page.evaluate(() => navigator.clipboard.readText());
    await step("The general formula").getByRole("button", { name: "Copy LaTeX" }).click();
    await step("The general formula").getByText("Copied").waitFor();
    assert.equal(await clipboard(), "\\[\n\\begin{aligned}\n\\frac{V_{\\mathrm{n2}}}{V_{1}} &= \\frac{R_{2}}{R_{1} + R_{2}}\n\\end{aligned}\n\\]");
    await page.getByRole("button", { name: "Copy all as LaTeX" }).click();
    await page.getByRole("button", { name: "Copied" }).first().waitFor();
    const all = await clipboard();
    assert.match(all, /^% Made by Komvos\. Needs \\usepackage\{amsmath\}\nVoltage divider\./);
    assert.equal(all.match(/\\paragraph/g).length, await page.locator("#steps li").count());
    if (shots) await page.screenshot({ path: `${shots}/steps-dc.png` });

    // The steps follow an edit, and another moment or frequency.
    await page.locator('[data-part="R1"]').click();
    await page.locator("#value").fill("3k");
    await step("Solve it").locator("math", { hasText: /=5V$/ }).waitFor();
    await example("Charging a capacitor");
    await page.locator("#maths", { hasText: "One time step of the solver, which ends at 5 ms" }).waitFor();
    await step("Replace the change over time by a step").waitFor();
    if (shots) await page.screenshot({ path: `${shots}/steps-transient.png` });
    await example("Low-pass filter");
    await page.locator("#maths", { hasText: "At 1 kHz." }).waitFor();
    await step("The general formula").getByRole("button").click();
    await step("The general formula").getByText("Copied").waitFor();
    assert.match(await clipboard(), /1 \+ \\mathrm\{j\} \\omega R_\{1\} C_\{1\}/);
    if (shots) await page.screenshot({ path: `${shots}/steps-ac.png` });

    // Where copying is blocked, the text appears, selected.
    await page.evaluate(() => { navigator.clipboard.writeText = () => Promise.reject(new Error("blocked")); });
    await step("The general formula").getByRole("button").click();
    await page.locator("#latex").waitFor();
    assert.match(await page.evaluate(() => { const t = document.activeElement; return t.value.slice(t.selectionStart, t.selectionEnd); }), /omega R/);
    await page.getByRole("button", { name: "Table", exact: true }).click();
    await page.locator("#matrix").waitFor();
    await says("Solved at");
  },

  async "step by step on a phone, in the dark"() {
    const { page, says, example } = await visit({ width: 360, height: 740, options: { hasTouch: true, colorScheme: "dark" } });
    await example("Resonance");
    await says("Solved at");
    await page.getByRole("button", { name: "Show the maths" }).tap();
    await page.getByRole("button", { name: "Step by step" }).tap();
    await page.locator("#steps li").nth(5).waitFor();
    const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
    assert.ok(overflow <= 0, `page is ${overflow}px too wide`);
    await page.locator("#steps li").nth(2).scrollIntoViewIfNeeded();
    if (shots) await page.screenshot({ path: `${shots}/steps-phone.png` });
  },

  async "the maths of diodes and transistors shows Newton's rounds"() {
    const { page, example, says } = await visit({ width: 1440, height: 900 });
    await example("Common-emitter");
    await says("Solved from");
    await page.getByRole("button", { name: "DC", exact: true }).click();
    await page.getByRole("button", { name: "Show the maths" }).click();
    await page.locator("#rounds tbody tr").nth(3).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/m6-maths-newton.png` });
  },

  async "AC and the maths on a phone, in the dark"() {
    const { page, says, example } = await visit({ width: 360, height: 740, options: { hasTouch: true, colorScheme: "dark" } });
    await example("Resonance");
    await says("Solved at");
    await page.getByRole("button", { name: "Show the maths" }).tap();
    await page.locator("#matrix").waitFor();
    const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
    assert.ok(overflow <= 0, `page is ${overflow}px too wide`);
    if (shots) await page.screenshot({ path: `${shots}/m6-phone.png` });
    await page.locator("#matrix").scrollIntoViewIfNeeded();
    if (shots) await page.screenshot({ path: `${shots}/m6-phone-maths.png` });
  },

  async "the plot on a phone, in the dark"() {
    const { page, says, example } = await visit({ width: 360, height: 740, options: { hasTouch: true, colorScheme: "dark" } });
    await example("A circuit that rings");
    await says("Solved from 0 to 1 ms");
    const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
    assert.ok(overflow <= 0, `page is ${overflow}px too wide`);
    if (shots) await page.screenshot({ path: `${shots}/m4-phone.png` });
  },

  async "live: a switch flipped by hand charges and discharges a capacitor"() {
    const { page, at, says, example, part, reading } = await visit();
    await example("Live: charge");
    await says("Running. Click a switch to flip it.");
    const flip = async () => page.mouse.click(...await at(5, 0));
    await part("C1").click();
    await page.locator("#panel dd", { hasText: "now" }).waitFor();
    assert.match(await reading("Voltage across"), /^0 V$| [npf]V$/); // an open switch has 1 TΩ
    await flip();
    await page.locator('[data-part="S1"][aria-label*="closed"]').waitFor();
    await part("C1").click();
    // Two thirds of 5 V, after a few milliseconds of the circuit.
    await page.waitForFunction(() => /^3\.3\d* V$/.test([...document.querySelectorAll("#panel dt")].find((t) => t.textContent.startsWith("Voltage"))?.nextElementSibling.textContent), null, { timeout: 20000 });
    await flip();
    await page.locator('[data-part="S1"][aria-label*="open"]').waitFor();
    await page.waitForTimeout(500);
    await page.getByRole("button", { name: "Pause" }).click();
    await says("Paused.");
    if (shots) await page.screenshot({ path: `${shots}/live-switch.png` });
    // Looking back, the switch is as it was then.
    const screen = await page.locator("#screen").boundingBox();
    await page.locator("#look").fill("0");
    await page.mouse.move(screen.x + 3, screen.y + 40);
    await page.locator('[data-part="S1"][aria-label*="open"]').waitFor();
    assert.match(await page.locator("#clock").textContent(), /^At /);
    const time = await page.locator("#clock").textContent();
    await page.waitForTimeout(300);
    assert.equal(await page.locator("#clock").textContent(), time); // time stands still
    // A change belongs to now, so the run goes on.
    await flip();
    await page.getByRole("button", { name: "Pause" }).waitFor();
    await page.getByRole("button", { name: "Stop" }).click();
    await says("Solved from 0 to 8 ms");
    assert.equal(await page.locator("#live").isVisible(), false);
  },

  async "live: turning a potentiometer and typing a value change the sound"() {
    const { page, at, says, example, part } = await visit();
    await example("Live: turn up");
    await says("Drag along a potentiometer");
    const height = async () => {
      const text = await page.locator('[data-channel="1"] .numbers').textContent();
      const [, size, unit] = /peak to peak ([\d.]+) (\S*)V/.exec(text) ?? [];
      return Number(size) * (unit === "m" ? 1e-3 : 1);
    };
    const grows = async (more, less = Infinity) => page.waitForFunction(([low, high]) => {
      const [, size, unit] = /peak to peak ([\d.]+) (\S*)V/.exec(document.querySelector('[data-channel="1"] .numbers')?.textContent) ?? [];
      const v = Number(size) * (unit === "m" ? 1e-3 : 1);
      return v > low && v < high;
    }, [more, less], { timeout: 25000 });
    await grows(0.08, 0.12); // 200 mV at one tenth, 4.7 times
    assert.ok((await height()) > 0);
    const [x, y] = await at(5, 14);
    await page.mouse.move(x, y);
    await page.mouse.down();
    await page.mouse.move(x, y - 60, { steps: 12 }); // the first end is at the top
    await page.mouse.up();
    await grows(0.7, 1.1);
    assert.match(await part("RP1").getAttribute("aria-label"), /100 %|9\d %/);
    if (shots) await page.screenshot({ path: `${shots}/live-volume.png` });
    // While typing nothing changes. Enter makes it count.
    await part("RP1").click();
    await page.locator("#value-1").fill("50");
    await page.waitForTimeout(400);
    assert.match(await page.locator("#status").textContent(), /^Running/);
    await page.keyboard.press("Enter");
    await grows(0.3, 0.6);
    await page.locator("#slide").fill("20");
    await grows(0.15, 0.25);
    await page.getByRole("button", { name: "Undo" }).click();
    await grows(0.3, 0.6);
  },

  async "live: speed, time per square and trigger"() {
    const { page, says, example } = await visit();
    await example("Half-wave rectifier");
    await page.getByRole("button", { name: "Live" }).click();
    await says("Running.");
    await page.locator("#speed-text", { hasText: "1 s here is" }).waitFor();
    const before = await page.locator("#speed-text").textContent();
    await page.locator("#speed").fill("3");
    assert.notEqual(await page.locator("#speed-text").textContent(), before);
    await page.locator("#seconds").selectOption({ label: "5 ms" });
    await page.locator("#trigger").selectOption("rising");
    await page.locator('[data-channel="0"] .numbers', { hasText: "frequency 50 Hz" }).waitFor({ timeout: 20000 });
    // The picture stands still although time goes on.
    const trace = () => page.locator('#screen [data-trace="0"]').getAttribute("d");
    await page.waitForFunction(() => !document.querySelector("#screen").textContent.includes("Not triggered"), null, { timeout: 20000 });
    const start = async () => /^M0\.0 ([\d.-]+)/.exec(await trace())[1];
    const seen = new Set();
    for (let i = 0; i < 6; ++i) {
      seen.add(Math.round(Number(await start()) / 4));
      await page.waitForTimeout(150);
    }
    assert.ok(seen.size <= 2, `the wave moves: ${[...seen]}`);
    if (shots) await page.screenshot({ path: `${shots}/live-trigger.png` });
    await page.locator("#trigger-level").fill("20");
    await page.locator("#screen", { hasText: "Not triggered" }).waitFor();
    // All of it is kept with the circuit.
    await page.reload();
    await page.getByRole("button", { name: "Live" }).click();
    assert.equal(await page.locator("#trigger").inputValue(), "rising");
    assert.equal(await page.locator("#trigger-level").inputValue(), "20");
    assert.equal(await page.locator("#seconds").inputValue(), "0.005");
    await page.getByRole("button", { name: "DC", exact: true }).click();
    await says("Solved.");
  },

  async "live: probes, a voltmeter and an ammeter clip on, move and come off"() {
    const { page, at, click, says, example, part } = await visit();
    await example("Voltage divider"); // V1 10 V, R1 1k, R2 3k
    await page.keyboard.press("u");
    await says("Click a wire or a pin for the red lead");
    const [r1, r2] = [await part("R1").boundingBox(), await part("R2").boundingBox()];
    await page.mouse.click(r2.x + r2.width / 2, r2.y + 2);
    await says("Now the black lead");
    await page.mouse.click(r2.x + r2.width / 2, r2.y + r2.height - 2);
    await page.locator('[data-meter="Voltmeter"]', { hasText: "DC 7.5 V" }).waitFor();
    assert.match(await page.locator('[data-meter="Voltmeter"]').textContent(), /n2 to ground.*AC 0 V/);
    await page.keyboard.press("a");
    await page.mouse.click(r1.x + r1.width / 2, r1.y + r1.height / 2);
    await page.locator('[data-meter="Ammeter"]', { hasText: "through R1" }).waitFor();
    await page.locator('[data-meter="Ammeter"]', { hasText: "DC 2.5 mA" }).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/live-meters.png` });
    // Drag the red lead to the source.
    const mark = await page.locator('[data-clip="red"] circle').last().boundingBox();
    const [vx, vy] = await at(0, 0);
    await page.mouse.move(mark.x + mark.width / 2, mark.y + mark.height / 2);
    await page.mouse.down();
    await page.mouse.move(vx, vy, { steps: 6 });
    await page.mouse.up();
    await page.locator('[data-meter="Voltmeter"]', { hasText: "DC 10 V" }).waitFor();
    // Probes: take one off, and add it elsewhere.
    await page.getByRole("button", { name: "Take off probe 1" }).click();
    assert.equal(await page.locator('[data-clip="probe-0"]').count(), 0);
    await page.keyboard.press("o");
    await click(0, 0);
    await page.locator('[data-channel="0"]', { hasText: "V(n1)" }).waitFor();
    await page.keyboard.press("Escape");
    await page.getByRole("button", { name: "Take off the voltmeter" }).click();
    assert.equal(await page.locator('[data-meter="Voltmeter"]').count(), 0);
  },

  async "live: wired instruments, chosen in the settings"() {
    const { page, click, says, example, part, reading } = await visit();
    await example("Voltage divider");
    await page.getByRole("button", { name: "Settings" }).click();
    await page.getByLabel("Wired parts").check();
    if (shots) await page.screenshot({ path: `${shots}/live-settings.png` });
    await page.keyboard.press("Escape");
    for (let i = 0; i < 3; ++i) await page.getByRole("button", { name: "Zoom out" }).click();
    await page.keyboard.press("u");
    assert.equal(await page.locator("#live").isVisible(), false); // a part needs no live mode
    await click(12, 6);
    await page.keyboard.press("w");
    for (const y of [4, 8]) {
      await click(12, y);
      await click(6, y);
    }
    await page.keyboard.press("a");
    await click(3, 0); // onto the wire, which it goes into
    await page.keyboard.press("o");
    await click(-8, 4);
    await page.keyboard.press("w");
    await click(-10, 2); // the first input to the source
    await click(0, 0);
    await page.keyboard.press("Escape");
    await says("Solved.");
    await part("AM1").click();
    assert.equal(await reading("Current, left to right"), "2.5 mA");
    await part("VM1").click();
    assert.equal(await reading("Voltage"), "7.5 V");
    // The same in live mode, and after a reload.
    await page.getByRole("button", { name: "Live" }).click();
    await page.locator('[data-meter="VM1"]', { hasText: "DC 7.5 V" }).waitFor();
    await page.locator('[data-meter="AM1"]', { hasText: "DC 2.5 mA" }).waitFor();
    await page.locator('[data-channel="0"]', { hasText: "average 10 V" }).waitFor();
    assert.equal(await page.locator("[data-channel]").count(), 1);
    if (shots) await page.screenshot({ path: `${shots}/live-wired.png` });
    await page.reload();
    await part("VM1").waitFor();
    await page.getByRole("button", { name: "Settings" }).click();
    assert.equal(await page.getByLabel("Wired parts").isChecked(), true);
  },

  async "live: another circuit starts from zero, a broken one stops and says why"() {
    const { page, says, example, part } = await visit();
    await example("Live: a button");
    await says("Running.");
    await part("G1").click();
    await page.keyboard.press("Delete");
    await says("The circuit has no ground.");
    assert.equal(await page.locator(".volts").count(), 0);
    await page.getByRole("button", { name: "Undo" }).click();
    await says("started again from zero");
    // Opening another circuit keeps running. So does a link.
    await example("Schmitt trigger");
    await says("Running.");
    await page.getByRole("button", { name: "Share" }).click();
    await page.waitForFunction(() => document.getElementById("link").value.endsWith("&live"));
    const link = await page.locator("#link").inputValue(), friend = await visit({ link });
    await friend.says("Running.");
    await friend.page.locator("#title").evaluate((box) => { if (box.value !== "Schmitt trigger") throw new Error(box.value); });
  },

  async "live: on a phone, in the dark"() {
    const { page, says, example, part } = await visit({ width: 360, height: 740, options: { hasTouch: true, colorScheme: "dark" } });
    await example("Live: charge");
    await says("Running.");
    const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
    assert.ok(overflow <= 0, `page is ${overflow}px too wide`);
    const box = await part("S1").boundingBox();
    await page.touchscreen.tap(box.x + box.width / 2, box.y + box.height / 2);
    await page.locator('[data-part="S1"][aria-label*="closed"]').waitFor();
    await page.getByRole("button", { name: "Voltmeter" }).last().tap();
    const c1 = await part("C1").boundingBox();
    await page.touchscreen.tap(c1.x + c1.width / 2, c1.y + 2);
    await says("Now the black lead");
    await page.waitForTimeout(1500);
    if (shots) await page.screenshot({ path: `${shots}/live-phone.png` });
    await page.locator("#channels").scrollIntoViewIfNeeded();
    if (shots) await page.screenshot({ path: `${shots}/live-phone-lower.png` });
  },
  async "logic: a gate drawn from nothing, with 0 and 1 at its pins"() {
    const { page, click, says, example, part, reading } = await visit();
    await example("Blank circuit");
    const place = async (key, x, y) => {
      await page.keyboard.press(key);
      await click(x, y);
      await page.keyboard.press("Escape");
    };
    await place("v", -10, 1);
    await place("v", -5, 3);
    await place("4", 2, 0); // NAND
    await place("r", 8, 2);
    await place("g", -5, 7);
    await page.keyboard.press("w");
    for (const [x, y] of [[-10, -1], [0, -1], [-5, 1], [0, 1], [4, 0], [6, 2], [-10, 3], [-5, 7], [-5, 5], [-5, 7], [10, 2], [-5, 7]]) await click(x, y);
    await page.keyboard.press("Escape");
    await page.getByRole("button", { name: "Run" }).click();
    await says("Solved.");
    const bits = () => page.locator('[data-part="U1"] [data-bit]').evaluateAll((all) => all.map((t) => `${t.dataset.bit}${t.textContent}`).sort().join(" "));
    assert.equal(await bits(), "a1 b1 q0"); // both sources start at 5 V
    await part("V2").click();
    await page.locator("#value").fill("1");
    await page.waitForFunction(() => document.querySelector('[data-part="U1"] [data-bit="q"]')?.textContent === "1");
    assert.equal(await bits(), "a1 b0 q1");
    await part("U1").click();
    assert.equal(await reading("Inputs"), "A = 1, B = 0");
    assert.equal(await reading("Output voltage"), "4.7619 V, 4.7619 mA out of it");
    await page.getByRole("button", { name: "Rotate" }).click(); // it keeps its wires and its marks
    await page.waitForFunction(() => document.querySelectorAll('[data-part="U1"] [data-bit]').length === 3);
    if (shots) await page.screenshot({ path: `${shots}/logic-drawn.png` });
    await page.getByLabel("Supply voltage").fill("-3");
    await page.locator("#panel", { hasText: "Supply voltage must be greater than zero" }).waitFor();
  },

  async "logic: a counter as a timing diagram, and as curves"() {
    const { page, says, example, part, reading } = await visit({ width: 1280, height: 820 });
    await example("Logic: a counter that");
    await says("Solved from 0 to 44 µs");
    assert.deepEqual(await page.locator("#waves .name").evaluateAll((all) => all.map((t) => t.firstChild.textContent)), ["V1", "U1 Q0", "U1 Q1", "U1 Q2", "U1 Q3", "U2"]);
    await part("U1").click();
    assert.equal(await reading("Count"), "2, or 0010 in binary");
    // Another moment: the drawing and the panel follow.
    await page.locator("#waves").focus();
    await page.keyboard.press("Home");
    await page.locator("#panel dd", { hasText: "0, or 0000 in binary" }).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/logic-timing.png` });
    const controls = page.locator("#plot");
    await controls.getByRole("button", { name: "Curves" }).click();
    await page.locator("#waves", { hasText: "Voltage" }).waitFor();
    assert.equal(await page.locator("#waves .name").count(), 0);
    await controls.getByRole("button", { name: "Timing diagram" }).click();
    await page.locator("#waves .name").first().waitFor();
    // Circuits without chips have no timing diagram to choose.
    await example("Charging a capacitor");
    await page.waitForFunction(() => !document.querySelector('#plot [data-view="timing"]').checkVisibility());
    assert.ok(await controls.getByRole("button", { name: "Spectrum" }).isVisible());
  },

  async "logic: live, a lamp and a counter follow the clicks"() {
    const { page, says, example, part, reading } = await visit({ width: 1280, height: 820 });
    await example("Live: two switches");
    await says("Running.");
    assert.equal(await page.locator(".glow").count(), 0);
    await part("S1").click();
    await page.locator(".glow").waitFor();
    await part("S2").click();
    await page.waitForFunction(() => !document.querySelector(".glow"));
    await example("Live: count");
    await part("U2").waitFor();
    await part("U2").click();
    await page.locator("#panel dd", { hasText: "0, or 0000 in binary" }).waitFor();
    for (const count of ["1, or 0001", "2, or 0010", "3, or 0011"]) {
      await part("S1").click();
      await page.locator('[data-part="S1"][aria-label*="closed"]').waitFor();
      await page.waitForTimeout(500); // the capacitor has to charge and discharge
      await part("S1").click();
      await page.waitForTimeout(500);
      await part("U2").click();
      await page.locator("#panel dd", { hasText: `${count} in binary` }).waitFor();
    }
    assert.equal(await reading("Inputs"), "CLK = 0, R = 0");
    if (shots) await page.screenshot({ path: `${shots}/logic-live.png` });
  },

  async "logic: no steady state in DC, a hint in AC, and the maths"() {
    const { page, click, says, example } = await visit();
    await example("Blank circuit");
    for (const [key, x, y] of [["1", 0, 0], ["r", 0, 4], ["r", 4, 4], ["g", 6, 4]]) {
      await page.keyboard.press(key);
      await click(x, y);
      await page.keyboard.press("Escape");
    }
    await page.keyboard.press("w");
    for (const [x, y] of [[2, 0], [2, 4], [-2, 0], [-2, 4]]) await click(x, y);
    await page.keyboard.press("Escape");
    await page.getByRole("button", { name: "Run" }).click();
    await says("the logic never comes to rest: U1");
    if (shots) await page.screenshot({ path: `${shots}/logic-loop.png` });
    await example("Logic: a gate lights");
    await says("Solved.");
    await page.getByRole("button", { name: "Show the maths" }).click();
    await page.getByRole("button", { name: "Step by step" }).click();
    await page.locator("#maths", { hasText: "Replace each logic output by a source" }).waitFor();
    if (shots) await page.locator("#maths").screenshot({ path: `${shots}/logic-maths.png` });
    await page.getByRole("button", { name: "AC", exact: true }).click();
    await page.locator("#status", { hasText: /logic|signal/ }).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/logic-ac.png` });
  },

  async "logic on a phone, in the dark"() {
    const { page, says, example, part } = await visit({ width: 360, height: 740, options: { hasTouch: true, colorScheme: "dark" } });
    await example("Logic: a shift");
    await says("Solved from 0 to 14 µs");
    await part("U2").tap();
    const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
    assert.ok(overflow <= 0, `page is ${overflow}px too wide`);
    if (shots) await page.screenshot({ path: `${shots}/logic-phone.png`, fullPage: true });
    await example("Live: count");
    await says("Running");
    await page.waitForTimeout(1200);
    if (shots) await page.screenshot({ path: `${shots}/logic-phone-live.png`, fullPage: true });
  },

  async "editing: a box selects several, which move, turn and go as one"() {
    const { page, drag, example, says, part } = await visit();
    const title = () => page.locator("#panel h2").textContent(), key = (k) => page.keyboard.press(`ControlOrMeta+${k}`);
    await example("Logic: a shift");
    await says("Solved from 0 to 14 µs");
    const rows = () => page.locator("#waves path[data-row]").evaluateAll((all) => all.map((path) => path.getAttribute("d")).join());
    const before = await rows(), places = () => page.evaluate(() => JSON.parse(localStorage.getItem("komvos.circuit") ?? "{}").parts?.map(([, name, x, y, rot]) => `${name} ${x} ${y} ${rot}`));
    await drag([12, 3], [17, 11]);
    assert.equal(await title(), "2 parts, 1 wire"); // R1, its ground, and the wire above
    if (shots) await page.screenshot({ path: `${shots}/edit-box.png` });
    await part("U1").click({ modifiers: ["Shift"] });
    assert.equal(await title(), "3 parts, 2 wires"); // and what lies between them
    await drag([8, 5], [8, 2]);
    assert.equal(await title(), "3 parts, 2 wires");
    assert.ok((await places()).includes("U1 8 2 0") && (await places()).includes("R1 14 4 1"), String(await places()));
    await page.waitForFunction((old) => [...document.querySelectorAll("#waves path[data-row]")].map((path) => path.getAttribute("d")).join() === old, before);
    // Arrow keys and four turns bring it back to where it is.
    const there = await places();
    for (const k of ["ArrowUp", "ArrowDown", " ", " ", " ", " "]) await page.keyboard.press(k);
    assert.deepEqual(await places(), there);
    await part("U1").click(); // one out of the group
    assert.equal(await title(), "U1");
    await key("a");
    assert.match(await title(), /^13 parts, \d+ wires$/);
    await page.keyboard.press("Delete");
    assert.equal(await page.locator("[data-part]").count(), 0);
    await key("z");
    assert.equal(await page.locator("[data-part]").count(), 13);
    await page.mouse.move(500, 200); // empty grid
    const view = () => page.locator("#canvas").getAttribute("viewBox"), old = await view();
    await page.mouse.wheel(0, 100);
    await page.waitForFunction((was) => document.getElementById("canvas").getAttribute("viewBox") !== was, old);
  },

  async "editing: copy and paste, here and in another tab"() {
    const { context, page, example, says, part } = await visit();
    const key = (k) => page.keyboard.press(`ControlOrMeta+${k}`), names = (p) => p.locator("[data-part]").evaluateAll((all) => all.map((e) => e.dataset.part).sort().join(" "));
    await example("Voltage divider");
    await part("R1").click();
    await key("d");
    await says("Added a copy");
    assert.equal(await names(page), "G1 R1 R2 R3 V1");
    await key("z");
    await key("a");
    await key("c");
    await says("Copied 4 parts");
    await key("v");
    await says("Added a copy");
    assert.equal(await names(page), "G1 G2 R1 R2 R3 R4 V1 V2");
    const other = await context.newPage();
    await other.goto(url);
    await other.locator("#examples-button").click();
    await other.locator("#blank").click();
    await other.keyboard.press("ControlOrMeta+v");
    await other.locator('[data-part="R2"]').waitFor();
    assert.equal(await names(other), "G1 R1 R2 V1");
    await other.getByRole("button", { name: "Run" }).click();
    await other.locator("#status", { hasText: "Solved." }).waitFor();
    // Cutting takes it away, and text from elsewhere does no harm.
    await page.bringToFront();
    await key("x");
    await says("Cut 4 parts");
    assert.equal(await names(page), "G1 R1 R2 V1");
    await page.evaluate(() => navigator.clipboard.writeText("shopping list"));
    await key("v");
    await says("That is not a part of a Komvos circuit");
    // In a text box these keys belong to the text.
    await page.locator("#title").fill("My circuit");
    await page.locator("#title").selectText();
    await key("c");
    assert.equal(await page.evaluate(() => navigator.clipboard.readText()), "My circuit");
  },

  async "editing: labels join without a wire, and give their name to the results"() {
    const { page, click, says, example, part, reading } = await visit();
    await example("Blank circuit");
    for (const [k, x, y] of [["v", 0, 0], ["g", 0, 4], ["r", 12, 0], ["g", 14, 2]]) {
      await page.keyboard.press(k);
      await click(x, y);
    }
    await page.keyboard.press("w");
    for (const [x, y] of [[0, 2], [0, 4], [14, 0], [14, 2]]) await click(x, y);
    const label = async (x, y, name) => {
      await page.keyboard.press("Escape");
      await page.keyboard.press("f");
      await click(x, y);
      await page.keyboard.type(name); // its box is ready for typing
      await page.keyboard.press("Enter");
    };
    await label(0, -2, "IN");
    await page.getByRole("button", { name: "Run" }).click();
    await part("R1").click();
    assert.equal(await reading("Voltage across"), "0 V");
    await label(10, 0, "in");
    await page.locator("#panel", { hasText: "Joined to the other label with this name." }).waitFor();
    await part("R1").click();
    await page.locator("#panel dd", { hasText: /^5 V$/ }).waitFor();
    await part("NL1").click();
    assert.equal(await reading("Voltage"), "5 V");
    assert.equal(await page.locator(".area.lit").count(), 1); // the other one is pointed out
    if (shots) await page.screenshot({ path: `${shots}/edit-labels.png` });
    await page.locator("#value").fill("A B;");
    await page.locator("#panel", { hasText: "Use up to 12 letters" }).waitFor();
    await page.getByRole("button", { name: "Show the maths" }).click();
    await page.locator("#maths", { hasText: "IN" }).waitFor();
    // Curves and the timing diagram.
    await example("Named nets");
    await says("Solved from 0 to 14 µs");
    assert.deepEqual(await page.locator("#waves .name").evaluateAll((all) => all.map((t) => t.firstChild.textContent)), ["DATA", "CLK", "Q1", "Q2", "Q3"]);
    if (shots) await page.screenshot({ path: `${shots}/edit-named.png` });
    await page.locator("#plot").getByRole("button", { name: "Curves" }).click();
    await page.locator('#legend [data-signal="V(CLK)"]').waitFor();
  },

  async "editing: a finger still moves the view"() {
    const { context, page, example } = await visit({ options: { hasTouch: true } });
    await example("Voltage divider");
    const view = () => page.locator("#canvas").getAttribute("viewBox"), before = await view(), client = await context.newCDPSession(page);
    const touch = (type, x, y) => client.send("Input.dispatchTouchEvent", { type, touchPoints: type === "touchEnd" ? [] : [{ x, y }] });
    await touch("touchStart", 300, 300);
    for (const x of [320, 350, 400]) await touch("touchMove", x, 330);
    await touch("touchEnd");
    assert.notEqual(await view(), before);
    assert.equal(await page.locator("#panel h2").textContent(), "Circuit");
  },

  async "op-amp: a named one is real, and a slew rate needs a speed"() {
    const { page, says, example, part } = await visit();
    await example("Real op-amp");
    await part("X1").click();
    await page.getByText("Limits of a real one").click();
    assert.equal(await page.getByLabel("Slew rate").inputValue(), "500k");
    await page.locator("#panel select").first().selectOption("TL072");
    await says("Currents balance at every node.");
    assert.equal(await page.getByLabel("Slew rate").inputValue(), "13meg");
    await page.getByLabel("Slew rate").fill("0.5V/us");
    await page.locator("#panel", { hasText: "0.5 V/µs" }).waitFor();
    await says("Currents balance at every node.");
    if (shots) await page.screenshot({ path: `${shots}/opamp-real.png` });
    await page.getByLabel("Gain-bandwidth").fill("");
    await page.locator("#value-note", { hasText: "slew rate needs" }).waitFor();
  },

  async "spectrum: bars, table and distortion, with and without feedback"() {
    const { page, says, example } = await visit();
    const thd = async (name) => (await page.locator(".distortions button", { hasText: name }).locator("b").textContent());
    await example("Distortion: a push-pull");
    await says("These are the harmonics of 1 kHz");
    const open = parseFloat(await thd("V(out)"));
    assert.ok(Math.abs(open - 14.56) < 0.05, String(open));
    assert.match(await thd("V(in)"), /^under /); // a pure sine is never called exactly 0
    if (shots) await page.screenshot({ path: `${shots}/spectrum.png` });
    // A row of the table, the bars and the drawing point at the same harmonic.
    await page.locator("#harmonics tr[data-harmonic]", { hasText: "3 kHz" }).first().click();
    await page.locator("#cursor", { hasText: "harmonic 3" }).waitFor();
    await page.locator("#waves").focus();
    await page.keyboard.press("ArrowRight");
    await page.locator("#cursor", { hasText: "harmonic 4" }).waitFor();
    const saved = page.waitForEvent("download");
    await page.locator("#csv").click();
    const csv = readFileSync(await (await saved).path(), "utf8");
    assert.ok(csv.trim().split("\n").length > 20, csv.slice(0, 200));
    await example("Distortion: feedback closes");
    // Feedback leaves a five-hundredth of it.
    await page.locator(".distortions button", { hasText: /V\(out\)\s*0\.028/ }).waitFor();
    // The same circuit as curves, and back by a link that remembers the view.
    await page.getByRole("button", { name: "Curves" }).first().click();
    await says("Solved from 0 to 5 ms");
    assert.equal(await page.locator("#harmonics").isVisible(), false);
    await page.getByRole("button", { name: "Undo" }).click();
    await says("These are the harmonics of 1 kHz");
    await page.getByRole("button", { name: "Show the maths" }).click();
    await page.locator("#maths", { hasText: "whole last period" }).waitFor();
    assert.ok((await page.locator("#waves").boundingBox()).width > 200);
  },

  async "spectrum: says when the wave has not settled, and what it cannot do"() {
    const { page, says, example } = await visit();
    await example("Real op-amp");
    await says("Currents balance at every node.");
    await page.getByRole("button", { name: "Spectrum" }).first().click();
    await says("the last two periods are not alike");
    await page.locator("#stop").fill("60u");
    await page.keyboard.press("Enter");
    await says("at least two periods");
    assert.equal(await page.locator("#harmonics").isVisible(), false);
    await page.locator("#stop").fill("2m");
    await page.keyboard.press("Enter");
    await says("These are the harmonics of 20 kHz");
  },

  async "spectrum on a phone, in the dark"() {
    const { page, says, example } = await visit({ width: 390, height: 844, options: { colorScheme: "dark" } });
    await example("Distortion: a transistor");
    await says("These are the harmonics of 1 kHz");
    await page.locator("#harmonics").scrollIntoViewIfNeeded();
    const [bars, table] = [await page.locator("#waves").boundingBox(), await page.locator("#harmonics").boundingBox()];
    assert.ok(table.y >= bars.y + bars.height - 1);
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth), 390);
    if (shots) await page.screenshot({ path: `${shots}/spectrum-phone.png` });
  },

  async "pictures: PNG, SVG and paper, light on a dark page"() {
    const { page, example, says } = await visit({ options: { colorScheme: "dark" } });
    const save = async (id) => {
      await page.getByRole("button", { name: "Share" }).click();
      const [file] = await Promise.all([page.waitForEvent("download"), page.locator(id).click()]);
      return { name: file.suggestedFilename(), bytes: readFileSync(await file.path()) };
    };
    await example("RC filter with a sine");
    await says("Solved from 0");
    await page.locator('#legend [aria-pressed="true"]').first().waitFor();
    const drawn = await save("#picture-svg"), text = drawn.bytes.toString();
    assert.equal(drawn.name, "rc-filter-with-a-sine.svg");
    // It leans on nothing outside itself, and other programs understand its colours.
    for (const word of ["var(", "color-mix", "oklab", "light-dark", "class=", "data-part", "http://localhost"]) assert.ok(!text.includes(word), `the SVG has ${word}`);
    const facts = await page.evaluate((source) => {
      const all = new DOMParser().parseFromString(source, "image/svg+xml"), said = [...all.querySelectorAll("text")].map((t) => t.textContent);
      return { bad: all.querySelector("parsererror")?.textContent, first: all.querySelector("rect").getAttribute("fill"), said, colours: [...all.querySelectorAll("[stroke]")].map((e) => e.getAttribute("stroke")) };
    }, text);
    assert.equal(facts.bad, undefined);
    assert.equal(facts.first, "#ffffff");
    assert.ok(facts.said.some((t) => t.startsWith("R1")) && facts.said.some((t) => /^V\(n\d\)$/.test(t)) && facts.said.some((t) => t.startsWith("Values at")), facts.said.join(" | "));
    assert.ok(facts.colours.includes("#17303a") && !facts.colours.includes("#e3eeea"), "it is dark");
    const png = await save("#picture-png");
    assert.equal(png.bytes.subarray(1, 4).toString(), "PNG");
    const size = [png.bytes.readUInt32BE(16), png.bytes.readUInt32BE(20)];
    assert.ok(size[0] > 1500 && size[0] * size[1] <= 16e6, String(size));
    // Without the curves it is less high.
    await page.getByRole("button", { name: "Share" }).click();
    await page.getByLabel("Drawing", { exact: true }).check();
    await page.keyboard.press("Escape");
    assert.ok((await save("#picture-png")).bytes.readUInt32BE(20) < size[1] - 300);
    // On paper there is only the circuit, and the page comes back after it.
    const pdf = await page.pdf({ format: "A4" });
    assert.equal(pdf.toString("latin1").match(/\/Type \/Page\b/g).length, 1);
    assert.equal(await page.locator("#paper *").count(), 0);
    assert.ok(await page.locator("#canvas").isVisible());
  },

  async "import: a file with several models, one placed and solved"() {
    const { page, click, says, example, part, reading } = await visit();
    await example("Blank circuit");
    await page.keyboard.press("j");
    await page.locator("#import input[type=file]").setInputFiles(model("small-signal.lib"));
    await page.getByText("small-signal.lib: 4 models.").waitFor();
    await page.locator("#models button", { hasText: "K3904-N" }).click();
    assert.deepEqual(await page.locator("#model select").evaluateAll((all) => all.map((s) => s.value)), ["NPN", "c", "b", "e"]);
    await page.getByRole("button", { name: "Place it" }).click();
    assert.ok(!await page.locator("#import").isVisible());
    // An emitter follower: collector at 5 V, base through 10 kOhm, 1 kOhm below.
    await click(0, 0);
    await page.keyboard.press("Escape");
    await part("X1").first().waitFor();
    await page.keyboard.press("j");
    await page.locator("#import .choices button", { hasText: "K3904_N" }).waitFor();
    await page.locator("#model-text").fill(".model MINE D(IS=1n N=1.8)");
    await page.getByRole("button", { name: "Place it" }).click();
    await click(10, 0);
    await page.keyboard.press("Escape");
    assert.match(await part("X2").first().getAttribute("aria-label"), /MINE/);
    // Choosing a pin that is taken swaps the two.
    await part("X1").first().click();
    await page.locator("#panel summary", { hasText: "Pins" }).click();
    await page.locator("#panel").getByLabel("Collector").selectOption("e");
    assert.equal(await page.locator("#panel").getByLabel("Emitter").inputValue(), "c");
    await page.keyboard.press("Escape");
    await page.getByRole("button", { name: "Undo" }).click();
    await part("X1").first().click();
    await page.locator("#panel summary", { hasText: "Pins" }).click();
    assert.equal(await page.locator("#panel").getByLabel("Collector").inputValue(), "c");
  },

  async "import: the button has its own strip on a low screen, so pins never show through beside it"() {
    const { page } = await visit({ width: 1100, height: 560 });
    await page.keyboard.press("j");
    await page.locator("#import input[type=file]").setInputFiles(new URL("../../validation/models/bipolar-opamp.sub", import.meta.url).pathname);
    await page.locator("#place-model").waitFor();
    const seen = await page.evaluate(() => {
      const box = document.querySelector("#import"), button = document.querySelector("#place-model").getBoundingClientRect();
      box.scrollTop = 0;
      const end = box.getBoundingClientRect();
      const under = [];
      for (let y = button.top; y < end.bottom - 2; y += 3) under.push(document.elementFromPoint(button.right + 40, y)?.className);
      return { scrolls: box.scrollHeight > box.clientHeight + 20, under: [...new Set(under)] };
    });
    assert.deepEqual(seen, { scrolls: true, under: ["place"] });
    if (shots) await page.screenshot({ path: `${shots}/import-low.png` });
  },

  async "import: what cannot be used says why, and what lacks something stays marked"() {
    const { page, click, says, example, part } = await visit();
    await example("Blank circuit");
    await page.locator("#import-button").click();
    await page.locator("#model-text").fill(".subckt F a b\nE1 a 0 VALUE={ddt(V(b))*2}\n.ends\n");
    await page.getByText("Komvos cannot use this model: E1").waitFor();
    assert.equal(await page.locator("#place-model").count(), 0);
    await page.locator("#model-text").fill("nothing of use");
    await page.locator("#import-note.bad").waitFor();
    await page.locator("#model-text").fill("* Copyright Example Works\n.model DLACK D(IS=1n N=1.8 RS=0.5 IKF=0.1)");
    await page.getByText("IKF: less current").waitFor();
    await page.getByRole("button", { name: "Use it anyway, marked as approximate" }).click();
    // A source, a resistor and the diode side by side, joined where their pins meet.
    await click(4, 0);
    await page.keyboard.press("r");
    await click(0, 0);
    await page.keyboard.press("g");
    await click(6, 0);
    await page.keyboard.press("v");
    await click(-2, 2);
    await page.keyboard.press("g");
    await click(-2, 4);
    await page.keyboard.press("Escape");
    await page.getByRole("button", { name: "Run", exact: true }).click();
    await says("Solved.");
    await says("These results are approximate: X1 (DLACK)");
    assert.match(await part("X1").first().getAttribute("aria-label"), /approximate/);
    await part("X1").first().click();
    await page.locator("#panel", { hasText: "Komvos leaves out" }).waitFor();
    // In live mode, a transient and AC as well.
    await page.getByRole("button", { name: "Live", exact: true }).click();
    await says("These results are approximate");
    await page.getByRole("button", { name: "Stop", exact: true }).click();
    await page.getByRole("button", { name: "Transient" }).click();
    await page.getByRole("button", { name: "Run", exact: true }).click();
    await says("Solved from 0");
    await says("These results are approximate");
    await page.getByRole("button", { name: "Show the maths" }).click();
    await page.getByText("Not for circuits with an imported part").waitFor();
    // Sharing warns, and the link keeps the model with its mark.
    await page.getByRole("button", { name: "Share" }).click();
    await page.locator("#licence", { hasText: "Copyright Example Works" }).waitFor();
    await page.waitForFunction(() => document.querySelector("#link").value !== "");
    const link = await page.locator("#link").inputValue();
    const [file] = await Promise.all([page.waitForEvent("download"), page.getByRole("button", { name: "Download netlist" }).click()]);
    const netlist = readFileSync(await file.path(), "utf8");
    assert.match(netlist, /^\* DLACK is approximate: IKF/m);
    assert.match(netlist, /^X1 .* DLACK$/m);
    const other = await visit({ link });
    await other.page.getByRole("button", { name: "Run", exact: true }).click();
    await other.says("These results are approximate: X1 (DLACK)");
  },

  async "import: the settings of a model change one part, with undo, and what makes no sense is explained"() {
    const { page, says, example, part } = await visit();
    await example("From a model file: a varistor");
    await says("Solved from 0 to 400 µs");
    await part("X2").first().click();
    const box = (name) => page.locator("#panel .settings").getByLabel(name);
    assert.deepEqual([await box("VN").inputValue(), await box("ALPHA").inputValue()], ["20", "9"]);
    if (shots) await page.screenshot({ path: `${shots}/settings.png` });
    const netlist = async () => {
      await page.getByRole("button", { name: "Share" }).click();
      const [file] = await Promise.all([page.waitForEvent("download"), page.getByRole("button", { name: "Download netlist" }).click()]);
      await page.keyboard.press("Escape");
      return readFileSync(await file.path(), "utf8");
    };
    assert.match(await netlist(), /I=1\.953125e-15\*/);
    await box("VN").fill("40");
    await page.keyboard.press("Tab");
    assert.equal(await page.evaluate(() => document.activeElement.id), "setting-1");
    await page.locator("#status", { hasText: "Solved from 0 to 400 µs" }).waitFor();
    await page.waitForFunction(() => document.querySelector("#panel")?.textContent.includes("KMOV"));
    // 1 mA / 40^9, twice as high a voltage for the same current.
    assert.match(await netlist(), /I=3\.814697265625e-18\*/);
    // In words that a file can hold too.
    await box("VN").fill("{10*3}");
    await page.keyboard.press("Enter");
    await page.waitForTimeout(300);
    assert.equal(await box("VN").inputValue(), "{10*3}");
    await box("VN").fill("much");
    await page.keyboard.press("Enter");
    await page.locator("#setting-note", { hasText: "VN stays {10*3}" }).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/settings-refused.png` });
    // The file's own value again, and back.
    await box("VN").fill("");
    await page.keyboard.press("Enter");
    await page.waitForFunction(() => document.querySelector("#setting-0").value === "20");
    await page.keyboard.press("Escape");
    await page.getByRole("button", { name: "Undo" }).click();
    await part("X2").first().click();
    assert.equal(await box("VN").inputValue(), "{10*3}");
    // A file with settings says so before the part is placed.
    await page.keyboard.press("Escape");
    await page.keyboard.press("j");
    await page.locator("#import input[type=file]").setInputFiles(model("behavioural.lib"));
    await page.getByText("behavioural.lib: 9 models.").waitFor();
    await page.locator("#models button", { hasText: "KOPA" }).click();
    await page.locator("#model-settings", { hasText: "GBW = 1meg, SR = 2, GAIN = 100k" }).waitFor();
    if (shots) await page.screenshot({ path: `${shots}/settings-import.png` });
  },

  async "import: the example with an op-amp from a file, live and on a phone in the dark"() {
    const { page, says, example, part, reading } = await visit();
    await example("From a model file: an op-amp");
    await says("Solved from 0 to 150 µs");
    await part("X1").first().click();
    assert.match(await reading("+ supply"), /^15 V, 1\.6\d+ mA in$/);
    assert.match(await reading("Power"), /absorbed$/);
    await page.getByRole("button", { name: "Live", exact: true }).click();
    await says("Running.");
    assert.equal(await page.getByText("approximate").count(), 0);
    const phone = await visit({ width: 390, height: 780, options: { colorScheme: "dark", hasTouch: true, isMobile: true } });
    await phone.example("From a model file: an op-amp");
    await phone.says("Solved from 0 to 150 µs");
    assert.ok(await phone.page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
    if (shots) await phone.page.screenshot({ path: `${shots}/import-phone.png` });
  },
};

let failed = 0;
try {
  // Each check is a separate visitor, so several can run at once. Half the
  // processors, because every page also has a solver of its own.
  const word = process.argv[2] ?? "", queue = Object.entries(checks).filter(([name]) => name.includes(word));
  await Promise.all(Array.from({ length: Math.min(8, Math.max(4, availableParallelism() >> 1)) }, async () => {
    for (let next = queue.shift(); next; next = queue.shift()) {
      const [name, check] = next, open = [];
      try {
        await visitors.run(open, check);
        console.log(`ok: ${name}`);
      } catch (error) {
        ++failed;
        if (shots) await Promise.all(open.flatMap((c) => c.pages()).map((p, i) => p.screenshot({ path: `${shots}/failed-${i}.png` }).catch(() => {})));
        console.log(`FAILED: ${name}\n  ${String(error.stack).split("\n").filter((l) => !l.includes("node_modules")).slice(0, 14).join("\n  ")}`);
      } finally {
        await Promise.all(open.map((context) => context.close()));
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
