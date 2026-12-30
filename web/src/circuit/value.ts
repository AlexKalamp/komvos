// Reads part values as the solver does (solver/src/value.cpp). A test checks
// that the two always agree.
import { isChip } from "./chips";
import type { Kind } from "./drawing";
import { readPlaced } from "./imported";

/** Powers of ten. */
const SCALES: Record<string, number> = {
  t: 12, g: 9, meg: 6, k: 3, m: -3, u: -6, n: -9, p: -12, f: -15, "": 0,
};

export function parseValue(text: string): number | undefined {
  const match = /^([+-]?(?:\d+\.?\d*|\.\d+))(?:e([+-]?\d+))?(meg|[tgkmunpf])?(ohms?|volts?|v|a|f|h|hz|s)?$/i.exec(text);
  if (!match) return undefined;
  const [, number, exponent = "0", scale = "", unit = ""] = match;
  if (scale === "" && unit.toLowerCase() === "a") return undefined; // ngspice reads "10A" as 10 atto
  const value = Number(`${number}e${Number(exponent) + SCALES[scale.toLowerCase()]!}`);
  return Number.isFinite(value) ? value : undefined;
}

/** Accepts what people paste, such as "4.7 kΩ" or "10 µA", in netlist form. */
export function tidyValue(text: string): string {
  // Data sheets give slew rates in volts per microsecond.
  return text.replace(/\s+/g, "").replace(/[µμ]/g, "u").replace(/^([\d.]+)V\/us$/i, "$1meg").replace(/[ΩΩ]/g, "ohm").replace(/[°%]$/, "");
}

export const UNITS: Record<Kind, string> =
  { R: "Ω", C: "F", L: "H", V: "V", I: "A", D: "A", Z: "V", E: "A", Q: "A", B: "A", M: "V", P: "V", X: "V", S: "", K: "Ω", T: "", O: "", U: "V", A: "A", G: "", N: "", SUB: "",
    NOT: "V", SCHMITT: "V", AND: "V", OR: "V", NAND: "V", NOR: "V", XOR: "V", DFF: "V", JKFF: "V", COUNTER: "V", TIMER: "Ω" };

/** How a source changes with time, or the position of a switch. */
export type Shape = "dc" | "sin" | "pulse" | "open" | "closed";

export interface Field {
  readonly label: string;
  readonly unit: string;
  /** Set if it may be left empty: what it is for. */
  readonly optional?: string;
  /** Matters only in an AC sweep. */
  readonly ac?: boolean;
  /** Kept behind a heading until asked for, since most circuits do without it. */
  readonly folded?: boolean;
  /** What an empty field stands for, if not 0. */
  readonly empty?: string;
  /** Smallest value allowed, if there is a limit. */
  readonly above?: "zero" | "or-zero";
  /** Largest value allowed, if there is a limit. */
  readonly most?: number;
  /** Holds a name instead of a number. */
  readonly name?: boolean;
}

/** What a part's value is made of. Several values are kept together as one text, just as in the netlist. */
export interface Spec {
  readonly shape: Shape;
  /** One text per field, as typed. */
  readonly texts: readonly string[];
}

/** Names of a part's numbers, in the order of its fields. The optional ones and those
 *  of its charge may be left out, as in drawings from before parts had them. */
interface Names { readonly always: readonly string[]; readonly optional?: readonly string[]; readonly charge?: readonly string[] }

const JUNCTION = ["TT", "CJO", "VJ", "M"];
const BIPOLAR: Names = { always: ["IS", "BF", "BR"], optional: ["VAF", "IKF"], charge: ["TF", "TR", "CJE", "CJC"] };
const MOSFET: Names = { always: ["VTO", "KP", "LAMBDA"], charge: ["CGS", "CGD"] };
const CHIP: Names = { always: ["VDD", "ROUT", "TD"] };
const NAMED: Partial<Record<Kind, Names>> = {
  D: { always: ["IS", "N"], optional: ["RS", "BV"], charge: JUNCTION },
  Z: { always: ["BV", "IBV", "IS", "N"], optional: ["RS"], charge: JUNCTION },
  E: { always: ["IS", "N"], optional: ["RS"], charge: JUNCTION },
  Q: BIPOLAR, B: BIPOLAR,
  M: MOSFET, P: MOSFET,
  X: { always: ["GAIN", "LOW", "HIGH"], optional: ["GBW", "SR", "ROUT", "IMAX", "VOS"] },
  K: { always: ["R", "POS"] },
  T: { always: ["RATIO", "L", "K"], optional: ["RS"] },
  NOT: CHIP, SCHMITT: CHIP, AND: CHIP, OR: CHIP, NAND: CHIP, NOR: CHIP, XOR: CHIP, DFF: CHIP, JKFF: CHIP, COUNTER: CHIP,
  TIMER: { always: ["ROUT", "TD"] },
};

/** Whether the numbers belong in a model line of the netlist. */
export const hasModel = (kind: Kind): boolean => NAMED[kind] !== undefined && kind !== "K" && kind !== "T";

/** Whether a diode or transistor needs time to switch. */
export function storesCharge(kind: Kind, text: string): boolean {
  // The potential and grading of a junction store nothing by themselves.
  return NAMED[kind]?.charge?.some((name) => name !== "VJ" && name !== "M" && (numberOf(kind, text, name) ?? 0) > 0) ?? false;
}

/** One of a part's numbers by its name in the netlist, such as "IS". */
export function numberOf(kind: Kind, text: string, name: string): number | undefined {
  const { always = [], optional = [], charge = [] } = NAMED[kind] ?? {};
  return parseValue(splitSpec(kind, text)?.texts[[...always, ...optional, ...charge].indexOf(name)] ?? "");
}

/** Whether an op-amp has any of the limits of a real one. */
export const isRealOpAmp = (text: string): boolean => splitSpec("X", text)?.texts.slice(3).some((t) => t !== "") ?? false;

/** Whether a switch is closed. seconds: the moment, in a transient. */
export function isClosed(text: string, seconds?: number): boolean {
  const spec = splitSpec("S", text), flip = parseValue(spec?.texts[0] ?? "");
  return (spec?.shape === "closed") !== (seconds !== undefined && flip !== undefined && seconds >= flip);
}

/** The coils of a transformer: inductances in henries and winding resistances in ohms.
 *  The second has the first's divided by the square of the turns ratio. */
export function coils(text: string): { inductance: readonly [number, number]; resistance: readonly [number, number]; coupling: number } {
  const number = (name: string) => numberOf("T", text, name) ?? 0, square = number("RATIO") ** 2;
  // Twelve digits, or 0.05 would be written as 0.05000000000000001.
  const pair = (first: number) => [first, Number((first / square).toPrecision(12))] as const;
  return { inductance: pair(number("L")), resistance: pair(number("RS")), coupling: number("K") };
}

/** The two halves of a potentiometer, in ohms: from the first end to the slider, and on
 *  to the other end. At the very ends a little is left, as in a real one. */
export function halves(text: string): readonly [number, number] {
  const total = numberOf("K", text, "R") ?? 0, share = (numberOf("K", text, "POS") ?? 0) / 100;
  const part = (s: number) => Number((total * Math.max(s, 1e-4)).toPrecision(12));
  return [part(1 - share), part(share)];
}

/** Ground and the instruments have nothing to set. */
export const hasValue = (kind: Kind): boolean => !["G", "O", "U", "A"].includes(kind);

export const isSource = (kind: Kind): boolean => kind === "V" || kind === "I";

const START = "Used when a transient starts from zero.";
const STORAGE = "How long it keeps conducting after it is switched off, roughly. Empty means no delay.";
const CAPACITANCE = "Empty means none.";
const JUNCTION_FIELDS: readonly Field[] = [
  { label: "Storage time", folded: true, unit: "s", above: "or-zero", optional: STORAGE },
  { label: "Junction capacitance", folded: true, unit: "F", above: "or-zero", optional: "At 0 V. It shrinks as the reverse voltage grows. Empty means none." },
  { label: "Junction potential", folded: true, unit: "V", above: "zero", empty: "1", optional: "With the grading, says how fast the capacitance shrinks." },
  { label: "Grading", folded: true, unit: "", above: "or-zero", most: 0.9, empty: "0.5", optional: "0.5 for a sudden junction, 0.33 for a gradual one." }];
const CURVE: readonly Field[] = [{ label: "Saturation current", unit: "A", above: "zero" }, { label: "Emission coefficient", unit: "", above: "zero" }];
const SERIES: Field = { label: "Series resistance", unit: "Ω", above: "or-zero", optional: "Of its material and leads. Empty means none." };

export function fieldsOf(kind: Kind, shape: Shape): readonly Field[] {
  const unit = UNITS[kind];
  if (isChip(kind)) return [...(kind === "TIMER" ? [] : [{ label: "Supply voltage", unit: "V", above: "zero" } as const]),
    { label: "Output resistance", unit: "Ω", above: "zero" }, { label: "Delay", unit: "s", above: "zero" }];
  switch (kind) {
    case "G": case "O": case "U": case "A": case "SUB": return [];
    case "N": return [{ label: "Name", unit: "", name: true }];
    case "R": return [{ label: "Resistance", unit, above: "zero" }];
    case "C": return [{ label: "Capacitance", unit, above: "zero" }, { label: "Starting voltage", unit: "V", optional: START }];
    case "L": return [{ label: "Inductance", unit, above: "zero" }, { label: "Starting current", unit: "A", optional: START }];
    case "D": return [...CURVE, SERIES, { label: "Breakdown voltage", unit: "V", above: "zero", empty: "never", optional: "The reverse voltage at which it gives way. Empty means never." }, ...JUNCTION_FIELDS];
    case "Z": return [{ label: "Breakdown voltage", unit, above: "zero" }, { label: "Measured at", unit: "A", above: "zero" }, ...CURVE, SERIES, ...JUNCTION_FIELDS];
    case "E": return [...CURVE, SERIES, ...JUNCTION_FIELDS];
    case "S": return [{ label: "Flips at", unit: "s", above: "or-zero", empty: "never", optional: "In a transient it changes position at this time. Empty means never." }];
    case "K": return [{ label: "Resistance", unit, above: "zero" }, { label: "Slider position", unit: "%", above: "or-zero", most: 100 }];
    case "T": return [{ label: "Turns ratio, first to second", unit: "", above: "zero" }, { label: "Inductance of the first coil", unit: "H", above: "zero" },
      { label: "Coupling", unit: "", above: "zero" },
      { label: "Resistance of the first coil", unit: "Ω", above: "or-zero", optional: "Of its wire. The second coil gets this divided by the square of the turns ratio. Empty means none." }];
    case "Q": case "B": return [{ label: "Saturation current", unit, above: "zero" }, { label: "Forward gain", unit: "", above: "zero" },
      { label: "Reverse gain", unit: "", above: "zero" },
      { label: "Early voltage", folded: true, unit: "V", above: "or-zero", empty: "no effect", optional: "How flat its curves are: the collector current still rises a little with the voltage across it, and less so with a higher number. Empty means not at all." },
      { label: "Gain falls above", folded: true, unit: "A", above: "or-zero", empty: "never", optional: "Around this collector current its gain has dropped to roughly two thirds. Empty means it never drops." },
      { label: "Transit time", folded: true, unit: "s", above: "or-zero", optional: "Limits how fast it can amplify. Empty means no limit." },
      { label: "Storage time", folded: true, unit: "s", above: "or-zero", optional: "How slowly it leaves saturation (the reverse transit time). Empty means no delay." },
      { label: "Base-emitter capacitance", folded: true, unit: "F", above: "or-zero", optional: CAPACITANCE },
      { label: "Base-collector capacitance", folded: true, unit: "F", above: "or-zero", optional: CAPACITANCE }];
    case "M": case "P": return [{ label: "Threshold voltage", unit }, { label: "Strength (KP)", unit: "A/V²", above: "zero" },
      { label: "Channel-length modulation", unit: "1/V", above: "or-zero" },
      { label: "Gate-source capacitance", folded: true, unit: "F", above: "or-zero", optional: CAPACITANCE },
      { label: "Gate-drain capacitance", folded: true, unit: "F", above: "or-zero", optional: CAPACITANCE }];
    case "X": return [{ label: "Gain", unit: "", above: "zero" }, { label: "Lowest output", unit }, { label: "Highest output", unit },
      { label: "Gain-bandwidth", folded: true, unit: "Hz", above: "zero", empty: "no limit", optional: "The frequency at which its gain has fallen to 1. Empty means it is infinitely fast." },
      { label: "Slew rate", folded: true, unit: "V/s", above: "zero", empty: "no limit", optional: "How fast its output can move. Data sheets give it in V/µs, and 0.5V/us works here too. Empty means no limit." },
      { label: "Output resistance", folded: true, unit: "Ω", above: "or-zero", optional: "Without feedback. Empty means none." },
      { label: "Largest output current", folded: true, unit: "A", above: "zero", empty: "no limit", optional: "In or out. Empty means no limit." },
      { label: "Input offset voltage", folded: true, unit: "V", optional: "The error at its inputs, added to the + input. Data sheets give its size. Its sign differs from piece to piece." }];
  }
  const ac: Field[] = [
    { label: "AC amplitude", unit, ac: true, optional: "Size of the signal in an AC sweep. With 1 on the input, every result is a gain." },
    { label: "AC phase", unit: "°", ac: true, optional: "In degrees. Matters when sources differ." }];
  if (shape === "sin")
    return [{ label: "Middle", unit }, { label: "Amplitude", unit }, { label: "Frequency", unit: "Hz", above: "zero" }, ...ac];
  if (shape === "pulse")
    return [{ label: "Low", unit }, { label: "High", unit }, { label: "Delay", unit: "s", above: "or-zero" },
      { label: "Rise time", unit: "s", above: "zero" }, { label: "Fall time", unit: "s", above: "zero" },
      { label: "Time at high", unit: "s", above: "or-zero" }, { label: "Repeats every", unit: "s", above: "zero" }, ...ac];
  return [{ label: kind === "V" ? "Voltage" : "Current", unit }, ...ac];
}

/** Takes a value text apart. Undefined if it is not in the form joinSpec writes. */
export function splitSpec(kind: Kind, text: string): Spec | undefined {
  if (isSource(kind)) {
    const [, main = text, amplitude = "", phase = ""] = /^(.+?)(?: AC (\S+)(?: (\S+))?)?$/.exec(text) ?? [];
    const wave = /^(SIN|PULSE)\(([^()]*)\)$/.exec(main);
    if (wave) return { shape: wave[1] === "SIN" ? "sin" : "pulse", texts: [...wave[2]!.split(" "), amplitude, phase] };
    return { shape: "dc", texts: [main, amplitude, phase] };
  } else if (kind === "C" || kind === "L") {
    const [value = "", initial, ...rest] = text.split(" ");
    if (rest.length > 0 || (initial !== undefined && !/^IC=./.test(initial))) return undefined;
    return { shape: "dc", texts: [value, initial?.slice(3) ?? ""] };
  } else if (kind === "S") {
    const [, position, flip = ""] = /^(OPEN|CLOSED)(?: AT=(\S+))?$/.exec(text) ?? [];
    return position ? { shape: position === "OPEN" ? "open" : "closed", texts: [flip] } : undefined;
  }
  const names = NAMED[kind];
  if (names) {
    const pairs = text.split(" ").map((pair) => pair.split("="));
    const texts: string[] = [];
    for (const name of names.always) {
      const [found, value, ...rest] = pairs.shift() ?? [];
      if (found !== name || value === undefined || rest.length > 0) return undefined;
      texts.push(value);
    }
    for (const name of [...names.optional ?? [], ...names.charge ?? []]) {
      const [, value, ...rest] = pairs[0]?.[0] === name ? pairs.shift()! : [name, ""];
      if (value === undefined || rest.length > 0) return undefined;
      texts.push(value);
    }
    return pairs.length === 0 ? { shape: "dc", texts } : undefined;
  }
  return { shape: "dc", texts: [text] };
}

export function joinSpec(kind: Kind, { shape, texts }: Spec): string {
  if (isSource(kind)) {
    const main = texts.slice(0, -2).join(" "), [amplitude, phase] = texts.slice(-2);
    const ac = amplitude || phase ? ` AC ${amplitude || "0"}${phase ? ` ${phase}` : ""}` : "";
    return (shape === "sin" ? `SIN(${main})` : shape === "pulse" ? `PULSE(${main})` : main) + ac;
  }
  if (kind === "S") return (shape === "open" ? "OPEN" : "CLOSED") + (texts[0] ? ` AT=${texts[0]}` : "");
  const names = NAMED[kind];
  if (names) return [...names.always.map((name, i) => `${name}=${texts[i]}`),
    ...[...names.optional ?? [], ...names.charge ?? []].flatMap((name, i) => texts[names.always.length + i] ? [`${name}=${texts[names.always.length + i]}`] : [])].join(" ");
  if (kind === "C" || kind === "L") return texts[1] ? `${texts[0]} IC=${texts[1]}` : texts[0]!;
  return texts[0]!;
}

/** Explains why a net cannot have this name. The solver reads any word, but a few signs mean something in a netlist. */
export const nameProblem = (text: string): string | undefined =>
  text === "" ? "Give it a name, such as OUT." : /^[A-Za-z0-9_+-]{1,12}$/.test(text) ? undefined : "Use up to 12 letters, digits, or _ + -.";

export function fieldProblem(field: Field, text: string): string | undefined {
  if (field.name) return nameProblem(text);
  if (text === "" && field.optional) return undefined;
  const value = parseValue(text);
  if (value === undefined) return "Use a number such as 100, 4.7k, 10m or 1meg.";
  if (field.most !== undefined && !(value >= 0 && value <= field.most)) return `${field.label} must be from 0 to ${field.most}.`;
  if (field.above === "zero" && (value <= 0 || !Number.isFinite(1 / value))) return `${field.label} must be greater than zero.`;
  if (field.above === "or-zero" && value < 0) return `${field.label} cannot be negative.`;
  return undefined;
}

/** Explains why a value cannot be used, or returns undefined if it can. */
export function valueProblem(kind: Kind, text: string): string | undefined {
  if (!hasValue(kind)) return text === "" ? undefined : "This part takes no value.";
  if (kind === "SUB") return readPlaced(text) ? undefined : "This does not say which model and pins it uses.";
  const spec = splitSpec(kind, text);
  const fields = fieldsOf(kind, spec?.shape ?? "dc");
  if (!spec || spec.texts.length !== fields.length) return "This value is not complete.";
  for (const [i, field] of fields.entries()) {
    const problem = fieldProblem(field, spec.texts[i]!);
    if (problem) return problem;
  }
  if (kind === "X" && !(parseValue(spec.texts[1]!)! < parseValue(spec.texts[2]!)!)) return "The lowest output must be below the highest.";
  if (kind === "X" && spec.texts[4] && !spec.texts[3]) return "A slew rate needs a gain-bandwidth too.";
  if (kind === "X" && spec.texts[6] && !((numberOf(kind, text, "ROUT") ?? 0) > 0)) return "A largest output current needs an output resistance too.";
  if (kind === "T") {
    if (!(numberOf(kind, text, "K")! < 1)) return "Coupling must be below 1. A good transformer has about 0.99.";
    const ratio = numberOf(kind, text, "RATIO")!;
    if (!(ratio >= 1e-4 && ratio <= 1e4)) return "Turns ratio must be from 0.0001 to 10000.";
  }
  if (spec.shape === "pulse") {
    const [, , , rise, fall, width, period] = spec.texts.map((t) => parseValue(t)!) as [number, number, number, number, number, number, number];
    if (period < rise + width + fall) return "The pulse must repeat no sooner than its rise, high and fall times together.";
  }
  return undefined;
}

/** Keeps the source's size, or the time a switch flips, when its shape changes. */
export function reshape(kind: Kind, text: string, shape: Shape): string {
  const spec = splitSpec(kind, text);
  if (!spec || spec.shape === shape) return text;
  if (kind === "S") return joinSpec(kind, { ...spec, shape });
  const size = spec.shape === "dc" ? spec.texts[0]! : spec.texts[1]!;
  const main = shape === "sin" ? ["0", size, "1k"] : shape === "pulse" ? ["0", size, "0", "1u", "1u", "500u", "1m"] : [size];
  return joinSpec(kind, { shape, texts: [...main, ...spec.texts.slice(-2)] });
}
