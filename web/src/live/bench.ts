// Which wires the instruments look at, and what the meters say.
import { mainPin, readPlaced } from "../circuit/imported";
import { CHIPS, isChip } from "../circuit/chips";
import { type Drawing, key, pins } from "../circuit/drawing";
import { type Nets, onlyWatches } from "../circuit/netlist";
import { engineering } from "../format";
import { instrumentsOf, netOf, probesOf } from "./instruments";
import { type Measured, measure } from "./measure";
import type { Past } from "./past";
import { type Numbers, indexAt } from "../waves";

export interface Oscilloscope {
  /** Name of the part, or empty for the clip-on probes. */
  readonly name: string;
  /** The wire that each channel looks at. */
  readonly nets: readonly (string | undefined)[];
}

/** The nets that belong to the circuit. One with only meters on it is a loose lead. */
function solvedNets(d: Drawing, nets: Nets): (net: string | undefined) => string | undefined {
  const real = new Set(d.parts.filter((p) => !onlyWatches(p.kind)).flatMap(pins).map((at) => nets.at.get(key(at))));
  return (net) => (real.has(net) ? net : undefined);
}

/** Every oscilloscope on the bench. The probes come last if there is one on the drawing. */
export function scopesOf(d: Drawing, nets: Nets): Oscilloscope[] {
  const real = solvedNets(d, nets);
  const wired = d.parts.filter((p) => p.kind === "O").map((p) => ({ name: p.name, nets: pins(p).map((at) => real(nets.at.get(key(at)))) }));
  const clips = { name: "", nets: probesOf(d, nets).map((clip) => netOf(d, nets, clip)) };
  return wired.length > 0 && clips.nets.every((n) => n === undefined) ? wired : [...wired, clips];
}

export interface Meter {
  /** Name of the part, or what is clipped on. */
  readonly name: string;
  readonly clip?: "red" | "clamp";
  readonly what: string;
  readonly unit: "V" | "A";
  /** A signal, or two of which the second is taken off. */
  readonly signals: readonly string[];
}

export function metersOf(d: Drawing, nets: Nets): Meter[] {
  const out: Meter[] = [], { red, black, clamp } = instrumentsOf(d), real = solvedNets(d, nets);
  const place = (net: string | undefined) => (net === undefined ? "loose" : net === "0" ? "ground" : net);
  const between = (a: string | undefined, b: string | undefined) => ({ what: `${place(a)} to ${place(b)}`, unit: "V" as const, signals: [`V(${a ?? "?"})`, `V(${b ?? "?"})`] });
  if (red || black) out.push({ name: "Voltmeter", clip: "red", ...between(red ? netOf(d, nets, red) : "0", black ? netOf(d, nets, black) : "0") });
  const held = d.parts.find((p) => p.name === clamp), main = held && mainPin(held);
  if (held && !(held.kind === "SUB" && main === undefined)) {
    // Of a part with several currents, the one that its label shows.
    const signal = isChip(held.kind) ? `${clamp}.${CHIPS[held.kind].pins.find((p) => p.logic === "out")!.name}` : { Q: `${clamp}.c`, B: `${clamp}.c`, M: `${clamp}.d`, P: `${clamp}.d`, K: `${clamp}_1`, T: `L${clamp}_1`, A: `V${clamp}`, SUB: `${clamp}.${readPlaced(held.value)?.pins[main!]}` }[held.kind as string] ?? clamp;
    out.push({ name: "Ammeter", clip: "clamp", what: `through ${clamp}`, unit: "A", signals: [`I(${signal})`] });
  }
  for (const part of d.parts) {
    if (part.kind === "U") {
      const [a, b] = pins(part).map((at) => real(nets.at.get(key(at))));
      out.push({ name: part.name, ...between(a, b) });
    } else if (part.kind === "A") out.push({ name: part.name, what: "in series", unit: "A", signals: [`I(V${part.name})`] });
  }
  return out;
}

/** Undefined while there is nothing to measure, as with a loose lead. */
export function readMeter({ signals }: Meter, past: Past, from: number, to: number): Measured | undefined {
  const [first, second] = signals.map((id) => past.signal(id));
  if (!first || (signals.length > 1 && !second)) return undefined;
  const times = past.times, a = indexAt(times, from), b = indexAt(times, to) + 2;
  const values: Numbers = second ? first.slice(a, b).map((v, i) => v - second[a + i]!) : first.subarray(a, b);
  return measure(times.subarray(a, b), values, from, to);
}

/** Like a real meter on DC and on AC. */
export function meterRows(reading: Measured | undefined, unit: "V" | "A"): [string, string][] {
  if (!reading) return [["DC", "nothing yet, or a loose lead"]];
  const least = 1e-9 * Math.max(Math.abs(reading.low), Math.abs(reading.high));
  const show = (v: number) => engineering(Math.abs(v) <= least ? 0 : v, unit, 4);
  return [["DC", show(reading.mean)], ["AC", show(reading.ac)]];
}
