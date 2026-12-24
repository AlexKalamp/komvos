// Opens the built site in the installed Chrome and uses it like a person would.
// Run "npm run build" first.
import assert from "node:assert/strict";
import { chromium } from "playwright-core";
import { preview } from "vite";

// Served from a subfolder, as GitHub Pages does.
const server = await preview({ base: "/komvos/", preview: { port: 4179 } });
const browser = await chromium.launch({ channel: "chrome" });
try {
  const page = await browser.newPage({ viewport: { width: 1100, height: 900 } });
  page.setDefaultTimeout(10_000);
  const problems = [];
  page.on("pageerror", (error) => problems.push(String(error)));
  page.on("console", (message) => message.type() === "error" && problems.push(message.text()));
  page.on("requestfailed", (request) => problems.push(`failed: ${request.url()}`));
  page.on("response", (response) => response.status() >= 400 && problems.push(`${response.status()}: ${response.url()}`));

  const status = page.locator(".status");
  const cell = (name) => page.getByRole("row", { name: new RegExp(`^${name}\\b`) }).getByRole("cell");
  const solved = () => page.locator(".status.solved").waitFor({ timeout: 10_000 });
  const run = async (text) => {
    // Set directly: simulated typing takes minutes for thousands of lines.
    await page.locator("#netlist").evaluate((box, value) => { box.value = value; }, text);
    await page.getByRole("button", { name: "Run" }).click();
  };

  await page.goto("http://localhost:4179/komvos/");
  await solved();
  assert.equal(await cell("out").textContent(), "7.5 V");
  assert.equal(await cell("V1").textContent(), "-2.5 mA");
  console.log("ok: the divider is solved when the page opens");
  if (process.env.SCREENSHOTS) await page.screenshot({ path: `${process.env.SCREENSHOTS}/desktop.png` });

  await run("I1 0 a 2m\nR1 a 0 1k\n");
  await solved();
  assert.equal(await cell("a").textContent(), "2 V");
  console.log("ok: a typed circuit is solved");

  await page.locator("#examples").selectOption({ label: "parallel-sources" });
  await page.locator(".status.failed").waitFor();
  assert.match(await page.locator(".diagnostics").textContent(), /^Line 3: voltage sources V2, V1 form a loop/);
  assert.equal(await page.locator("table").count(), 0);
  console.log("ok: a wrong circuit shows its error and no numbers");

  await page.locator("#examples").selectOption({ label: "10-extreme-values" });
  await page.locator(".status.warning").waitFor();
  console.log("ok: a sensitive circuit shows a warning");

  await run('<img src=x onerror="document.title=1"> a 0 1');
  await page.locator(".status.failed").waitFor();
  assert.equal(await page.locator("#output img").count(), 0);
  console.log("ok: typed HTML stays text");

  // The largest grid allowed, with random links so the matrix fills up.
  const big = ["V1 n0 0 1"];
  for (let i = 0; i < 1990; ++i)
    for (const j of [i + 1, (i * 7919 + 13) % 1990, (i * 104729 + 7) % 1990]) big.push(`R${big.length} n${i} n${j} 1k`);
  big.push("Rg n5 0 1k");
  await run(big.join("\n"));
  const ticks = await page.evaluate(() => new Promise((done) => {
    let count = 0;
    const timer = setInterval(() => ++count, 10);
    setTimeout(() => { clearInterval(timer); done(count); }, 200);
  }));
  assert.equal(await status.textContent(), "Running");
  assert.ok(ticks >= 10, `the page froze: ${ticks} ticks`);
  await page.getByRole("button", { name: "Cancel" }).click();
  assert.equal(await status.textContent(), "Cancelled");
  await run("I1 0 a 3m\nR1 a 0 1k\n");
  await solved();
  assert.equal(await cell("a").textContent(), "3 V");
  console.log("ok: a long run leaves the page usable, can be cancelled, and the next run works");

  await run(big.join("\n"));
  await page.locator(".status.solved, .status.warning, .status.failed").waitFor({ timeout: 60_000 });
  assert.equal(await page.locator(".status.failed").count(), 0, await page.locator("#output").textContent());
  console.log(`   largest circuit: ${await page.locator(".note").last().textContent()}`);

  await page.setViewportSize({ width: 360, height: 740 });
  await page.emulateMedia({ colorScheme: "dark" });
  await page.reload();
  await solved();
  const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
  assert.ok(overflow <= 0, `page is ${overflow}px too wide on a phone`);
  if (process.env.SCREENSHOTS) await page.screenshot({ path: `${process.env.SCREENSHOTS}/phone.png`, fullPage: true });
  console.log("ok: fits a phone screen");

  assert.deepEqual(problems, []);
  console.log("ok: no errors in the console");
} finally {
  await browser.close();
  await server.close();
}
