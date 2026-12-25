// Draws the PNG icons that phones and desktops ask for, from assets/icon.svg.
// Only needed again if the icon changes: node offline/make-icons.mjs
import { readFileSync } from "node:fs";
import { chromium } from "playwright-core";

const icon = readFileSync(new URL("../../assets/icon.svg", import.meta.url), "utf8");
// Some systems cut the icon to their own shape. For them the colour fills the
// whole square, and the letter stays inside the middle 80%.
const full = icon.replace(/ rx="\d+"/, "");
const cut = full.replace('font-size="32"', 'font-size="28"');
if (full === icon || cut === full) throw new Error("assets/icon.svg has changed shape");

const browser = await chromium.launch({ channel: "chrome" });
for (const [name, size, svg] of [["icon-192", 192, icon], ["icon-512", 512, icon], ["icon-cut-512", 512, cut], ["icon-apple-180", 180, full]]) {
  const page = await browser.newPage({ viewport: { width: size, height: size } });
  await page.setContent(`<style>body{margin:0}svg{display:block;width:100vw}</style>${svg}`);
  await page.screenshot({ path: new URL(`../public/${name}.png`, import.meta.url).pathname, omitBackground: true });
}
await browser.close();
