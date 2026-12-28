// The timing diagram: one row for each signal that is 0 or 1, as on a logic analyser.
import { CHIPS, isChip } from "../circuit/chips";
import type { Drawing } from "../circuit/drawing";
import { key, pins } from "../circuit/drawing";
import { type Nets, chipNets } from "../circuit/netlist";
import { splitSpec } from "../circuit/value";
import { type Trace, levelAt, thinTurns } from "../waves";
import { svg } from "./draw";

export interface Row {
  /** The name on its label, or whatever drives the signal: "U1 Q0", or "V1" for a source. */
  readonly label: string;
  /** Its name on the drawing. */
  readonly net: string;
  /** The pin that is read, in the solver's answer. */
  readonly pin: string;
}

/** Room for the names of the rows, and for one row. */
export const NAMES = 104;
const ROW = { least: 20, most: 40 };
export const roomFor = (rows: number): number => rows * ROW.least;

/** One row for each wire that a chip reads or drives. What comes from outside is first, then the chips in their order.
 *  Wires that a steady source holds are left out: they never change. */
export function timingRows(d: Drawing, nets: Nets): Row[] {
  const chips = d.parts.filter((p) => isChip(p.kind)).map((part) => ({ part, chip: CHIPS[part.kind as "NOT"], at: chipNets(d, part, nets) }));
  const seen = new Set(["0"]), driven: Row[] = [], read: Row[] = [];
  for (const p of d.parts)
    if (p.kind === "V" && splitSpec("V", p.value)?.shape === "dc") {
      const [a, b] = pins(p).map((at) => nets.at.get(key(at))!);
      if (b === "0") seen.add(a!);
      if (a === "0") seen.add(b!);
    }
  for (const { part, chip, at } of chips) {
    const several = chip.pins.filter((p) => p.logic === "out").length > 1;
    chip.pins.forEach((p, i) => {
      const { net, loose } = at[i]!;
      if (p.logic !== "out" || (loose && p.name === "nq") || seen.has(net)) return;
      seen.add(net);
      driven.push({ label: nets.named.has(net) ? net : several ? `${part.name} ${p.name === "nq" ? "not Q" : p.label}` : part.name, net, pin: `${part.name}.${p.name}` });
    });
  }
  for (const { part, chip, at } of chips)
    chip.pins.forEach((p, i) => {
      const { net, loose } = at[i]!;
      // The threshold of a timer is a slow wave, which its trigger often shares.
      if (p.logic !== "in" || loose || seen.has(net) || (part.kind === "TIMER" && (p.name === "thr" || at[1]!.net === at[5]!.net && p.name === "trig"))) return;
      seen.add(net);
      const source = d.parts.find((q) => (q.kind === "V" || q.kind === "S") && pins(q).some((point) => nets.at.get(key(point)) === net));
      read.push({ label: nets.named.has(net) ? net : source?.name ?? net, net, pin: `${part.name}.${p.name}` });
    });
  return [...read, ...driven];
}

/** Whether to begin with it: circuits with only timers and Schmitt inverters are about their slow waves. */
export const prefersTiming = (d: Drawing): boolean => d.parts.some((p) => isChip(p.kind) && p.kind !== "TIMER" && p.kind !== "SCHMITT");

export interface Frame { readonly left: number; readonly right: number; readonly top: number; readonly height: number; readonly from: number; readonly to: number;
  /** Where the waves stop, if before the end. */
  readonly until?: number }

/** The rows of a diagram, and the place of each. */
export function drawTiming(rows: readonly Row[], traces: ReadonlyMap<string, Trace>, f: Frame): { nodes: SVGElement[]; y: (row: number, high: boolean) => number } {
  const each = Math.min(ROW.most, f.height / Math.max(1, rows.length)), y = (row: number, high: boolean) => f.top + each * (row + (high ? 0.22 : 0.82));
  const x = (t: number) => f.left + ((t - f.from) / (f.to - f.from)) * (f.right - f.left), until = Math.min(f.to, f.until ?? f.to);
  const nodes = rows.flatMap(({ label, net, pin }, i) => {
    const trace = traces.get(pin), names = svg("text", { class: "tick name", x: 8, y: y(i, false) - 1 }, label);
    const line = svg("path", { class: "rule", d: `M${f.left} ${y(i, false)}H${f.right}` });
    names.append(svg("title", {}, net));
    if (!trace) return [names, line];
    let level = levelAt(trace, f.from), d = `M${x(f.from).toFixed(1)} ${y(i, level).toFixed(1)}`;
    const area: string[] = [];
    let rose = level ? f.from : undefined;
    const fall = (t: number) => { if (rose !== undefined) area.push(`M${x(rose).toFixed(1)} ${y(i, false).toFixed(1)}V${y(i, true).toFixed(1)}H${x(t).toFixed(1)}V${y(i, false).toFixed(1)}z`); };
    for (const t of thinTurns(trace, f.from, until, Math.round(f.right - f.left))) {
      level = !level;
      d += `H${x(t).toFixed(1)}V${y(i, level).toFixed(1)}`;
      if (level) rose = t;
      else { fall(t); rose = undefined; }
    }
    if (level) fall(until);
    return [names, line, svg("path", { class: "high", d: area.join("") }), svg("path", { class: "trace", "data-row": label, d: `${d}H${x(until).toFixed(1)}` })];
  });
  return { nodes, y };
}
