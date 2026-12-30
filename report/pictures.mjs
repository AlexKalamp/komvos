// Pictures of the live screen, for the report and the README. Build the site first
// (cd web && npm run build). Saves:
//   report/pictures/screen.png and maths.png
//   assets/demo.png   a short animation (APNG: a PNG that browsers and GitHub play)
import { mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { createRequire } from "node:module";
import { crc32 } from "node:zlib";

const web = createRequire(new URL("../web/package.json", import.meta.url));
const { chromium } = web("playwright-core");
const { preview } = await import(web.resolve("vite"));
const path = (name) => new URL(`../${name}`, import.meta.url).pathname;

/** Joins PNG pictures of one size into an animation. Each frame is [png, milliseconds]. */
function animate(frames) {
  const chunks = (png) => {
    const out = [];
    for (let at = 8; at < png.length;) {
      const length = png.readUInt32BE(at);
      out.push([png.toString("latin1", at + 4, at + 8), png.subarray(at + 8, at + 8 + length)]);
      at += length + 12;
    }
    return out;
  };
  const chunk = (type, data) => {
    const out = Buffer.alloc(data.length + 12);
    out.writeUInt32BE(data.length, 0);
    out.write(type, 4, "latin1");
    data.copy(out, 8);
    out.writeUInt32BE(crc32(out.subarray(4, data.length + 8)), data.length + 8);
    return out;
  };
  const numbers = (...values) => {
    const out = Buffer.alloc(4 * values.length);
    values.forEach((v, i) => out.writeUInt32BE(v, 4 * i));
    return out;
  };
  const header = chunks(frames[0][0]).find(([type]) => type === "IHDR")[1];
  const out = [Buffer.from("89504e470d0a1a0a", "hex"), chunk("IHDR", header), chunk("acTL", numbers(frames.length, 0))];
  let sequence = 0;
  frames.forEach(([png, milliseconds], i) => {
    if (!chunks(png).find(([type]) => type === "IHDR")[1].equals(header)) throw new Error("frames differ in size or format");
    // Size, position, then the delay as a fraction of a second, and "replace everything".
    const delay = Buffer.alloc(6);
    delay.writeUInt16BE(milliseconds, 0);
    delay.writeUInt16BE(1000, 2);
    out.push(chunk("fcTL", Buffer.concat([numbers(sequence++), header.subarray(0, 8), numbers(0, 0), delay])));
    for (const [type, data] of chunks(png)) {
      if (type !== "IDAT") continue;
      out.push(i === 0 ? chunk("IDAT", data) : chunk("fdAT", Buffer.concat([numbers(sequence++), data])));
    }
  });
  out.push(chunk("IEND", Buffer.alloc(0)));
  return Buffer.concat(out);
}

const server = await preview({ root: path("web"), base: "/komvos/", preview: { port: 4181 } });
const browser = await chromium.launch({ channel: "chrome" });
try {
  mkdirSync(path("report/pictures"), { recursive: true });
  const open = async (options) => {
    const page = await browser.newPage({ colorScheme: "light", ...options });
    page.setDefaultTimeout(5000);
    await page.goto("http://localhost:4181/komvos/");
    await page.locator("#status", { hasText: "Solved." }).waitFor();
    return page;
  };
  const example = async (page, name, says = "Solved") => {
    await page.getByRole("button", { name: "Examples" }).click();
    await page.locator("#examples button", { hasText: new RegExp(`^${name}`) }).first().click();
    await page.locator("#status", { hasText: says }).waitFor();
  };
  const move = async (page, share) => {
    const box = await page.locator("#waves").boundingBox();
    await page.mouse.move(box.x + 60 + share * (box.width - 75), box.y + box.height / 2);
  };

  const sharp = await open({ viewport: { width: 1100, height: 760 }, deviceScaleFactor: 2 });
  await example(sharp, "Bridge rectifier");
  await move(sharp, 0.62);
  await sharp.waitForTimeout(300);
  await sharp.screenshot({ path: path("report/pictures/screen.png") });
  await example(sharp, "Voltage divider");
  await sharp.getByRole("button", { name: "Show the maths" }).click();
  await sharp.locator("#maths table").first().waitFor();
  await sharp.waitForTimeout(300);
  await sharp.screenshot({ path: path("report/pictures/maths.png") });

  await sharp.getByRole("button", { name: "Show the maths" }).click();
  await example(sharp, "Sweep: the curves of a transistor");
  await sharp.waitForTimeout(300);
  await sharp.screenshot({ path: path("report/pictures/sweep.png") });

  await example(sharp, "Logic: a counter that starts again");
  await sharp.waitForTimeout(300);
  await sharp.screenshot({ path: path("report/pictures/timing.png") });

  await example(sharp, "From a model file", "Solved from 0");
  await sharp.keyboard.press("j");
  await sharp.locator("#import input[type=file]").setInputFiles(path("validation/models/bipolar-opamp.sub"));
  await sharp.getByText("bipolar-opamp.sub: one model").waitFor();
  await sharp.waitForTimeout(300);
  await sharp.screenshot({ path: path("report/pictures/import.png") });
  await sharp.keyboard.press("Escape");

  await example(sharp, "Distortion: a push-pull stage", "These are the harmonics");
  await sharp.waitForTimeout(300);
  await sharp.screenshot({ path: path("report/pictures/spectrum.png") });

  // The end of the steps of a resonant circuit, without the rest of the page.
  await example(sharp, "Resonance");
  await sharp.getByRole("button", { name: "Show the maths" }).click();
  await sharp.getByRole("button", { name: "Step by step" }).click();
  await sharp.locator("#steps li", { hasText: "The general formula" }).waitFor();
  const style = await sharp.addStyleTag({ content: "#maths { position: fixed; inset: 0; z-index: 9; background: var(--bar); } #maths-view, #maths > p, #steps li:nth-child(-n+6) { display: none; } #steps { counter-reset: step 6; }" });
  await sharp.setViewportSize({ width: 760, height: 665 });
  await sharp.waitForTimeout(300);
  await sharp.screenshot({ path: path("report/pictures/steps.png") });
  await style.evaluate((s) => s.remove());
  await sharp.setViewportSize({ width: 1100, height: 760 });
  await sharp.getByRole("button", { name: "Show the maths" }).click();

  await example(sharp, "Live: turn up the volume", "Running");
  await sharp.locator("#clock", { hasText: /^\d\d(\.\d+)? ms/ }).waitFor({ timeout: 20000 });
  // Turned up from 10 to 60 per cent while it runs, and paused when the change is in the middle.
  await sharp.locator('[data-part="RP1"]').click();
  await sharp.locator("#panel input[type=range]").fill("60");
  await sharp.waitForTimeout(2500);
  await sharp.getByRole("button", { name: "Pause" }).click();
  await sharp.waitForTimeout(300);
  await sharp.screenshot({ path: path("report/pictures/live.png") });

  const page = await open({ viewport: { width: 920, height: 700 } });
  const frames = [];
  const hold = async (milliseconds) => {
    await page.waitForTimeout(120);
    frames.push([await page.screenshot(), milliseconds]);
  };
  await hold(1500);
  await page.getByRole("button", { name: "Show the maths" }).click();
  await hold(1800);
  await page.getByRole("button", { name: "Show the maths" }).click();
  await example(page, "Bridge rectifier");
  for (let i = 0; i <= 14; i++) {
    await move(page, 0.3 + i * 0.03);
    await hold(i === 0 ? 900 : 130);
  }
  await hold(900);
  await example(page, "Fifth-order radio filter");
  for (let i = 0; i <= 10; i++) {
    await move(page, 0.35 + i * 0.03);
    await hold(i === 0 ? 900 : 130);
  }
  await hold(1500);
  const demo = animate(frames);
  writeFileSync(path("assets/demo.png"), demo);
  console.log(`assets/demo.png: ${frames.length} frames, ${(demo.length / 1e6).toFixed(1)} MB`);
} finally {
  await browser.close();
  await server.close();
}
