// Sweeps: what the reader asked for, and the lines it adds to the netlist (see solver/include/komvos/sweep.hpp).
import type { Analysis, Drawing, Part } from "./drawing";
import { engineering, plain } from "../format";
import { UNITS, isSource, joinSpec, numberOf, parseValue, splitSpec } from "./value";

/** Every text is as typed, and empty lets the site choose. */
export interface SweepSettings {
  readonly on: boolean;
  /** DC only: the part along the horizontal axis, and the ends of its values. */
  readonly along: string;
  readonly from: string;
  readonly to: string;
  /** One curve, one for each of several values of a part, or many with every part within its tolerance.
   *  Without an axis to sweep, over time and frequency, "one" counts as "values". */
  readonly curves: "one" | "values" | "tolerance";
  readonly of: string;
  /** Separated by spaces or commas. "2 k" is one value. */
  readonly values: string;
  /** Tolerances of all resistors, capacitors and coils, in percent. */
  readonly R: string;
  readonly C: string;
  readonly L: string;
  /** Picks the random parts. */
  readonly seed: number;
  /** The voltage or current on show when there are several curves, such as "V(n2)". */
  readonly show: string;
}

export const NO_SWEEP: SweepSettings =
  { on: false, along: "", from: "", to: "", curves: "one", of: "", values: "", R: "5", C: "10", L: "10", seed: 1, show: "" };

/** More curves than this cannot be told apart. */
export const MOST_VALUES = 8;
/** Besides the one with every part as drawn. */
export const TOLERANCE_RUNS = 100;
/** Steps along the axis of a DC sweep. */
const STEPS = 200;

export const sweepOf = (a: Analysis): SweepSettings => a.sweep ?? NO_SWEEP;

/** The unit of what is changed. A potentiometer turns its slider. */
export const sweepUnit = (part: Part): string => (part.kind === "K" ? "%" : UNITS[part.kind]);
export const showValue = (part: Part, value: number): string =>
  part.kind === "K" ? plain(value, "%") : engineering(value, sweepUnit(part), 4);

/** Parts that can go along the axis of a DC sweep. Coils and capacitors do nothing there. */
export const axisParts = (d: Drawing): Part[] => d.parts.filter((p) => isSource(p.kind) || p.kind === "R" || p.kind === "K");
/** Parts that can have several values. A sine or pulse has more than one number, so it cannot. */
export const valueParts = (d: Drawing): Part[] => d.parts.filter((p) =>
  ["R", "K", ...(d.analysis.type === "dc" ? [] : ["C", "L"])].includes(p.kind) || (isSource(p.kind) && splitSpec(p.kind, p.value)?.shape === "dc"));

/** The present value: the slider's position, or the steady value of a source. */
export function presentValue(part: Part): number {
  if (part.kind === "K") return numberOf("K", part.value, "POS") ?? 50;
  // The first number is also the middle of a sine and the low end of a pulse.
  return parseValue(splitSpec(part.kind, part.value)?.texts[0] ?? "") ?? 0;
}

function suggestedRange(part: Part): [number, number] {
  if (part.kind === "K") return [0, 100];
  if (part.kind === "R") return [presentValue(part) / 10, presentValue(part) * 2];
  const spec = splitSpec(part.kind, part.value)!, first = presentValue(part), second = parseValue(spec.texts[1] ?? "") ?? 0;
  if (spec.shape === "sin" && second !== 0) return [first - Math.abs(second), first + Math.abs(second)];
  if (spec.shape === "pulse" && second !== first) return [first, second];
  return first === 0 ? [0, part.kind === "V" ? 5 : 1e-3] : [0, first];
}

function suggestedValues(part: Part): number[] {
  if (part.kind === "K") return [10, 30, 50, 70, 90];
  const now = presentValue(part);
  if (now === 0) return part.kind === "V" ? [1, 2, 3, 4, 5] : [1e-3, 2e-3, 3e-3];
  return [0.5, 1, 2].map((k) => Number((k * now).toPrecision(12)));
}

/** What a sweep does, once every choice is made. */
export interface SweepPlan {
  /** To add to the netlist. */
  readonly lines: readonly string[];
  readonly along?: { readonly part: Part; readonly from: number; readonly to: number };
  readonly curves: SweepSettings["curves"];
  readonly of?: { readonly part: Part; readonly values: readonly number[] };
  /** Why it cannot run. The lines are then empty. */
  readonly problem?: string;
}

const NUMBER = "Use numbers such as 100, 4.7k or 10u";

function valueIssue(part: Part, value: number | undefined): string | undefined {
  if (value === undefined) return `${NUMBER}.`;
  if (part.kind === "K") return value >= 0 && value <= 100 ? undefined : "The slider goes from 0 to 100 %.";
  if (!isSource(part.kind) && !(value > 0)) return `${part.name} must stay above zero.`;
  return undefined;
}

/** The settings that still apply. Limits and values belong to one part: once it is gone they mean nothing for another. */
export function settingsOf(d: Drawing): SweepSettings {
  const s = sweepOf(d.analysis), gone = (name: string) => name !== "" && !d.parts.some((p) => p.name === name);
  return { ...s, ...(gone(s.along) && { from: "", to: "" }), ...(gone(s.of) && { values: "" }) };
}

/** The name in the netlist, where a potentiometer is two resistors. */
const target = (part: Part): string => (part.kind === "K" ? `POT(${part.name}_1,${part.name}_2)` : part.name);

/** Undefined if no sweep is on. */
export function planSweep(d: Drawing): SweepPlan | undefined {
  const s = settingsOf(d);
  if (!s.on) return undefined;
  const dc = d.analysis.type === "dc";
  const curves = dc || s.curves !== "one" ? s.curves : "values";
  const fail = (problem: string, more: Partial<SweepPlan> = {}): SweepPlan => ({ curves, ...more, lines: [], problem });
  const lines: string[] = [];

  let along: SweepPlan["along"];
  if (dc) {
    const parts = axisParts(d);
    const part = parts.find((p) => p.name === s.along) ?? parts.find((p) => p.kind === "V") ?? parts[0];
    if (!part) return fail("Add a source or a resistor first: a DC sweep changes its value.");
    const [low, high] = suggestedRange(part);
    const from = s.from === "" ? low : parseValue(s.from), to = s.to === "" ? high : parseValue(s.to);
    const problem = valueIssue(part, from) ?? valueIssue(part, to) ?? (from === to ? "The two ends must differ." : undefined);
    along = { part, from: from ?? low, to: to ?? high };
    if (problem) return fail(problem, { along });
    lines.push(`.dc ${target(part)} ${from} ${to} ${(to! - from!) / STEPS}`);
  }

  let of: SweepPlan["of"];
  if (curves === "values") {
    const parts = valueParts(d).filter((p) => p.name !== along?.part.name);
    // The part most likely to matter: what stores energy over time and frequency, otherwise the first.
    const part = parts.find((p) => p.name === s.of) ?? parts.find((p) => p.kind === "C") ?? parts.find((p) => p.kind === "R") ?? parts[0];
    if (!part) return fail("There is no other part whose value could change.", { ...(along && { along }) });
    const typed = s.values.trim() === "" ? suggestedValues(part) : s.values.trim().replace(/(\d)\s+(?=[a-z])/gi, "$1").split(/[\s,;]+/).map(parseValue);
    const problem = typed.map((v) => valueIssue(part, v)).find((p) => p) ??
      (typed.length > MOST_VALUES ? `Up to ${MOST_VALUES} values fit. More curves could not be told apart.` : undefined);
    const values = [...new Set(typed.filter((v) => v !== undefined))].sort((a, b) => a - b);
    of = { part, values };
    if (problem) return fail(problem, { ...(along && { along }), of });
    lines.push(`.step ${target(part)} list ${values.join(" ")}`);
  } else if (curves === "tolerance") {
    const loose: string[] = [];
    for (const kind of ["R", "C", "L"] as const) {
      if (s[kind] === "") continue;
      const percent = parseValue(s[kind]);
      if (percent === undefined || !(percent >= 0 && percent < 100)) return fail("A tolerance is a percentage from 0 to below 100, such as 5.", { ...(along && { along }) });
      if (percent > 0) loose.push(...d.parts.filter((p) => p.kind === kind && p.name !== along?.part.name).map((p) => `${p.name}=${percent}`));
    }
    if (loose.length === 0) return fail("No resistor, capacitor or coil here has a tolerance.", { ...(along && { along }) });
    lines.push(`.mc ${TOLERANCE_RUNS} ${s.seed} ${loose.join(" ")}`);
  }
  return { lines, curves, ...(along && { along }), ...(of && { of }) };
}

/** The drawing that goes with those lines. A slider at one end has already lost a little of the total
 *  resistance to rounding, so one that is about to be moved starts in the middle. */
export function forSweep(d: Drawing, plan: SweepPlan | undefined): Drawing {
  const sliders = new Set([plan?.along?.part, plan?.of?.part].filter((p) => p?.kind === "K").map((p) => p!.name));
  if (sliders.size === 0) return d;
  return { ...d, parts: d.parts.map((p) => {
    const spec = sliders.has(p.name) ? splitSpec("K", p.value) : undefined;
    return spec ? { ...p, value: joinSpec("K", { ...spec, texts: [spec.texts[0]!, "50"] }) } : p;
  }) };
}
