// Prints an HTML file to PDF with the installed Chrome: node print.mjs in.html out.pdf
import { createRequire } from "node:module";
import { resolve } from "node:path";
import { pathToFileURL } from "node:url";

const { chromium } = createRequire(new URL("../web/package.json", import.meta.url))("playwright-core");
const [input, output] = process.argv.slice(2);
const browser = await chromium.launch({ channel: "chrome" });
try {
  const page = await browser.newPage();
  await page.goto(pathToFileURL(resolve(input)).href);
  await page.evaluate(() => document.fonts.ready);
  await page.pdf({
    path: output, preferCSSPageSize: true, printBackground: true, displayHeaderFooter: true, tagged: true, outline: true,
    headerTemplate: "<span></span>",
    footerTemplate: '<div style="width:100%;text-align:center;font:8pt sans-serif;color:#526a72"><span class="pageNumber"></span></div>',
  });
} finally {
  await browser.close();
}
