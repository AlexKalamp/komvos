// Draws a circuit as SVG. Knows nothing about the mouse or keyboard.
import { CHIPS, type ChipKind, countOf, isChip } from "../circuit/chips";
import { type Drawing, type Part, type Point, ends, isBipolar, isDiode, isMosfet, key, meetings, pins } from "../circuit/drawing";
import { boxBody, mainPin, modelOf, readPlaced, twin } from "../circuit/imported";
import type { Nets } from "../circuit/netlist";
import type { ClipName } from "../live/instruments";
import { ledColour, namedPart } from "../circuit/named";
import { UNITS, fieldsOf, isClosed, hasValue, isSource, numberOf, parseValue, splitSpec } from "../circuit/value";
import { engineering, plain } from "../format";
import type { PartReading, Readings } from "./results";

/** Drawing units per grid step. */
export const STEP = 20;

type Attributes = Record<string, string | number>;

/** Text is always added as text, never as markup: circuits may come from others. */
export function svg(tag: string, attributes: Attributes = {}, ...children: (Node | string)[]): SVGElement {
  const node = document.createElementNS("http://www.w3.org/2000/svg", tag);
  for (const [name, value] of Object.entries(attributes)) node.setAttribute(name, String(value));
  node.append(...children);
  return node;
}

export interface Scene {
  readonly drawing: Drawing;
  readonly nets: Nets;
  readonly readings: Readings | undefined;
  readonly selectedPart: string | undefined;
  readonly selectedWires: ReadonlySet<number>;
  /** Parts that are chosen together. */
  readonly group?: ReadonlySet<string>;
  /** A net to point out, because one of its labels is selected. */
  readonly lit?: string | undefined;
  readonly badParts: ReadonlySet<string>;
  readonly badNets: ReadonlySet<string>;
  readonly clips?: readonly ClipMark[];
  /** What the meters on the drawing say, by part, if not the reading of this moment. */
  readonly meters?: ReadonlyMap<string, string>;
}

/** A clip-on probe on the drawing. */
export interface ClipMark {
  readonly name: ClipName;
  readonly at: Point;
  /** The ammeter hangs beside an upright part and below the others, clear of what is clipped to its ends. */
  readonly beside?: boolean;
}

const NAMES = { SUB: "Imported part", R: "Resistor", C: "Capacitor", L: "Inductor", V: "Voltage source", I: "Current source", D: "Diode", Z: "Zener diode", E: "LED", Q: "NPN transistor", B: "PNP transistor", M: "NMOS transistor", P: "PMOS transistor", X: "Op-amp", S: "Switch", K: "Potentiometer", T: "Transformer", O: "Oscilloscope", U: "Voltmeter", A: "Ammeter", G: "Ground", N: "Net label",
  ...Object.fromEntries(Object.entries(CHIPS).map(([kind, { title }]) => [kind, title])) as Record<ChipKind, string> } as const;

/** ac: the drawing is set up for an AC sweep, where only the size of the signal matters. */
export function shownValue(part: Part, ac = false): string {
  if (!hasValue(part.kind)) return "";
  if (part.kind === "SUB") return readPlaced(part.value)?.model ?? "";
  const named = namedPart(part.kind, part.value);
  if (named) return named.name;
  if (isChip(part.kind)) {
    // Five volts is what everybody expects.
    const volts = numberOf(part.kind, part.value, "VDD");
    return volts === undefined || volts === 5 ? "" : engineering(volts, "V");
  }
  if (part.kind === "D" || part.kind === "E") return ""; // their numbers mean little at a glance
  if (part.kind === "K") return `${engineering(numberOf("K", part.value, "R") ?? 0, "Ω")} at ${plain(numberOf("K", part.value, "POS") ?? 0, "%")}`;
  if (part.kind === "T") {
    const ratio = numberOf("T", part.value, "RATIO") ?? 1, digits = (n: number) => Number(n.toPrecision(4));
    return ratio >= 1 ? `${digits(ratio)} : 1` : `1 : ${digits(1 / ratio)}`;
  }
  if (isMosfet(part.kind)) return part.kind === "M" ? "NMOS" : "PMOS";
  const spec = splitSpec(part.kind, part.value);
  if (!spec) return part.value;
  const units = fieldsOf(part.kind, spec.shape).map((f) => f.unit);
  const shown = spec.texts.map((text, i) => {
    const value = parseValue(text);
    return value === undefined ? text : engineering(value, units[i] ?? UNITS[part.kind]);
  });
  if (part.kind === "X") {
    const [, low, high] = spec.texts.map((text) => parseValue(text) ?? 0) as [number, number, number];
    return low === -high ? `±${shown[2]}` : `${shown[1]} to ${shown[2]}`;
  }
  if (part.kind === "S") return shown[0] ? `${spec.shape === "open" ? "closes" : "opens"} at ${shown[0]}` : spec.shape;
  if (part.kind === "Z") return shown[0]!;
  if (isBipolar(part.kind)) return `gain ${spec.texts[1]}`;
  if (isSource(part.kind)) {
    const [amplitude, phase] = shown.slice(-2);
    if (ac && amplitude) {
      const steady = spec.shape === "dc" && parseValue(spec.texts[0]!) !== 0 ? `${shown[0]}, ` : "";
      return `${steady}AC ${amplitude}${phase ? ` at ${plain(parseValue(spec.texts.at(-1)!)!, "°")}` : ""}`;
    }
    if (spec.shape === "dc") return shown[0]!;
  }
  if (spec.shape === "sin") return `${shown[1]} sine, ${shown[2]}`;
  if (spec.shape === "pulse") return `${shown[0]} to ${shown[1]} pulses`;
  return shown[1] ? `${shown[0]}, from ${shown[1]}` : shown[0]!;
}

/** An imported part also says when its model leaves something out. */
const nameShown = (part: Part, { drawing }: Scene): string =>
  shownValue(part, drawing.analysis.type === "ac") + (modelOf(drawing, part)?.missing.length ? ", approximate" : "");

const ZIGZAG = "M-40 0H-30" + [0, 1, 2, 3, 4, 5].map((i) => `L${-25 + 10 * i} ${i % 2 ? 8 : -8}`).join("") + "L30 0H40";

const COIL = "M-40 0H-28" + "a7 7 0 0 1 14 0".repeat(4) + "H40";

const GATES: Partial<Record<ChipKind, { readonly outline: string; readonly inputs: number; readonly tip: number }>> = {
  NOT: { outline: "M-20 -18V18L14 0z", inputs: -20, tip: 14 },
  SCHMITT: { outline: "M-20 -18V18L14 0z", inputs: -20, tip: 14 },
  AND: { outline: "M-24 -28H-4A28 28 0 0 1 -4 28H-24z", inputs: -24, tip: 24 },
  OR: { outline: "M-26 -28H-12Q14 -26 25 0Q14 26 -12 28H-26Q-14 0 -26 -28z", inputs: -21.5, tip: 25 },
};
GATES.NAND = GATES.AND!;
GATES.NOR = GATES.XOR = GATES.OR!;
const INVERTS: readonly ChipKind[] = ["NOT", "SCHMITT", "NAND", "NOR"];

/** Turns a point with a part. */
const turnedBy = (rot: number, [x, y]: Point): Point => ([[x, y], [-y, x], [-x, -y], [y, -x]] as const)[rot % 4]!;

function chipSymbol(kind: ChipKind, rot: number, colours: readonly string[], body: string, reading: PartReading | undefined): SVGElement[] {
  const chip = CHIPS[kind], turned = svg("g", { transform: `rotate(${90 * rot})` }), out = [turned];
  const lead = (i: number, d: string) => turned.append(svg("path", { class: "w", d, style: `stroke:${colours[i] ?? body}` }));
  const line = (d: string, thin = false) => turned.append(svg("path", { class: thin ? "w thin" : "w", d, style: `stroke:${body}` }));
  const shape = GATES[kind];
  if (shape) {
    const last = chip.pins.length - 1, inverts = INVERTS.includes(kind);
    chip.pins.slice(0, last).forEach(({ at: [x, y] }, i) => lead(i, `M${x * STEP} ${y * STEP}H${shape.inputs}`));
    lead(last, `M${shape.tip + (inverts ? 9 : 0)} 0H40`);
    line(shape.outline);
    if (kind === "XOR") line("M-32 -28Q-20 0 -32 28");
    if (kind === "SCHMITT") line("M-17 5H-8V-5H-3M-12 5V-5H-8", true);
    if (inverts) turned.append(svg("circle", { class: "w", cx: shape.tip + 4.5, r: 4, style: `stroke:${body};fill:var(--film)` }));
    return out;
  }
  const [w, h] = chip.body;
  line(`M${-w} ${-h}H${w}V${h}H${-w}z`);
  chip.pins.forEach(({ name, label, at: [gx, gy] }, i) => {
    const [x, y] = [gx * STEP, gy * STEP], sideways = Math.abs(x) > w;
    const edge: Point = sideways ? [Math.sign(x) * w, y] : [x, Math.sign(y) * h];
    lead(i, `M${x} ${y}L${edge[0]} ${edge[1]}`);
    if (name === "clk") return line(`M${edge[0]} ${y - 7}l11 7l-11 7`, true);
    // The names stay upright, just inside the edge that their pin is on.
    const [ox, oy] = turnedBy(rot, edge), [lx, ly] = turnedBy(rot, [sideways ? -Math.sign(x) : 0, sideways ? 0 : -Math.sign(y)]);
    const text = name === "nq" ? "Q" : label, half = 3.7 * text.length + 4;
    const [tx, ty] = [ox + lx * half, oy + ly * 11 + 4.5];
    out.push(svg("text", { class: "pin", x: tx, y: ty, "text-anchor": "middle", style: `fill:${body}` }, text));
    if (name === "nq") out.push(svg("path", { class: "w thin", d: `M${tx - 4} ${ty - 12.5}h8`, style: `stroke:${body}` }));
  });
  const says = kind === "TIMER" ? "555" : kind === "COUNTER" && reading?.logic ? String(countOf((name) => reading.logic!.get(name))) : "";
  if (says) out.push(svg("text", { class: "letter", y: 7, "text-anchor": "middle", style: `fill:${body}` }, says));
  return out;
}

/** The most letters of a pin's name that fit into a box. */
const ROOM = 7;
function importedSymbol(part: Part, colours: readonly string[], body: string): SVGElement[] {
  const placed = readPlaced(part.value), turned = svg("g", { transform: `rotate(${90 * part.rot})` }), out = [turned];
  if (!placed) return out;
  const lead = (i: number, d: string) => turned.append(svg("path", { class: "w", d, style: `stroke:${colours[i] ?? body}` }));
  const upright = (text: string, [x, y]: Point) => {
    const [tx, ty] = turnedBy(part.rot, [x, y]);
    out.push(svg("text", { class: "pin", x: tx, y: ty + 4.5, "text-anchor": "middle", style: `fill:${body}` }, text));
  };
  if (placed.look === "OPAMP5") {
    ["M-40 20H-26", "M-40 -20H-26", "M0 -40V-18", "M0 40V18", "M27 0H40"].forEach((d, i) => lead(i, d));
    turned.append(svg("path", { class: "w", d: "M-26 -36V36L27 0z", style: `stroke:${body}` }));
    upright("+", [-17, 18]);
    upright("−", [-17, -18]);
    return out;
  }
  const { w, top, bottom } = boxBody(placed.pins.length), at = pins({ ...part, x: 0, y: 0, rot: 0 });
  turned.append(svg("path", { class: "w", d: `M${-w} ${top}H${w}V${bottom}H${-w}z`, style: `stroke:${body}` }));
  placed.pins.forEach((name, i) => {
    const [x, y] = [at[i]![0] * STEP, at[i]![1] * STEP], side = Math.sign(x);
    lead(i, `M${x} ${y}H${side * w}`);
    const text = name.length > ROOM ? `${name.slice(0, ROOM - 1)}…` : name;
    // Turned on its side the names would run into each other, so they are shorter.
    const short = part.rot % 2 ? text.slice(0, 3) : text;
    upright(short, [side * (w - (part.rot % 2 ? 11 : 3.7 * short.length + 5)), y]);
  });
  return out;
}

/** 0 or 1 beside every pin that is read or driven as such. */
function marks(part: Part, reading: PartReading | undefined): { at: Point; high: boolean; pin: string }[] {
  if (!isChip(part.kind) || !reading?.logic) return [];
  const { pins: all, box } = CHIPS[part.kind];
  return all.flatMap(({ name, at: [gx, gy] }) => {
    const high = reading.logic!.get(name);
    if (high === undefined) return [];
    const [x, y] = turnedBy(part.rot, [gx * STEP, gy * STEP]);
    // A pin on the left or right has its lead lying flat, and the mark goes above it. Else it goes beside.
    const flat = (Math.abs(gx) >= (box ? 3 : 2)) === (part.rot % 2 === 0);
    return [{ pin: name, high, at: [part.x * STEP + x + (flat ? -Math.sign(x) * 7 : 9), part.y * STEP + y + (flat ? -5 : 4 - 7 * Math.sign(y))] as Point }];
  });
}

/** How brightly an LED shines, from 0 to 1. 20 mA is full brightness. The eye judges
 *  brightness by ratios, so a tenth of the current still looks fairly bright. */
export const brightness = (amperes: number): number => Math.min(1, Math.max(0, amperes) / 20e-3) ** 0.4;

/** The box around a label's name: above its pin, unless it is turned. */
function tagBox(part: Part): Box {
  const x = part.x * STEP, y = part.y * STEP, w = Math.max(26, 8.4 * part.value.length + 14), h = 20, away = 10;
  return [{ x: x + away, y: y - h / 2, w, h }, { x: x - w / 2, y: y + away, w, h }, { x: x - away - w, y: y - h / 2, w, h }, { x: x - w / 2, y: y - away - h, w, h }][part.rot % 4]!;
}

/** The symbol alone. One colour per pin, in the order of pins(). */
export function symbol(part: Part, colours: readonly string[], body: string, id: string, reading?: PartReading): SVGElement {
  const [first, second, third] = [colours[0]!, colours[1] ?? body, colours[2] ?? body];
  const group = svg("g", { transform: `translate(${part.x * STEP} ${part.y * STEP})` });
  if (part.kind === "G") {
    group.append(svg("path", { class: "w", d: "M0 0V10M-14 10H14M-9 16H9M-4 22H4", style: `stroke:${body}` }));
    return group;
  }
  if (part.kind === "N") {
    const box = tagBox(part), [l, t] = [box.x - part.x * STEP, box.y - part.y * STEP], [r, b] = [l + box.w, t + box.h];
    // The side that faces the pin has a point that reaches it.
    const outline = [`L${l} -7V${t}H${r}V${b}H${l}V7z`, `L7 ${t}H${r}V${b}H${l}V${t}H-7z`, `L${r} 7V${b}H${l}V${t}H${r}V-7z`, `L-7 ${b}H${l}V${t}H${r}V${b}H7z`][part.rot % 4]!;
    group.append(svg("path", { class: "w thin", d: `M0 0${outline}`, style: `stroke:${body};fill:var(--bar)` }),
      svg("text", { class: "tag", x: (l + r) / 2, y: (t + b) / 2 + 5, "text-anchor": "middle" }, part.value));
    return group;
  }
  if (isChip(part.kind)) {
    group.append(...chipSymbol(part.kind, part.rot, colours, body, reading));
    return group;
  }
  const own = twin(part);
  if (own) return symbol(own, colours, body, id);
  if (part.kind === "SUB") {
    group.append(...importedSymbol(part, colours, body));
    return group;
  }
  const turned = svg("g", { transform: `rotate(${90 * part.rot})` });
  if (part.kind === "C") {
    turned.append(
      svg("path", { class: "w", d: "M-40 0H-5M-5 -14V14", style: `stroke:${first}` }),
      svg("path", { class: "w", d: "M5 -14V14M5 0H40", style: `stroke:${second}` }));
  } else if (part.kind === "R" || part.kind === "L") {
    // The colour fades from one end's voltage to the other's.
    turned.append(
      svg("linearGradient", { id, gradientUnits: "userSpaceOnUse", x1: -30, y1: 0, x2: 30, y2: 0 },
        svg("stop", { style: `stop-color:${first}` }), svg("stop", { offset: 1, style: `stop-color:${second}` })),
      svg("path", { class: "w", d: part.kind === "R" ? ZIGZAG : COIL, stroke: `url(#${id})` }));
  } else if (part.kind === "K") {
    const slide = 0.6 * (50 - (numberOf("K", part.value, "POS") ?? 50)); // at 100 % it is at the first end
    turned.append(
      svg("linearGradient", { id, gradientUnits: "userSpaceOnUse", x1: -30, y1: 0, x2: 30, y2: 0 },
        svg("stop", { style: `stop-color:${first}` }), svg("stop", { offset: 1, style: `stop-color:${third}` })),
      svg("path", { class: "w", d: ZIGZAG, stroke: `url(#${id})` }),
      svg("path", { class: "w", d: `M0 -40V-29H${slide}V-20`, style: `stroke:${second}` }),
      svg("path", { d: `M${slide} -9l-5 -11h10z`, style: `fill:${second}` }));
  } else if (part.kind === "S") {
    const closed = reading?.closed ?? isClosed(part.value);
    turned.append(
      svg("path", { class: "w", d: "M-40 0H-15", style: `stroke:${first}` }),
      svg("path", { class: "w", d: "M15 0H40", style: `stroke:${second}` }),
      svg("path", { class: "w", d: closed ? "M-12 0H12" : "M-11 -2L10 -14", style: `stroke:${body}` }),
      ...[-12, 12].map((cx) => svg("circle", { class: "w thin", cx, r: 3, style: `stroke:${body};fill:var(--film)` })));
  } else if (part.kind === "T") {
    const turns = (sweep: 0 | 1) => `v12${`a7 7 0 0 ${sweep} 0 14`.repeat(4)}v12`;
    const fourth = colours[3] ?? body;
    const coil = (side: -1 | 1, top: string, bottom: string) => [
      svg("linearGradient", { id: `${id}-${side}`, gradientUnits: "userSpaceOnUse", x1: 0, y1: -28, x2: 0, y2: 28 },
        svg("stop", { style: `stop-color:${top}` }), svg("stop", { offset: 1, style: `stop-color:${bottom}` })),
      svg("path", { class: "w", d: `M${40 * side} -40H${15 * side}${turns(side === -1 ? 1 : 0)}H${40 * side}`, stroke: `url(#${id}-${side})` }),
      svg("circle", { cx: 24 * side, cy: -27, r: 2.6, style: `fill:${body}` })];
    turned.append(...coil(-1, first, second), ...coil(1, third, fourth),
      svg("path", { class: "w thin", d: "M-2.500 -28V28M2.500 -28V28", style: `stroke:${body}` }));
  } else if (isDiode(part.kind)) {
    const lit = part.kind === "E" && reading && !reading.phase ? brightness(reading.amperes) : 0;
    if (part.kind === "E") {
      const colour = ledColour(part.value);
      if (lit > 0.02) turned.append(svg("circle", { class: "glow", r: 16 + 12 * lit, style: `fill:${colour};opacity:${(0.45 * lit).toFixed(3)}` }));
      turned.append(
        svg("path", { d: "M-9 -11V11L9 0z", style: `fill:${colour};opacity:${(0.25 + 0.75 * lit).toFixed(3)}` }),
        svg("path", { class: "w thin", d: "M-2 -14L5 -22M7 -13L14 -21", style: `stroke:${body}` }),
        svg("path", { d: "M8 -25L6.500 -18.500L2 -22.500zM17 -24L15.500 -17.500L11 -21.500z", style: `fill:${body}` }));
    }
    if (part.kind === "Z") turned.append(svg("path", { class: "w", d: "M4 -15L9 -11M9 11L14 15", style: `stroke:${body}` }));
    turned.append(
      svg("path", { class: "w", d: "M-40 0H-9", style: `stroke:${first}` }),
      svg("path", { class: "w", d: "M9 0H40", style: `stroke:${second}` }),
      svg("path", { class: "w", d: "M-9 -11V11L9 0zM9 -11V11", style: `stroke:${body}` }));
  } else if (isBipolar(part.kind)) {
    const n = part.kind === "Q";
    turned.append(
      svg("path", { class: "w", d: "M-9 -5L0 -13V-40", style: `stroke:${n ? first : third}` }),
      svg("path", { class: "w", d: "M-40 0H-9", style: `stroke:${second}` }),
      svg("path", { class: "w", d: "M-9 5L0 13V40", style: `stroke:${n ? third : first}` }),
      svg("circle", { class: "w thin", cx: -3, r: 20, style: `stroke:${body}` }),
      svg("path", { class: "w", d: "M-9 -12V12", style: `stroke:${body}` }),
      // The emitter's arrow points the way current flows: out of an NPN, into a PNP.
      svg("path", { d: n ? "M1 14L-7.500 12.500L-2 6z" : "M-9 -5L-0.500 -6.500L-6 -13z", style: `fill:${body}` }));
  } else if (isMosfet(part.kind)) {
    // The arrow is on the source and points the way current flows: out of an NMOS, into a PMOS.
    const n = part.kind === "M";
    turned.append(
      svg("path", { class: "w", d: "M-11 -10H0V-40", style: `stroke:${n ? first : third}` }),
      svg("path", { class: "w", d: "M-40 0H-18M-18 -10V10", style: `stroke:${second}` }),
      svg("path", { class: "w", d: "M-11 10H0V40", style: `stroke:${n ? third : first}` }),
      svg("path", { class: "w", d: "M-11 -15V15", style: `stroke:${body}` }),
      svg("path", { d: n ? "M0 10L-8 5V15z" : "M-10 -10L-2 -15V-5z", style: `fill:${body}` }));
  } else if (part.kind === "X") {
    turned.append(
      svg("path", { class: "w", d: "M-40 20H-26", style: `stroke:${first}` }),
      svg("path", { class: "w", d: "M-40 -20H-26", style: `stroke:${second}` }),
      svg("path", { class: "w", d: "M27 0H40", style: `stroke:${third}` }),
      svg("path", { class: "w", d: "M-26 -36V36L27 0z", style: `stroke:${body}` }));
  } else if (part.kind === "O") {
    turned.append(
      ...[-40, -20, 20, 40].map((y, i) => svg("path", { class: "w", d: `M-40 ${y}H-28`, style: `stroke:${colours[i] ?? body}` })),
      svg("rect", { class: "w", x: -28, y: -52, width: 68, height: 104, rx: 6, style: `stroke:${body}` }),
      ...[-40, -20, 20, 40].map((y, i) => svg("circle", { cx: -19, cy: y, r: 4.5, style: `fill:var(--trace-${i + 1})` })),
      svg("rect", { class: "w thin", x: -6, y: -34, width: 38, height: 68, rx: 3, style: `stroke:${body}` }),
      svg("path", { class: "w thin", d: "M-1 0C3 -26 8 -26 13 0S23 26 27 0", style: `stroke:${body}` }));
  } else {
    turned.append(
      svg("path", { class: "w", d: "M-40 0H-18", style: `stroke:${first}` }),
      svg("path", { class: "w", d: "M18 0H40", style: `stroke:${second}` }),
      svg("circle", { class: "w", r: 18, style: `stroke:${body}` }));
    if (part.kind === "I") turned.append(svg("path", { class: "w thin", d: "M-10 0H9M3 -6L10 0L3 6", style: `stroke:${body}` }));
  }
  group.append(turned);
  if (part.kind === "X") {
    // The signs stay upright when the part is turned.
    const angle = (part.rot * Math.PI) / 2, cos = Math.round(Math.cos(angle)), sin = Math.round(Math.sin(angle));
    const at = (x: number, y: number) => `M${x * cos - y * sin - 5} ${x * sin + y * cos}h10`;
    group.append(svg("path", { class: "w thin", style: `stroke:${body}`, d: `${at(-16, -18)}${at(-16, 18)}m-5 -5v10` }));
  }
  if (part.kind === "U" || part.kind === "A") {
    group.append(svg("text", { class: "letter", y: 7, "text-anchor": "middle", style: `fill:${body}` }, part.kind === "U" ? "V" : "A"));
    // The red lead, or where current counts as flowing in.
    const [p] = pins(part) as [Point], x = 25 * Math.sign(p[0] - part.x), y = 25 * Math.sign(p[1] - part.y);
    group.append(svg("path", { class: "w thin", style: `stroke:${body}`, d: `M${x + (x ? 0 : 11) - 4} ${y + (y ? 0 : 11)}h8m-4 -4v8` }));
  }
  if (part.kind === "V") {
    const [a, b] = pins(part) as [Point, Point];
    const dx = Math.sign(b[0] - a[0]) * 8, dy = Math.sign(b[1] - a[1]) * 8;
    group.append(svg("path", {
      class: "w thin", style: `stroke:${body}`,
      d: `M${-dx - 5} ${-dy}h10M${-dx} ${-dy - 5}v10M${dx - 5} ${dy}h10`,
    }));
  }
  return group;
}

interface Box { x: number; y: number; w: number; h: number }
const overlap = (a: Box, b: Box) =>
  Math.max(0, Math.min(a.x + a.w, b.x + b.w) - Math.max(a.x, b.x)) *
  Math.max(0, Math.min(a.y + a.h, b.y + b.h) - Math.max(a.y, b.y));

function bodyBox(part: Part): Box {
  const x = part.x * STEP, y = part.y * STEP;
  if (part.kind === "G") return { x: x - 14, y, w: 28, h: 24 };
  if (part.kind === "N") return tagBox(part);
  const own = twin(part);
  if (own) return bodyBox(own);
  if (part.kind === "SUB") {
    const placed = readPlaced(part.value);
    if (placed?.look !== "BOX") return { x: x - 40, y: y - 40, w: 80, h: 80 };
    const { w, top, bottom } = boxBody(placed.pins.length), corners = [turnedBy(part.rot, [-w - 20, top]), turnedBy(part.rot, [w + 20, bottom])];
    const [left, up] = [Math.min(...corners.map((c) => c[0])), Math.min(...corners.map((c) => c[1]))];
    return { x: x + left, y: y + up, w: Math.abs(corners[0]![0] - corners[1]![0]), h: Math.abs(corners[0]![1] - corners[1]![1]) };
  }
  if (isChip(part.kind)) {
    const [, h] = CHIPS[part.kind].body, w = part.kind === "TIMER" ? 80 : CHIPS[part.kind].box ? 60 : 40;
    return part.rot % 2 ? { x: x - h, y: y - w, w: 2 * h, h: 2 * w } : { x: x - w, y: y - h, w: 2 * w, h: 2 * h };
  }
  if (part.kind === "T") return { x: x - 40, y: y - 40, w: 80, h: 80 };
  if (part.kind === "O") return part.rot % 2 ? { x: x - 52, y: y - 40, w: 104, h: 80 } : { x: x - 40, y: y - 52, w: 80, h: 104 };
  if (part.kind === "K" || part.kind === "E" || part.kind === "S") {
    // One side has the slider, the light or the lever.
    const [up, down] = part.kind === "K" ? [40, 11] : part.kind === "E" ? [26, 13] : [18, 6];
    const w = 80, h = up + down;
    return [{ x: x - 40, y: y - up, w, h }, { x: x - down, y: y - 40, w: h, h: w },
      { x: x - 40, y: y - down, w, h }, { x: x - up, y: y - 40, w: h, h: w }][part.rot % 4]!;
  }
  if (isBipolar(part.kind) || isMosfet(part.kind)) {
    // From the base or gate pin to just past the symbol, turned with the part.
    const [left, right] = [40, isBipolar(part.kind) ? 18 : 8];
    const w = left + right, h = 80;
    return [{ x: x - left, y: y - 40, w, h }, { x: x - 40, y: y - left, w: h, h: w },
      { x: x - right, y: y - 40, w, h }, { x: x - 40, y: y - right, w: h, h: w }][part.rot % 4]!;
  }
  const across = part.kind === "X" ? 37 : isDiode(part.kind) ? 15 : part.kind === "R" || part.kind === "L" ? 11 : part.kind === "C" ? 15 : 20;
  return part.rot % 2 ? { x: x - across, y: y - 40, w: 2 * across, h: 80 } : { x: x - 40, y: y - across, w: 80, h: 2 * across };
}

/** Rough text width: good enough to keep labels apart. */
const textWidth = (text: string) => text.length * 7.6 + 4;
const LINE = 18;

interface Label { lines: SVGElement[]; width: number; spots: Point[] }

function flowArrow([dx, dy]: readonly [number, number]): SVGElement {
  const angle = (Math.atan2(dy, dx) * 180) / Math.PI;
  return svg("path", { class: "flow", d: "M-5 -4.500L6 0L-5 4.500z", transform: `translate(6 -5) rotate(${angle})` });
}

function partLabels(part: Part, scene: Scene): Label[] {
  if (part.kind === "N") {
    // Its name stands in the tag. The voltage goes beside it.
    const volts = scene.readings?.netVolts(scene.nets.at.get(key([part.x, part.y])));
    if (volts === undefined) return [];
    const text = engineering(volts, "V", 3), width = textWidth(text), { x, y, w, h } = tagBox(part), middle = x + w / 2 - width / 2, level = y + h / 2 - LINE / 2;
    return [{ lines: [svg("text", { class: "volts", style: `fill:${scene.readings!.colour(volts)}` }, text)], width, spots: [[middle, y - LINE - 2], [x + w + 5, level], [x - width - 5, level], [middle, y + h + 2]] }];
  }
  const value = nameShown(part, scene);
  const lines = [svg("text", {}, svg("tspan", { class: "name" }, part.name), ...(value ? [svg("tspan", { dx: 7 }, value)] : []))];
  const widths = [textWidth(part.name + value) + 7];
  const reading = scene.readings?.part(part);
  const meter = scene.meters?.get(part.name) ?? (part.kind === "U" && reading ? engineering(reading.volts, "V", 4) : undefined);
  if (meter !== undefined) {
    lines.push(svg("text", { class: "meter" }, meter));
    widths.push(textWidth(meter));
  } else if (reading && !(part.kind === "SUB" && mainPin(part) === undefined)) {
    const text = engineering(Math.abs(reading.amperes), "A", 3);
    const moving = reading.flow[0] !== 0 || reading.flow[1] !== 0;
    const line = svg("g", {}, svg("text", { class: "quiet", x: moving ? 16 : 0 }, text));
    if (moving) line.prepend(flowArrow(reading.flow));
    lines.push(line);
    widths.push(textWidth(text) + 16);
  }
  const x = part.x * STEP, y = part.y * STEP;
  const kind = twin(part)?.kind ?? part.kind;
  if (isChip(kind) || kind === "SUB") {
    const box = bodyBox(part), width = widths[0]!, middle = x - width / 2;
    // Beside the output of an op-amp with supply pins, whose current it is. Those of a chip are in the panel.
    const current: Label[] = kind === "SUB" && lines[1] ? [{ lines: [lines[1]], width: widths[1]!, spots: [[x + 30, y + 12], [x + 30, y - 14 - LINE], [x - 30 - widths[1]!, y + 30]] }] : [];
    return [{ lines: lines.slice(0, 1), width, spots: [[middle, box.y - LINE - 1], [middle, box.y + box.h + 2], [box.x + box.w + 4, y - LINE / 2], [box.x - width - 4, y - LINE / 2],
      [box.x + box.w - width, box.y - LINE - 1], [box.x, box.y - LINE - 1], [box.x + box.w - width, box.y + box.h + 2]] }, ...current];
  }
  const side = kind === "R" || kind === "L" || kind === "D" || kind === "K" || kind === "S" ? 18 : isDiode(kind) ? 20 : kind === "T" ? 44 : kind === "O" ? 56 : kind === "C" ? 24 : kind === "X" ? 42 : isMosfet(kind) ? 14 : 29;
  // A transistor stands upright when its base or gate points left or right.
  if (part.kind === "T" || (part.rot % 2 === 0) !== (isBipolar(kind) || isMosfet(kind)))
    // Lying flat: the name goes above and the current below.
    return lines.map((line, i) => {
      const width = widths[i]!, above = y - side - LINE, below = y + side;
      const heights = i === 0 ? [above, below] : [below, above, above - LINE, ...(kind === "X" ? [below + LINE] : [])];
      return { lines: [line], width, spots: [0, 30, -30].flatMap((shift) => heights.map((h): Point => [x - width / 2 + shift, h])) };
    });
  const width = Math.max(...widths), height = lines.length * LINE;
  const beside: Point[] = [[x + side, y - height / 2], [x - side - width, y - height / 2]];
  const further: Point[] = [[x + side, y + 14], [x - side - width, y + 14], [x + side, y - 14 - height], [x - side - width, y - 14 - height]];
  return [{ lines, width, spots: [...beside, ...further] }];
}

function netLabel(name: string, points: readonly Point[], scene: Scene): Label | undefined {
  const volts = scene.readings?.netVolts(name);
  // A label shows the voltage of its net itself.
  if (volts === undefined || name === "0" || scene.nets.named.has(name)) return undefined;
  const text = engineering(volts, "V", 3);
  const line = svg("text", { class: "volts", style: `fill:${scene.readings!.colour(volts)}` },
    svg("tspan", { class: "name" }, name), svg("tspan", { dx: 7 }, text));
  const width = textWidth(name + text) + 9;
  const anchors: Point[] = [...points];
  for (const w of scene.drawing.wires)
    if (scene.nets.at.get(key([w[0], w[1]])) === name) anchors.push([(w[0] + w[2]) / 2, (w[1] + w[3]) / 2]);
  const spots = anchors.flatMap(([gx, gy]): Point[] => {
    const x = gx * STEP, y = gy * STEP;
    return [[x - width / 2, y - LINE - 6], [x + 9, y - LINE - 4], [x - width - 9, y - LINE - 4], [x + 9, y + 4],
      [x - width - 9, y + 4], [x + 10, y - LINE / 2], [x - width - 10, y - LINE / 2]];
  });
  return { lines: [line], width, spots };
}

const CLIPS: Record<ClipName, { offset: Point; text: string; colour: string; words: string }> = {
  "probe-0": { offset: [-21, -27], text: "1", colour: "var(--trace-1)", words: "Channel 1 of the oscilloscope" },
  "probe-1": { offset: [21, -27], text: "2", colour: "var(--trace-2)", words: "Channel 2 of the oscilloscope" },
  "probe-2": { offset: [-21, 27], text: "3", colour: "var(--trace-3)", words: "Channel 3 of the oscilloscope" },
  "probe-3": { offset: [21, 27], text: "4", colour: "var(--trace-4)", words: "Channel 4 of the oscilloscope" },
  red: { offset: [-34, -9], text: "+", colour: "var(--lead)", words: "Red lead of the voltmeter" },
  black: { offset: [-34, 9], text: "−", colour: "var(--ink)", words: "Black lead of the voltmeter" },
  clamp: { offset: [0, 42], text: "A", colour: "var(--ink)", words: "Ammeter clip" },
};
const clipCentre = ({ name, at, beside }: ClipMark): Point => {
  const [x, y] = CLIPS[name].offset;
  return beside ? [at[0] * STEP + y, at[1] * STEP + x] : [at[0] * STEP + x, at[1] * STEP + y];
};

/** A probe: a round mark on a stalk, so that it does not hide what it holds. */
export function clipMark(clip: ClipMark): SVGElement {
  const { text, colour, words } = CLIPS[clip.name], [x, y] = clipCentre(clip), [px, py] = [clip.at[0] * STEP, clip.at[1] * STEP];
  return svg("g", { class: "clip", "data-clip": clip.name, role: "img", "aria-label": words },
    svg("path", { class: "w", d: `M${px} ${py}L${x} ${y}`, style: `stroke:${colour}` }),
    svg("circle", { cx: px, cy: py, r: 4, style: `fill:${colour}` }),
    svg("circle", { class: "w", cx: x, cy: y, r: 11, style: `stroke:${colour};fill:var(--bar)` }),
    svg("text", { x, y: y + 5, "text-anchor": "middle" }, text), svg("title", {}, `${words}. Drag it to move it, or off the circuit to take it away.`));
}

/** Puts each label where it covers least, in order of importance. */
function placeLabels(scene: Scene): SVGElement[] {
  const taken: Box[] = [...scene.drawing.parts.map(bodyBox), ...(scene.clips ?? []).map((clip) => {
    const [x, y] = clipCentre(clip);
    return { x: x - 12, y: y - 12, w: 24, h: 24 };
  }), ...scene.drawing.parts.flatMap((p) => marks(p, scene.readings?.part(p))).map(({ at: [x, y] }) => ({ x: x - 5, y: y - 11, w: 10, h: 13 }))];
  const wires: Box[] = scene.drawing.wires.map(([x1, y1, x2, y2]) => ({
    x: Math.min(x1, x2) * STEP - 3, y: Math.min(y1, y2) * STEP - 3,
    w: Math.abs(x2 - x1) * STEP + 6, h: Math.abs(y2 - y1) * STEP + 6,
  }));
  const labels = [
    ...scene.drawing.parts.filter((p) => p.kind !== "G").flatMap((p) => partLabels(p, scene)),
    ...[...scene.nets.points].map(([name, points]) => netLabel(name, points, scene)).filter((l) => l !== undefined),
  ];
  return labels.map(({ lines, width, spots }) => {
    const height = lines.length * LINE;
    let best = spots[0]!, bestCost = Infinity;
    spots.forEach((spot, i) => {
      const box = { x: spot[0], y: spot[1], w: width, h: height };
      const cost = i + [...taken, ...wires].reduce((sum, other) => sum + overlap(box, other), 0);
      if (cost < bestCost) [best, bestCost] = [spot, cost];
    });
    taken.push({ x: best[0], y: best[1], w: width, h: height });
    const group = svg("g", { class: "label", transform: `translate(${best[0].toFixed(1)} ${best[1].toFixed(1)})` });
    lines.forEach((line, i) => group.append(svg("g", { transform: `translate(0 ${LINE * i + 13})` }, line)));
    return group;
  });
}

export function drawScene(scene: Scene): SVGElement {
  const { drawing, nets, readings } = scene;
  const colourAt = (p: Point) => {
    const net = nets.at.get(key(p));
    if (net !== undefined && scene.badNets.has(net)) return "var(--bad)";
    return readings ? readings.colour(readings.netVolts(net)) : "var(--ink)";
  };
  const root = svg("g");

  drawing.wires.forEach((w, i) => {
    const [a] = ends(w);
    const d = `M${w[0] * STEP} ${w[1] * STEP}L${w[2] * STEP} ${w[3] * STEP}`;
    if (scene.selectedWires.has(i) || (scene.lit !== undefined && nets.at.get(key(a)) === scene.lit)) root.append(svg("path", { class: "halo", d }));
    root.append(svg("path", { class: "w", d, style: `stroke:${colourAt(a)}` }), svg("path", { class: "hit", d, "data-wire": i }));
  });

  drawing.parts.forEach((part, i) => {
    const at = pins(part);
    const bad = scene.badParts.has(part.name), selected = scene.selectedPart === part.name || scene.group?.has(part.name) === true;
    const lit = part.kind === "N" && scene.lit !== undefined && nets.at.get(key(at[0]!)) === scene.lit;
    const box = bodyBox(part);
    const reading = readings?.part(part);
    const value = nameShown(part, scene);
    const label = `${NAMES[part.kind]} ${part.kind === "N" ? part.value : part.name}` + (part.kind === "N" ? "" : value && `, ${value}`) +
      (scene.meters?.has(part.name) ? `, ${scene.meters.get(part.name)}` : reading && !(part.kind === "SUB" && mainPin(part) === undefined) ? `, ${reading.logic ? [...reading.logic].map(([pin, high]) => `${pin} ${high ? 1 : 0}`).join(", ") : part.kind === "U" || part.kind === "N" ? engineering(reading.volts, "V", 4) : engineering(Math.abs(reading.amperes), "A", 3)}` : "");
    const group = svg("g", {
      class: "part", tabindex: 0, role: "button", "data-part": part.name, "aria-label": label,
      "aria-pressed": String(selected),
    });
    const area = part.kind === "G" || part.kind === "N" || part.kind === "T" || part.kind === "O" || part.kind === "SUB" || isChip(part.kind) || isBipolar(part.kind) || isMosfet(part.kind) ? box : { x: box.x + (part.rot % 2 ? -5 : 5), y: box.y + (part.rot % 2 ? 5 : -5),
      w: box.w + (part.rot % 2 ? 10 : -10), h: box.h + (part.rot % 2 ? -10 : 10) };
    if (part.kind === "N") Object.assign(area, { x: area.x - 5, y: area.y - 5, w: area.w + 10, h: area.h + 10 });
    group.append(
      svg("rect", { class: `area${selected ? " selected" : lit ? " lit" : ""}`, x: area.x, y: area.y, width: area.w, height: area.h, rx: 5 }),
      symbol(part, at.map((p) => (bad ? "var(--bad)" : colourAt(p))),
        bad ? "var(--bad)" : part.kind === "G" || part.kind === "N" ? colourAt(at[0]!) : "var(--ink)", `fade-${i}`, reading),
      ...marks(part, reading).map(({ at: [x, y], high, pin }) => svg("text", { class: `bit ${high ? "high" : "low"}`, "data-bit": pin, x, y, "text-anchor": "middle" }, high ? "1" : "0")));
    root.append(group);
  });

  // A dot marks three or more things meeting; a ring, a pin with nothing on it.
  const loose = new Set(drawing.parts.flatMap(pins).map(key));
  for (const [k, met] of meetings(drawing)) {
    const p = k.split(",").map(Number) as [number, number];
    const at = { cx: p[0] * STEP, cy: p[1] * STEP };
    if (met.wires + met.pins >= 3) root.append(svg("circle", { class: "dot", ...at, r: 4.6, style: `fill:${colourAt(p)}` }));
    else if (met.wires + met.pins === 1 && loose.has(k)) root.append(svg("circle", { class: "loose", ...at, r: 3.6 }));
  }
  root.append(...placeLabels(scene), ...(scene.clips ?? []).map(clipMark));
  return root;
}
