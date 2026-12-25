// Reads part values as the solver does (solver/src/value.cpp). A test checks
// that the two always agree.
import type { Kind } from "./drawing";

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
  return text.replace(/\s+/g, "").replace(/[µμ]/g, "u").replace(/[ΩΩ]/g, "ohm").replace(/°$/, "");
}

export const UNITS: Record<Kind, string> = { R: "Ω", C: "F", L: "H", V: "V", I: "A", D: "A", Q: "A", M: "V", P: "V", X: "V", G: "" };

/** How a source changes with time. */
export type Shape = "dc" | "sin" | "pulse";

export interface Field {
  readonly label: string;
  readonly unit: string;
  /** Set if it may be left empty: what it is for. */
  readonly optional?: string;
  /** Matters only in an AC sweep. */
  readonly ac?: boolean;
  /** Says how much charge the part stores. */
  readonly charge?: boolean;
  /** What an empty field stands for, if not 0. */
  readonly empty?: string;
  /** Smallest value allowed, if there is a limit. */
  readonly above?: "zero" | "or-zero";
  /** Largest value allowed, if there is a limit. */
  readonly most?: number;
}

/** What a part's value is made of. Several values are kept together as one text, just as in the netlist. */
export interface Spec {
  readonly shape: Shape;
  /** One text per field, as typed. */
  readonly texts: readonly string[];
}

/** Names of a model's numbers, in the order of its fields. Those of its charge
 *  may be left out, as in drawings from before parts could store any. */
interface Names { readonly always: readonly string[]; readonly charge: readonly string[] }

const MOSFET: Names = { always: ["VTO", "KP", "LAMBDA"], charge: ["CGS", "CGD"] };
const MODELS: Partial<Record<Kind, Names>> = {
  D: { always: ["IS", "N"], charge: ["TT", "CJO", "VJ", "M"] },
  Q: { always: ["IS", "BF", "BR"], charge: ["TF", "TR", "CJE", "CJC"] },
  M: MOSFET, P: MOSFET,
  X: { always: ["GAIN", "LOW", "HIGH"], charge: [] },
};

export const hasModel = (kind: Kind): boolean => MODELS[kind] !== undefined;

/** Whether a diode or transistor needs time to switch. */
export function storesCharge(kind: Kind, text: string): boolean {
  const names = MODELS[kind], texts = splitSpec(kind, text)?.texts;
  // The potential and grading of a junction store nothing by themselves.
  return names?.charge.some((name, i) => name !== "VJ" && name !== "M" && (parseValue(texts?.[names.always.length + i] ?? "") ?? 0) > 0) ?? false;
}

export const isSource = (kind: Kind): boolean => kind === "V" || kind === "I";

const START = "Used when a transient starts from zero.";
const STORAGE = "How long it keeps conducting after it is switched off, roughly. Empty means no delay.";
const CAPACITANCE = "Empty means none.";

export function fieldsOf(kind: Kind, shape: Shape): readonly Field[] {
  const unit = UNITS[kind];
  switch (kind) {
    case "G": return [];
    case "R": return [{ label: "Resistance", unit, above: "zero" }];
    case "C": return [{ label: "Capacitance", unit, above: "zero" }, { label: "Starting voltage", unit: "V", optional: START }];
    case "L": return [{ label: "Inductance", unit, above: "zero" }, { label: "Starting current", unit: "A", optional: START }];
    case "D": return [{ label: "Saturation current", unit, above: "zero" }, { label: "Emission coefficient", unit: "", above: "zero" },
      { label: "Storage time", charge: true, unit: "s", above: "or-zero", optional: STORAGE },
      { label: "Junction capacitance", charge: true, unit: "F", above: "or-zero", optional: "At 0 V. It shrinks as the reverse voltage grows. Empty means none." },
      { label: "Junction potential", charge: true, unit: "V", above: "zero", empty: "1", optional: "With the grading, says how fast the capacitance shrinks." },
      { label: "Grading", charge: true, unit: "", above: "or-zero", most: 0.9, empty: "0.5", optional: "0.5 for a sudden junction, 0.33 for a gradual one." }];
    case "Q": return [{ label: "Saturation current", unit, above: "zero" }, { label: "Forward gain", unit: "", above: "zero" },
      { label: "Reverse gain", unit: "", above: "zero" },
      { label: "Transit time", charge: true, unit: "s", above: "or-zero", optional: "Limits how fast it can amplify. Empty means no limit." },
      { label: "Storage time", charge: true, unit: "s", above: "or-zero", optional: "How slowly it leaves saturation (the reverse transit time). Empty means no delay." },
      { label: "Base-emitter capacitance", charge: true, unit: "F", above: "or-zero", optional: CAPACITANCE },
      { label: "Base-collector capacitance", charge: true, unit: "F", above: "or-zero", optional: CAPACITANCE }];
    case "M": case "P": return [{ label: "Threshold voltage", unit }, { label: "Strength (KP)", unit: "A/V²", above: "zero" },
      { label: "Channel-length modulation", unit: "1/V", above: "or-zero" },
      { label: "Gate-source capacitance", charge: true, unit: "F", above: "or-zero", optional: CAPACITANCE },
      { label: "Gate-drain capacitance", charge: true, unit: "F", above: "or-zero", optional: CAPACITANCE }];
    case "X": return [{ label: "Gain", unit: "", above: "zero" }, { label: "Lowest output", unit }, { label: "Highest output", unit }];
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
  }
  const names = MODELS[kind];
  if (names) {
    const pairs = text.split(" ").map((pair) => pair.split("="));
    const texts: string[] = [];
    for (const name of names.always) {
      const [found, value, ...rest] = pairs.shift() ?? [];
      if (found !== name || value === undefined || rest.length > 0) return undefined;
      texts.push(value);
    }
    for (const name of names.charge) {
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
  const names = MODELS[kind];
  if (names) return [...names.always.map((name, i) => `${name}=${texts[i]}`),
    ...names.charge.flatMap((name, i) => texts[names.always.length + i] ? [`${name}=${texts[names.always.length + i]}`] : [])].join(" ");
  if (kind === "C" || kind === "L") return texts[1] ? `${texts[0]} IC=${texts[1]}` : texts[0]!;
  return texts[0]!;
}

export function fieldProblem(field: Field, text: string): string | undefined {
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
  const spec = splitSpec(kind, text);
  const fields = fieldsOf(kind, spec?.shape ?? "dc");
  if (!spec || spec.texts.length !== fields.length) return "This value is not complete.";
  for (const [i, field] of fields.entries()) {
    const problem = fieldProblem(field, spec.texts[i]!);
    if (problem) return problem;
  }
  if (kind === "X" && !(parseValue(spec.texts[1]!)! < parseValue(spec.texts[2]!)!)) return "The lowest output must be below the highest.";
  if (spec.shape === "pulse") {
    const [, , , rise, fall, width, period] = spec.texts.map((t) => parseValue(t)!) as [number, number, number, number, number, number, number];
    if (period < rise + width + fall) return "The pulse must repeat no sooner than its rise, high and fall times together.";
  }
  return undefined;
}

/** Keeps the source's size when its shape changes. */
export function reshape(kind: Kind, text: string, shape: Shape): string {
  const spec = splitSpec(kind, text);
  if (!spec || spec.shape === shape) return text;
  const size = spec.shape === "dc" ? spec.texts[0]! : spec.texts[1]!;
  const main = shape === "sin" ? ["0", size, "1k"] : shape === "pulse" ? ["0", size, "0", "1u", "1u", "500u", "1m"] : [size];
  return joinSpec(kind, { shape, texts: [...main, ...spec.texts.slice(-2)] });
}
