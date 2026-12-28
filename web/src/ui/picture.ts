// Pictures of the drawing and the curves, for reports. They are always light, and hold every colour, size and font
// themselves, so that they look the same in any program.
import regular from "@fontsource/barlow/files/barlow-latin-400-normal.woff2?url";
import medium from "@fontsource/barlow/files/barlow-latin-500-normal.woff2?url";
import semibold from "@fontsource/barlow/files/barlow-latin-600-normal.woff2?url";
import { svg } from "./draw";

/** Curves as they are on the screen. */
export interface CurvesPicture {
  readonly image: SVGElement;
  readonly width: number;
  readonly height: number;
  /** What each colour stands for. Without a colour it is a heading. */
  readonly entries: readonly { readonly colour: string; readonly text: string }[];
}

export interface Picture { readonly root: SVGSVGElement; readonly width: number; readonly height: number }

const EDGE = 16, LINE = 20;

/** Puts the drawing above the curves. note: a line under the drawing. */
export function pictureOf({ drawing, curves }: { drawing?: { image: SVGElement; note: string }; curves?: CurvesPicture }): Picture {
  const root = svg("svg", { class: "picture" }) as SVGSVGElement;
  // Sizes of text are known only once it is on the page.
  document.body.append(root);
  root.style.cssText = "position:absolute;left:-99999px;top:0";
  let y = EDGE, width = 0;
  const place = (node: SVGElement, box: { x: number; y: number; width: number; height: number }) => {
    node.setAttribute("transform", `translate(${(EDGE - box.x).toFixed(2)} ${(y - box.y).toFixed(2)})`);
    y += box.height;
    width = Math.max(width, box.width);
  };
  const say = (text: string, className: string, x: number) => {
    const node = svg("text", { class: className, x, y: y + 14 }, text) as SVGTextElement;
    root.append(node);
    return node.getComputedTextLength();
  };
  if (drawing) {
    for (const helper of drawing.image.querySelectorAll(".hit, .area, .halo, .clip title")) helper.remove();
    root.append(drawing.image);
    const { x, y: top, width: w, height: h } = (drawing.image as SVGGraphicsElement).getBBox();
    // Room for the thickness of lines, which the box leaves out.
    place(drawing.image, { x: x - 4, y: top - 4, width: w + 8, height: h + 8 });
    if (drawing.note) {
      y += 10;
      width = Math.max(width, say(drawing.note, "note", EDGE));
      y += LINE;
    }
  }
  if (curves) {
    if (drawing) y += EDGE;
    let x = EDGE;
    for (const { colour, text } of curves.entries) {
      const entry = svg("g"), label = svg("text", { class: "entry", x: colour ? 20 : 0, y: 14 }, text) as SVGTextElement;
      if (colour) entry.append(svg("path", { class: "trace", d: "M0 10H14", style: `stroke:${colour}` }));
      entry.append(label);
      root.append(entry);
      const long = label.getComputedTextLength() + (colour ? 20 : 0);
      if (x > EDGE && x + long > EDGE + curves.width) [x, y] = [EDGE, y + LINE];
      entry.setAttribute("transform", `translate(${x} ${y})`);
      x += long + 18;
    }
    if (curves.entries.length > 0) y += LINE + 4;
    // Its own edge cuts off what runs out of the screen, as on the page.
    const frame = svg("svg", { x: EDGE, y, width: curves.width, height: curves.height, viewBox: `0 0 ${curves.width} ${curves.height}` }, curves.image);
    root.append(frame);
    y += curves.height;
    width = Math.max(width, curves.width);
  }
  const size = { width: Math.ceil(width + 2 * EDGE), height: Math.ceil(y + EDGE) };
  for (const [name, value] of Object.entries({ ...size, viewBox: `0 0 ${size.width} ${size.height}` })) root.setAttribute(name, String(value));
  root.prepend(svg("rect", { width: size.width, height: size.height, style: "fill:#ffffff" }));
  // On paper the live drawing is hidden, and with it its colour fades. These need names of their own.
  for (const node of root.querySelectorAll("[id]")) node.id = `picture-${node.id}`;
  for (const node of root.querySelectorAll('[stroke^="url(#"]')) node.setAttribute("stroke", node.getAttribute("stroke")!.replace("url(#", "url(#picture-"));
  fixStyles(root);
  root.remove();
  root.removeAttribute("style");
  return { root, ...size };
}

const PAINT = ["fill", "stroke", "stop-color"] as const;
const PLAIN = ["stroke-width", "stroke-linecap", "stroke-linejoin", "stroke-dasharray", "stroke-opacity", "fill-opacity", "opacity", "paint-order"] as const;
const TEXT = ["font-family", "font-size", "font-weight", "font-variant-numeric"] as const;
/** What a program takes when nothing is written. */
const USUAL: Record<string, string> = { "stroke-width": "1px", "stroke-linecap": "butt", "stroke-linejoin": "miter", "stroke-dasharray": "none", "stroke-opacity": "1", "fill-opacity": "1", opacity: "1",
  "paint-order": "normal", stroke: "none", "stop-color": "#000000" };

/** Writes the style of every element into the element, and drops what only the page needs. */
function fixStyles(root: SVGSVGElement): void {
  const inked = new Map<string, { colour: string; alpha: number }>();
  const context = Object.assign(document.createElement("canvas"), { width: 1, height: 1 }).getContext("2d", { willReadFrequently: true })!;
  /** Any colour a browser knows, as #rrggbb. Other programs do not know the newer ways to write one. */
  const plainColour = (text: string) => {
    let found = inked.get(text);
    if (!found) {
      context.clearRect(0, 0, 1, 1);
      context.fillStyle = text;
      context.fillRect(0, 0, 1, 1);
      const [r, g, b, a] = context.getImageData(0, 0, 1, 1).data as unknown as [number, number, number, number];
      found = { colour: `#${[r, g, b].map((v) => v.toString(16).padStart(2, "0")).join("")}`, alpha: a / 255 };
      inked.set(text, found);
    }
    return found;
  };
  const all = [...root.querySelectorAll<SVGElement>("*")];
  // All are read before any is changed: a change would alter what others inherit.
  const styles = all.map((node) => {
    if (node.nodeName === "g" || node.nodeName === "svg" || node.nodeName === "linearGradient") return node.nodeName === "g" ? groupStyle(node) : [];
    const style = getComputedStyle(node), out: [string, string][] = [];
    for (const name of PAINT) {
      if ((name === "stop-color") !== (node.nodeName === "stop")) continue;
      const value = style.getPropertyValue(name);
      if (value === "none" || value.startsWith("url(")) out.push([name, value.replace(/^url\("?(.*?)"?\)$/, "url($1)")]);
      else {
        const { colour, alpha } = plainColour(value);
        out.push([name, alpha === 0 ? "none" : colour]);
        if (alpha > 0 && alpha < 1) out.push([`${name}-opacity`, alpha.toFixed(3)]);
      }
    }
    if (node.nodeName !== "stop") for (const name of PLAIN) out.push([name, style.getPropertyValue(name)]);
    if (node.nodeName === "text" || node.nodeName === "tspan") for (const name of TEXT) out.push([name, style.getPropertyValue(name)]);
    return out.filter(([name, value]) => value !== "" && value !== USUAL[name] && !(name === "font-variant-numeric" && value === "normal"));
  });
  all.forEach((node, i) => {
    for (const { name } of [...node.attributes]) if (/^(class|style|role|tabindex|aria-.*|data-.*)$/.test(name)) node.removeAttribute(name);
    for (const [name, value] of styles[i]!) node.setAttribute(name, value);
  });
}
const groupStyle = (node: SVGElement): [string, string][] => {
  const { opacity } = getComputedStyle(node);
  return opacity === "1" ? [] : [["opacity", opacity]];
};

/** The fonts as text, since a picture cannot fetch anything. */
let fonts: Promise<string> | undefined;
const loadFonts = (): Promise<string> => fonts ??= Promise.all(([[400, regular], [500, medium], [600, semibold]] as const).map(async ([weight, url]) => {
  const reader = new FileReader(), blob = await (await fetch(url)).blob();
  const data = await new Promise<string>((resolve, reject) => {
    reader.onload = () => resolve(String(reader.result));
    reader.onerror = () => reject(reader.error);
    reader.readAsDataURL(blob);
  });
  return `@font-face{font-family:Barlow;font-weight:${weight};src:url(${data.replace(/^data:[^;,]*/, "data:font/woff2")}) format("woff2")}`;
})).then((all) => all.join("")).catch((error: unknown) => {
  fonts = undefined; // try again next time
  throw error;
});

/** A file that needs nothing else. title: for screen readers. */
export async function toSvg({ root }: Picture, title = ""): Promise<string> {
  const copy = root.cloneNode(true) as SVGSVGElement;
  copy.removeAttribute("class");
  copy.prepend(svg("style", {}, await loadFonts()));
  if (title) copy.prepend(svg("title", {}, title));
  return new XMLSerializer().serializeToString(copy);
}

/** Dots per unit of the drawing: three are sharp in print. */
const SHARP = 3;
/** Browsers refuse larger pictures, or run out of memory. */
const MOST_DOTS = 16e6;

export async function toPng(picture: Picture): Promise<Blob> {
  const image = new Image(), { width, height } = picture, url = URL.createObjectURL(new Blob([await toSvg(picture)], { type: "image/svg+xml" }));
  try {
    image.src = url;
    await image.decode();
    const scale = Math.min(SHARP, Math.sqrt(MOST_DOTS / (width * height)));
    const canvas = Object.assign(document.createElement("canvas"), { width: Math.floor(width * scale), height: Math.floor(height * scale) });
    canvas.getContext("2d")!.drawImage(image, 0, 0, canvas.width, canvas.height);
    return await new Promise((resolve, reject) => canvas.toBlob((blob) => (blob ? resolve(blob) : reject(new Error("no picture"))), "image/png"));
  } finally {
    URL.revokeObjectURL(url);
  }
}
