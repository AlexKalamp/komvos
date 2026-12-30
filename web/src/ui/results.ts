// The solver's answer at one moment, arranged for the drawing and side panel.
import { CHIPS, isChip } from "../circuit/chips";
import { type Kind, type Part, type Point, isBipolar, isMosfet, key, pins } from "../circuit/drawing";
import { mainPin, pinTitles, readPlaced, withoutModels } from "../circuit/imported";
import { type Nets, drawnParts } from "../circuit/netlist";
import { type SweepPlan, presentValue, showValue, sweepUnit } from "../circuit/sweep";
import { isClosed, numberOf, parseValue } from "../circuit/value";
import { engineering, plain } from "../format";
import { type AcResult, type DcResult, type DcSweepResult, type Family, type TransientResult, isAc, isTransient } from "../protocol";
import { type Chart, type Numbers, type Trace, type View, type Waves, angleTicks, decibelTicks, indexAt, logTicks, levelAt, range, ticks, toCsv, valueAt } from "../waves";

export interface PartReading {
  /** Voltage of the first pin minus the second. */
  readonly volts: number;
  /** From the first pin to the second, through the part. */
  readonly amperes: number;
  /** Where current really flows on the drawing. (0,0) if there is none. */
  readonly flow: readonly [dx: number, dy: number];
  /** Only for an NPN or PNP transistor. The numbers above are then those from collector to
   *  emitter, and the current is the one into the collector. */
  readonly base?: { readonly volts: number; readonly amperes: number };
  /** Only for a MOSFET: the gate's voltage minus the source's. The numbers above
   *  are then those from drain to source, and the current into the drain. */
  readonly gate?: number;
  /** Only for a MOSFET: the current into the gate, which charges it. */
  readonly gateCurrent?: number;
  /** Only for an op-amp: the + input's voltage minus the - input's. The numbers
   *  above are then the output's voltage, and the current into the output. */
  readonly between?: number;
  /** Only for a transformer or potentiometer: its second coil, from the pin with the dot,
   *  or its second half, from the slider. The numbers above are those of the first. */
  readonly second?: { readonly volts: number; readonly amperes: number };
  /** Only for a switch: its position at this moment. */
  readonly closed?: boolean;
  /** Only for a chip: its pins that are 0 or 1, by name. The numbers above are then those of its first output. */
  readonly logic?: ReadonlyMap<string, boolean>;
  /** Only for a chip with several outputs, or one: the voltage and current of each, into the output. The current of a timer is not known. */
  readonly outputs?: readonly { readonly label: string; readonly volts: number; readonly amperes?: number }[];
  /** Only for an imported part: every pin with its voltage against ground and the current into it. The numbers above
   *  are then those of its main pin, if it has one. Phases in degrees, only in an AC sweep. */
  readonly pins?: readonly { readonly label: string; readonly volts: number; readonly amperes: number; readonly phase?: { readonly volts: number; readonly amperes: number } }[];
  /** Only in an AC sweep, in degrees. The numbers above are then amplitudes. */
  readonly phase?: { readonly volts: number; readonly amperes: number };
}

/** Voltages and currents by name, and the ends of the colour scale. */
export interface Moment {
  readonly volts: ReadonlyMap<string, number>;
  readonly amperes: ReadonlyMap<string, number>;
  readonly low: number;
  readonly high: number;
  /** Pins of chips by name, such as "U1.q". None in an AC or DC sweep. */
  readonly logic?: ReadonlyMap<string, boolean>;
  /** Only in a transient, in seconds. */
  readonly time?: number;
  /** Only in an AC sweep, where a difference of voltages depends on their
   *  phases. The numbers above are then amplitudes. */
  readonly ac?: { across(a: string, b: string): Phasor; through(part: string): Phasor };
}

/** A sine of the sweep's frequency: its amplitude, and its phase in degrees. */
export interface Phasor { readonly size: number; readonly degrees: number }

/** An answer with a horizontal axis: over time, over frequency or over the values of a part. */
export interface Played {
  readonly result: Pick<DcResult, "status" | "diagnostics">;
  readonly view: View;
  /** The answer at a position of the view. None where a DC sweep has a gap. */
  at(position: number): Moment | undefined;
  /** The time or frequency at a position. */
  value(position: number): number;
  csv(): string;
  /** For the status line. */
  readonly summary: string;
}

const largest = (values: Iterable<number>): number => {
  let most = 0;
  for (const v of values) most = Math.max(most, Math.abs(v));
  return most;
};

export function dcMoment(result: DcResult): Moment {
  // Anything below the solver's own error estimate is rounding noise, such as
  // 1e-19 A in a balanced bridge. Show it as the zero it stands for.
  const clean = (values: Numbers) => {
    const noise = result.estimatedError * largest(values);
    return [...values].map((v) => (Math.abs(v) <= noise ? 0 : v));
  };
  const volts = clean(result.voltages), amperes = clean(result.currents);
  return {
    volts: new Map([["0", 0], ...result.nodes.map((n, i) => [n, volts[i]!] as const)]),
    amperes: new Map(result.parts.map((n, i) => [n, amperes[i]!])),
    logic: new Map(result.logic.map(({ pin, first }) => [pin, first])),
    low: Math.min(0, ...volts),
    high: Math.max(0, ...volts),
  };
}

/** A MOSFET's source current is the sum of the other two, and its gate current is
 *  zero unless it stores charge. They stay in the CSV file but would crowd the
 *  plot's list. */
export const worthListing = (id: string, silent: boolean): boolean => !/^I\(M\w*\.s\)$/i.test(id) && !(silent && /^I\(M\w*\.g\)$/i.test(id));

/** The voltages to plot at first: up to four, the outputs of op-amps and chips before others. */
export function firstVoltages(all: readonly string[], netlist: string): string[] {
  const outputs = netlist.split("\n").flatMap((line) => {
    const words = line.split(/\s+/), kind = words.at(-1)!;
    const nodes = /^X/i.test(line) && /^AMP\d+$/i.test(kind) ? [words[3]] : /^U/i.test(line) && isChip(kind) ? CHIPS[kind].pins.flatMap((p, i) => (p.logic === "out" && p.name !== "nq" ? [words[i + 1]] : [])) : [];
    return nodes.map((node) => `v(${node?.toLowerCase()})`);
  });
  const ordered = new Set([...all.slice(0, 1), ...all.filter((id) => outputs.includes(id.toLowerCase())), ...all]);
  const first = new Set([...ordered].slice(0, 4));
  return all.filter((id) => first.has(id));
}

/** A transient answer that can be read at any moment. */
export class Recording implements Played {
  readonly waves: Waves;
  readonly view: View;
  readonly traces: ReadonlyMap<string, Trace>;
  readonly #low: number;
  readonly #high: number;
  readonly #noise: { V: number; A: number };

  constructor(readonly result: TransientResult, readonly netlist = "") {
    const n = result.times.length;
    const cut = (all: Numbers, i: number) => all.subarray(i * n, (i + 1) * n);
    this.waves = {
      times: result.times,
      signals: [
        ...result.nodes.map((name, i) => ({ id: `V(${name})`, unit: "V" as const, values: cut(result.voltages, i) })),
        ...result.parts.map((name, i) => ({ id: `I(${name})`, unit: "A" as const, values: cut(result.currents, i) })),
      ],
    };
    // The colour scale covers the whole run, so a colour means the same
    // voltage at every moment.
    const [low, high] = range(result.voltages);
    // A nanovolt below zero, from a small charge still settling, is no end for a scale.
    const small = 1e-6 * Math.max(-low, high);
    this.#low = low < -small ? low : 0;
    this.#high = high > small ? high : 0;
    this.traces = new Map(result.logic.map((t) => [t.pin, t]));
    this.#noise = { V: result.voltageError, A: result.currentError }; // as for DC
    this.view = this.#makeView();
  }

  #makeView(): View {
    const { times, signals } = this.waves;
    const end = times[times.length - 1]!;
    const chart = (unit: "V" | "A"): Chart => ({
      title: unit === "V" ? "Voltage" : "Current",
      curves: new Map(signals.filter((s) => s.unit === unit).map((s) => [s.id, s.values])),
      label: (v) => engineering(v, unit, 4), ticks, flat: { below: 0, room: 0 }, depth: Infinity,
    });
    const byId = new Map(signals.map((s) => [s.id, { ...s, peak: largest(s.values) }]));
    const voltages = firstVoltages(signals.filter((s) => s.unit === "V").map((s) => s.id), this.netlist);
    const current = signals.find((s) => /^I\([CL]/.test(s.id)) ?? signals.find((s) => s.unit === "A");
    return {
      positions: times, charts: [chart("V"), chart("A")], signals: signals.map((s) => s.id).filter((id) => worthListing(id, byId.get(id)!.peak === 0)), rest: end, axis: "Time",
      // The current of one capacitor or inductor is the interesting one.
      chosen: [...voltages, ...(current ? [current.id] : [])],
      describe: (t) => engineering(t, "s", 4),
      describeInterval: (a, b) => `${engineering(Math.abs(b - a), "s", 4)}, or ${engineering(1 / Math.abs(b - a), "Hz", 4)}`,
      ticks: (about) => ({ labelled: ticks(0, end, about).map((at) => ({ at, label: engineering(at, "s", 4) })), plain: [] }),
      reading: (id, t, since) => {
        const { values, unit, peak } = byId.get(id)!;
        // A sine never crosses exactly zero: sin(6π) is about 1e-15 in a computer.
        const clean = (v: number) => (Math.abs(v) < 1e-12 * peak ? 0 : v);
        const now = clean(valueAt(times, values, t));
        if (since === undefined) return engineering(now, unit, 4);
        const change = clean(now - valueAt(times, values, since));
        return `${engineering(now, unit, 4)} (${change > 0 ? "+" : ""}${engineering(change, unit, 4)})`;
      },
    };
  }

  value(time: number): number { return time; }
  csv(): string { return toCsv(this.waves); }
  get summary(): string {
    return `Solved from 0 to ${engineering(this.result.stop, "s", 4)} in ${this.result.times.length - 1} steps.`;
  }

  at(time: number): Moment {
    const volts = new Map([["0", 0]]), amperes = new Map<string, number>();
    for (const { id, unit, values } of this.waves.signals) {
      if (unit === "W") continue;
      const v = valueAt(this.waves.times, values, time);
      (unit === "V" ? volts : amperes).set(id.slice(2, -1), Math.abs(v) <= this.#noise[unit] ? 0 : v);
    }
    return { volts, amperes, low: this.#low, high: this.#high, time, logic: new Map([...this.traces].map(([pin, trace]) => [pin, levelAt(trace, time)])) };
  }
}

/** A DC sweep. Positions are the values of the part along the axis, rising. */
export class DcCurve implements Played {
  readonly waves: Waves;
  readonly view: View;
  readonly #part: Part;
  readonly #low: number;
  readonly #high: number;

  constructor(readonly result: DcSweepResult, plan: SweepPlan, readonly netlist = "") {
    this.#part = plan.along!.part;
    const n = result.values.length, falling = n > 1 && result.values[0]! > result.values[n - 1]!;
    const cut = (all: Numbers, i: number) => {
      const values = all.slice(i * n, (i + 1) * n);
      return falling ? values.reverse() : values;
    };
    const signals = [
      ...result.nodes.map((name, i) => ({ id: `V(${name})`, unit: "V" as const, values: cut(result.voltages, i) })),
      ...result.parts.map((name, i) => ({ id: `I(${name})`, unit: "A" as const, values: cut(result.currents, i) })),
    ];
    this.waves = { times: cut(result.values, 0), signals: [...signals, ...this.#powers(signals)] };
    const [low, high] = range(result.voltages);
    this.#low = Math.min(0, low);
    this.#high = Math.max(0, high);
    this.view = this.#makeView();
  }

  /** What each resistor turns into heat. Which load takes the most is a classic question. */
  #powers(signals: Waves["signals"]): Waves["signals"] {
    const values = new Map(signals.map((s) => [s.id.toLowerCase(), s.values]));
    return [...withoutModels(this.netlist).matchAll(/^(R\w+) (\w+) (\w+) /gm)].flatMap(([, name, a, b]) => {
      const amperes = values.get(`i(${name})`.toLowerCase());
      if (!amperes) return [];
      const volts = (node: string, i: number) => (node === "0" ? 0 : values.get(`v(${node})`.toLowerCase())![i]!);
      return [{ id: `P(${name})`, unit: "W" as const, values: amperes.map((x, i) => x * (volts(a!, i) - volts(b!, i))) }];
    });
  }

  #nearest(position: number): number {
    const { times } = this.waves, i = indexAt(times, position);
    return i + 1 < times.length && times[i + 1]! - position < position - times[i]! ? i + 1 : i;
  }

  #makeView(): View {
    const { times, signals } = this.waves, part = this.#part;
    const [low, high] = [times[0]!, times[times.length - 1]!];
    const chart = (unit: "V" | "A" | "W"): Chart => ({
      title: { V: "Voltage", A: "Current", W: "Power" }[unit],
      curves: new Map(signals.filter((s) => s.unit === unit).map((s) => [s.id, s.values])),
      label: (v) => engineering(v, unit, 4), ticks, flat: { below: 0, room: 0 }, depth: Infinity,
    });
    const byId = new Map(signals.map((s) => [s.id, { ...s, peak: largest(s.values.filter((v) => !Number.isNaN(v))) }]));
    const voltages = signals.filter((s) => s.unit === "V").map((s) => s.id);
    // A supply that stays the same is not worth a curve, unless nothing else moves.
    const moving = voltages.filter((id) => {
      const [least, most] = range(byId.get(id)!.values);
      return most - least > 1e-9 * Math.max(-least, most);
    });
    const unit = sweepUnit(part), now = presentValue(part);
    return {
      positions: times, charts: [chart("V"), chart("A"), chart("W")], axis: part.name,
      signals: signals.map((s) => s.id).filter((id) => worthListing(id, byId.get(id)!.peak === 0)),
      rest: now >= low && now <= high ? now : (low + high) / 2,
      chosen: firstVoltages(moving.length > 0 ? moving : voltages, this.netlist),
      describe: (v) => `${part.name} = ${showValue(part, this.value(v))}`,
      describeInterval: (a, b) => showValue(part, Math.abs(this.value(b) - this.value(a))),
      ticks: (about) => ({ labelled: ticks(low, high, about).map((at) => ({ at, label: unit === "%" ? plain(at, "%") : engineering(at, unit, 4) })), plain: [] }),
      reading: (id, v, since) => {
        const { values, unit: of, peak } = byId.get(id)!;
        const at = (x: number) => { const y = values[this.#nearest(x)]!; return Math.abs(y) < 1e-12 * peak ? 0 : y; };
        const here = at(v), change = since === undefined ? 0 : here - at(since);
        if (Number.isNaN(here)) return "no answer";
        return engineering(here, of, 4) + (since === undefined || Number.isNaN(change) ? "" : ` (${change > 0 ? "+" : ""}${engineering(change, of, 4)})`);
      },
    };
  }

  /** The nearest value that was solved. In between a circuit may switch, so nothing is made up there. */
  value(position: number): number { return this.waves.times[this.#nearest(position)]!; }

  at(position: number): Moment | undefined {
    const i = this.#nearest(position), volts = new Map([["0", 0]]), amperes = new Map<string, number>();
    const peaks = { V: 0, A: 0, W: 0 };
    for (const { unit, values } of this.waves.signals) peaks[unit] = Math.max(peaks[unit], Math.abs(values[i]!));
    for (const { id, unit, values } of this.waves.signals) {
      const v = values[i]!;
      if (Number.isNaN(v)) return undefined;
      if (unit !== "W") (unit === "V" ? volts : amperes).set(id.slice(2, -1), Math.abs(v) <= this.result.estimatedError * peaks[unit] ? 0 : v);
    }
    return { volts, amperes, low: this.#low, high: this.#high };
  }

  /** In the order of the axis. Cells of points without an answer are empty. */
  csv(): string { return toCsv(this.waves, this.#part.name).replace(/NaN/g, ""); }

  get summary(): string {
    const { times } = this.waves;
    return `Solved for ${times.length - this.result.failed} values of ${this.#part.name}, from ${showValue(this.#part, times[0]!)} to ${showValue(this.#part, times[times.length - 1]!)}.`;
  }
}

/** The answers for several values of a part, or for parts within their tolerance. */
export class Curves implements Played {
  /** Undefined where a run has no answer. */
  readonly members: readonly (Played | undefined)[];
  readonly labels: readonly string[];
  readonly result: Pick<DcResult, "status" | "diagnostics">;
  readonly view: View;
  /** The run on the drawing. */
  readonly run: number;

  constructor(readonly family: Family, readonly plan: SweepPlan, readonly netlist: string, wanted: number) {
    const { results, runs } = family, { of } = plan;
    this.members = results.map((r) => r.status === "failed" ? undefined : isTransient(r) ? new Recording(r, netlist) : isAc(r) ? new Sweep(r, netlist) : new DcCurve(r, plan, netlist));
    this.labels = results.map((_, i) => of ? `${of.part.name} = ${showValue(of.part, runs.values[i]!)}` : i === 0 ? "as drawn" : `run ${i}`);
    const answered = this.members.findIndex((m) => m);
    this.run = this.members[wanted] ? wanted : Math.max(0, answered);
    this.result = this.#judge();
    this.view = answered < 0 ? { positions: new Float64Array(), charts: [], signals: [], chosen: [], rest: 0, axis: "", describe: () => "", describeInterval: () => "", ticks: () => ({ labelled: [], plain: [] }), reading: () => "" }
      : this.#makeView();
  }

  get #selected(): Played { return this.members[this.run]!; }

  /** One verdict for all: failed only if no run has an answer. */
  #judge(): Pick<DcResult, "status" | "diagnostics"> {
    const { results } = this.family, failed = results.filter((r) => r.status === "failed").length;
    if (failed === results.length) return { status: "failed", diagnostics: results[0]!.diagnostics };
    const seen = new Set<string>(), diagnostics: DcResult["diagnostics"] = [];
    results.forEach((r, i) => r.diagnostics.forEach((d) => {
      if (seen.has(d.code)) return;
      seen.add(d.code);
      const count = results.filter((other) => other.diagnostics.some((e) => e.code === d.code)).length;
      diagnostics.push({ ...d, message: `${d.message} (${this.labels[i]}${count > 1 ? `, and ${count - 1} more` : ""})` });
    }));
    return { status: failed > 0 || diagnostics.length > 0 ? "warning" : "solved", diagnostics };
  }

  #makeView(): View {
    const view = this.#selected.view;
    const all = this.members.flatMap((m, run) => m ? [{ run, view: m.view }] : []);
    // Tolerance runs of a transient end at the same time, and all others share their axis anyway.
    return { ...view, chosen: [this.#mostChanged(all.map((m) => m.view))],
      family: { runs: all, labels: this.labels, selected: this.run, tolerance: !this.plan.of, summary: (id, position) => this.#spread(id, position) } };
  }

  /** The voltage that differs most between the runs: what the sweep is about. */
  #mostChanged(views: readonly View[]): string {
    let best = views[0]!.signals[0]!, most = -1;
    for (const id of views[0]!.signals.filter((s) => s.startsWith("V("))) {
      const features = views.map((v) => {
        const values = v.charts[0]!.curves.get(id);
        if (!values || values.length === 0) return [0, 0, 0];
        const [low, high] = range(values);
        // Decibels go to minus infinity, so only the top 60 count.
        return [Math.max(low, v.axis === "Frequency" ? high - 60 : low), high, values[values.length - 1]!].map((x) => (Number.isFinite(x) ? x : 0));
      });
      const spread = [0, 1, 2].reduce((sum, k) => sum + Math.max(...features.map((f) => f[k]!)) - Math.min(...features.map((f) => f[k]!)), 0);
      if (spread > most * (1 + 1e-9) + 1e-12) [best, most] = [id, spread];
    }
    return best;
  }

  /** Lowest, average and highest of all runs at one place. Sizes for AC, not decibels. */
  #spread(id: string, position: number): { low: number; mean: number; high: number; show(v: number): string } | undefined {
    const values = this.members.flatMap((m) => {
      if (!m) return [];
      const v = valueAt(m.view.positions, m.view.charts.find((c) => c.curves.has(id))!.curves.get(id)!, m instanceof DcCurve ? m.value(position) : position);
      return Number.isNaN(v) ? [] : [m instanceof Sweep ? 10 ** (v / 20) : v];
    });
    if (values.length === 0) return undefined;
    return { low: Math.min(...values), mean: values.reduce((a, b) => a + b, 0) / values.length, high: Math.max(...values),
      show: (v) => engineering(Math.abs(v) < 1e-12 * largest(values) ? 0 : v, id[0] === "V" ? "V" : id[0] === "I" ? "A" : "W", 4) };
  }

  at(position: number): Moment | undefined { return this.#selected.at(position); }
  value(position: number): number { return this.#selected.value(position); }

  /** The rows of every run, one run after another, with what was changed in front. */
  csv(): string {
    const { names, values } = this.family.runs, { of } = this.plan;
    const heading = of ? [of.part.name] : ["run", ...names.map(drawnParts)];
    const rows = this.members.flatMap((m, run) => {
      if (!m) return [];
      const lines = m.csv().trimEnd().split("\n");
      // The first tolerance run has every part as drawn, and no list of values.
      const given = new Map([...withoutModels(this.netlist).matchAll(/^(\w+) \w+ \w+ (\S+)/gm)].map(([, name, value]) => [name!, value!]));
      const lead = of ? [values[run]] : [run, ...names.map((name, k) => (run === 0 ? parseValue(given.get(name) ?? "") : values[(run - 1) * names.length + k]))];
      return lines.map((line, i) => (i === 0 ? [...heading, line] : [...lead, line]).join());
    });
    return rows.filter((row, i) => i === 0 || row !== rows[0]).join("\n") + "\n";
  }

  get summary(): string {
    const { of } = this.plan, count = this.members.filter((m) => m).length;
    return of ? `Solved for ${count} values of ${of.part.name}.` : `Solved ${count} times: once as drawn, and ${count - 1} times with every part somewhere within its tolerance.`;
  }
}

/** Arranges the answers of a sweep. run: the one to show on the drawing. */
export function playFamily(family: Family, plan: SweepPlan, netlist: string, run: number): Played {
  const [only] = family.results;
  return family.results.length === 1 && plan.curves === "one" && "values" in only! ? (only.status === "failed" ? new Curves(family, plan, netlist, 0) : new DcCurve(only, plan, netlist))
    : new Curves(family, plan, netlist, run);
}

const DEGREES = 180 / Math.PI;
/** From -180 (not included) to 180. */
const wrap = (degrees: number): number => {
  const turned = degrees - 360 * Math.round(degrees / 360);
  return turned < -179.9999999 ? turned + 360 : turned;
};
type Pair = readonly [re: number, im: number];

/** An AC sweep that can be read at any frequency. Positions are log10(hertz). */
export class Sweep implements Played {
  readonly view: View;
  readonly #positions: Numbers;
  /** Real and imaginary parts in turn, by node and by part. */
  readonly #volts = new Map<string, Numbers>();
  readonly #amperes = new Map<string, Numbers>();
  /** Anything smaller is rounding, as for DC. */
  readonly #noise: { V: number; A: number };
  readonly #high: number;

  constructor(readonly result: AcResult, readonly netlist = "") {
    const { frequencies, nodes, parts, voltages, currents } = result;
    const n = frequencies.length;
    this.#positions = frequencies.map(Math.log10);
    nodes.forEach((name, i) => this.#volts.set(name, voltages.subarray(2 * i * n, 2 * (i + 1) * n)));
    parts.forEach((name, i) => this.#amperes.set(name, currents.subarray(2 * i * n, 2 * (i + 1) * n)));
    const most = (all: Numbers) => {
      let size = 0;
      for (let i = 0; i < all.length; i += 2) size = Math.max(size, Math.hypot(all[i]!, all[i + 1]!));
      return size;
    };
    this.#high = most(voltages);
    this.#noise = { V: result.estimatedError * this.#high, A: result.estimatedError * most(currents) };
    this.view = this.#makeView();
  }

  #makeView(): View {
    const positions = this.#positions, n = positions.length;
    const size = new Map<string, Numbers>(), phase = new Map<string, Numbers>();
    const ids = { V: [] as string[], A: [] as string[] };
    for (const [unit, signals] of [["V", this.#volts], ["A", this.#amperes]] as const)
      for (const [name, z] of signals) {
        const id = `${unit === "V" ? "V" : "I"}(${name})`;
        const decibels = new Float64Array(n), degrees = new Float64Array(n);
        let last: number | undefined;
        for (let i = 0; i < n; ++i) {
          const [re, im] = [z[2 * i]!, z[2 * i + 1]!], amplitude = Math.hypot(re, im);
          if (!(amplitude > this.#noise[unit])) {
            decibels[i] = degrees[i] = NaN;
            continue;
          }
          decibels[i] = 20 * Math.log10(amplitude);
          // Turned by whole circles so that the curve does not jump.
          const angle = wrap(Math.atan2(im, re) * DEGREES);
          degrees[i] = last = last === undefined ? angle : angle + 360 * Math.round((last - angle) / 360);
        }
        ids[unit].push(id);
        size.set(id, decibels);
        phase.set(id, degrees);
      }
    const decibels = (unit: "V" | "A"): Chart => ({
      title: `${unit === "V" ? "Voltage" : "Current"} in dB (0 dB is 1 ${unit})`,
      curves: new Map(ids[unit].map((id) => [id, size.get(id)!])),
      label: (v) => plain(v, "dB"), ticks: decibelTicks, flat: { below: 1e-4, room: 1 }, depth: 200,
    });
    const [low, high] = [positions[0]!, positions[n - 1]!];
    const change = (id: string, p: number, since?: number): string => {
      const more = since === undefined ? NaN : valueAt(positions, size.get(id)!, p) - valueAt(positions, size.get(id)!, since);
      return Number.isNaN(more) ? "" : ` (${more > 0.0005 ? "+" : ""}${level(more, "dB")})`;
    };
    return {
      positions, signals: [...ids.V, ...ids.A].filter((id) => worthListing(id, size.get(id)!.every(Number.isNaN))), rest: (low + high) / 2, axis: "Frequency",
      charts: [decibels("V"), decibels("A"),
        { title: "Phase", curves: phase, label: (v) => plain(v, "°"), ticks: angleTicks, flat: { below: 1e-3, room: 10 }, depth: Infinity }],
      chosen: firstVoltages(ids.V.filter((id) => !size.get(id)!.every(Number.isNaN)), this.netlist),
      describe: (p) => engineering(10 ** p, "Hz", 4),
      describeInterval: (a, b) => {
        const times = 10 ** Math.abs(b - a);
        return `${engineering(Math.abs(10 ** b - 10 ** a), "Hz", 4)}, or ${Number(times.toPrecision(4))} times`;
      },
      ticks: (about) => {
        const { labelled, plain } = logTicks(low, high, about);
        return { labelled: labelled.map((at) => ({ at, label: engineering(10 ** at, "Hz", 4) })), plain };
      },
      reading: (id, p, since) => {
        const db = valueAt(positions, size.get(id)!, p), unit = id[0] === "V" ? "V" : "A";
        if (Number.isNaN(db)) return `0 ${unit}`;
        return `${engineering(10 ** (db / 20), unit, 4)}, ${level(db, "dB")}, ${level(valueAt(positions, phase.get(id)!, p), "°")}${change(id, p, since)}`;
      },
      brief: (id, p, since) => {
        const db = valueAt(positions, size.get(id)!, p);
        return Number.isNaN(db) ? `0 ${id[0] === "V" ? "V" : "A"}` : level(db, "dB") + change(id, p, since);
      },
    };
  }

  /** The size and phase of z between two solved frequencies. They change evenly
   *  along a logarithmic axis, unlike the real and imaginary parts. */
  #between(position: number, noise: number, z: (i: number) => Pair): Phasor {
    const i = indexAt(this.#positions, position);
    const polar = ([re, im]: Pair) => ({ size: Math.hypot(re, im), degrees: Math.atan2(im, re) * DEGREES });
    const a = polar(z(i));
    if (i + 1 >= this.#positions.length || position <= this.#positions[i]!)
      return a.size > noise ? { size: a.size, degrees: wrap(a.degrees) } : { size: 0, degrees: 0 };
    const b = polar(z(i + 1));
    const share = (position - this.#positions[i]!) / (this.#positions[i + 1]! - this.#positions[i]!);
    if (!(a.size > noise) || !(b.size > noise)) return share < 0.5 && a.size > noise ? a : share >= 0.5 && b.size > noise ? b : { size: 0, degrees: 0 };
    return { size: a.size * (b.size / a.size) ** share, degrees: wrap(a.degrees + share * wrap(b.degrees - a.degrees)) };
  }

  at(position: number): Moment {
    const pair = (z: Numbers | undefined, i: number): Pair => (z ? [z[2 * i]!, z[2 * i + 1]!] : [0, 0]);
    const across = (a: string, b: string): Phasor => {
      const [p, q] = [this.#volts.get(a), this.#volts.get(b)];
      return this.#between(position, this.#noise.V, (i) => {
        const [pr, pi] = pair(p, i), [qr, qi] = pair(q, i);
        return [pr - qr, pi - qi];
      });
    };
    const through = (part: string): Phasor => this.#between(position, this.#noise.A, (i) => pair(this.#amperes.get(part), i));
    return {
      volts: new Map([["0", 0], ...[...this.#volts.keys()].map((n) => [n, across(n, "0").size] as const)]),
      amperes: new Map([...this.#amperes.keys()].map((n) => [n, through(n).size])),
      low: 0, high: this.#high, ac: { across, through },
    };
  }

  value(position: number): number { return 10 ** position; }

  /** Amplitude and phase of everything, as from the command line program. */
  csv(): string {
    const signals = [...[...this.#volts].map(([n, z]) => [`V(${n})`, z] as const), ...[...this.#amperes].map(([n, z]) => [`I(${n})`, z] as const)];
    const rows = [["frequency", ...signals.flatMap(([id]) => [id, `${id} degrees`])].join()];
    this.result.frequencies.forEach((f, i) => rows.push([f, ...signals.flatMap(([, z]) =>
      [Math.hypot(z[2 * i]!, z[2 * i + 1]!), Math.atan2(z[2 * i + 1]!, z[2 * i]!) * DEGREES])].join()));
    return rows.join("\n") + "\n";
  }

  get summary(): string {
    const f = this.result.frequencies;
    return `Solved at ${f.length} frequencies from ${engineering(f[0]!, "Hz", 4)} to ${engineering(f[f.length - 1]!, "Hz", 4)}.`;
  }
}

/** A level or angle for reading: nobody needs less than a thousandth. */
const level = (value: number, unit: string): string => plain(Math.round(value * 1000) / 1000, unit);

export class Readings {
  readonly low: number;
  readonly high: number;

  constructor(readonly moment: Moment, readonly nets: Nets) {
    this.low = moment.low;
    this.high = moment.high;
  }

  netVolts(net: string | undefined): number | undefined {
    return net === undefined ? undefined : this.moment.volts.get(net);
  }

  /** What a voltmeter reads between two nets. Undefined if a lead hangs loose. */
  between(red: string, black: string): number | Phasor | undefined {
    const [a, b] = [this.netVolts(red), this.netVolts(black)];
    return a === undefined || b === undefined ? undefined : this.moment.ac ? this.moment.ac.across(red, black) : a - b;
  }

  part(part: Part): PartReading | undefined {
    if (part.kind === "T" || part.kind === "K") return this.#twoPart(part);
    if (part.kind === "U" || part.kind === "N") {
      const [red, black = "0"] = pins(part).map((p) => this.nets.at.get(key(p)) ?? "") as [string, string?];
      const volts = this.between(red, black);
      if (typeof volts === "object") return { volts: volts.size, amperes: 0, flow: [0, 0], phase: { volts: volts.degrees, amperes: 0 } };
      return volts === undefined ? undefined : { volts, amperes: 0, flow: [0, 0] };
    }
    if (isChip(part.kind)) return this.#chip(part, CHIPS[part.kind].pins);
    if (part.kind === "SUB") return this.#imported(part);
    const transistor = isBipolar(part.kind), mosfet = isMosfet(part.kind);
    const main = transistor ? `${part.name}.c` : mosfet ? `${part.name}.d` : part.kind === "A" ? `V${part.name}` : part.name;
    const amperes = this.moment.amperes.get(main);
    const all = pins(part);
    const [a, b] = transistor || mosfet ? [all[0], all[2]] : all;
    if (amperes === undefined || !a || !b) return undefined;
    const { ac } = this.moment;
    const net = (p: typeof a) => this.nets.at.get(key(p)) ?? "0";
    if (part.kind === "X") {
      const out = all[2]!, sign = -Math.sign(amperes);
      if (ac) {
        const volts = ac.across(net(out), "0"), current = ac.through(part.name);
        return { volts: volts.size, amperes: current.size, flow: [0, 0], phase: { volts: volts.degrees, amperes: current.degrees },
          between: ac.across(net(a), net(b)).size };
      }
      const volts = (p: typeof a) => this.netVolts(net(p)) ?? 0;
      return { volts: volts(out), amperes, between: volts(a) - volts(b),
        flow: [sign * Math.sign(out[0] - part.x), sign * Math.sign(out[1] - part.y)] };
    }
    if (ac) {
      const volts = ac.across(net(a), net(b)), current = ac.through(main);
      return {
        volts: volts.size, amperes: current.size, flow: [0, 0], phase: { volts: volts.degrees, amperes: current.degrees },
        ...(transistor && { base: { volts: ac.across(net(all[1]!), net(b)).size, amperes: ac.through(`${part.name}.b`).size } }),
        ...(mosfet && { gate: ac.across(net(all[1]!), net(b)).size, gateCurrent: ac.through(`${part.name}.g`).size }),
      };
    }
    const at = (p: typeof a) => this.netVolts(this.nets.at.get(key(p))) ?? 0;
    const sign = Math.sign(amperes);
    return {
      volts: at(a) - at(b), amperes, flow: [sign * Math.sign(b[0] - a[0]), sign * Math.sign(b[1] - a[1])],
      ...(part.kind === "S" && { closed: isClosed(part.value, this.moment.time) }),
      ...(transistor && { base: { volts: at(all[1]!) - at(b), amperes: this.moment.amperes.get(`${part.name}.b`) ?? 0 } }),
      ...(mosfet && { gate: at(all[1]!) - at(b), gateCurrent: this.moment.amperes.get(`${part.name}.g`) ?? 0 }),
    };
  }

  #chip(part: Part, all: (typeof CHIPS)["NOT"]["pins"]): PartReading | undefined {
    const at = pins(part), { moment } = this;
    const logic = new Map(all.flatMap(({ name }) => { const high = moment.logic?.get(`${part.name}.${name}`); return high === undefined ? [] : [[name, high] as const]; }));
    if (logic.size === 0) return undefined;
    const outputs = all.flatMap(({ name, label, logic: way }, i) => {
      if (way !== "out") return [];
      const amperes = moment.amperes.get(`${part.name}.${name}`);
      return [{ label: name === "nq" ? "Not Q" : label, volts: this.netVolts(this.nets.at.get(key(at[i]!))) ?? 0, ...(amperes !== undefined && { amperes }) }];
    });
    return { volts: outputs[0]!.volts, amperes: outputs[0]!.amperes ?? 0, flow: [0, 0], logic, outputs };
  }

  #imported(part: Part): PartReading | undefined {
    const placed = readPlaced(part.value), at = pins(part), { moment } = this, { ac } = moment;
    if (!placed || placed.pins.some((pin) => !moment.amperes.has(`${part.name}.${pin}`))) return undefined;
    const titles = pinTitles(placed), net = (i: number) => this.nets.at.get(key(at[i]!)) ?? "0";
    const all = placed.pins.map((pin, i) => {
      const name = `${part.name}.${pin}`, label = titles[i]!;
      if (!ac) return { label, volts: this.netVolts(net(i)) ?? 0, amperes: moment.amperes.get(name)! };
      const volts = ac.across(net(i), "0"), current = ac.through(name);
      return { label, volts: volts.size, amperes: current.size, phase: { volts: volts.degrees, amperes: current.degrees } };
    });
    const main = mainPin(part);
    if (main === undefined) return { volts: 0, amperes: 0, flow: [0, 0], pins: all };
    const { volts, amperes, phase } = all[main]!;
    // Through the part: from a diode's anode to its cathode, from collector to emitter. For an op-amp in its output.
    const toward = placed.look.startsWith("OPAMP") ? undefined : at[at.length - 1]!, sign = Math.sign(amperes), from = at[main]!;
    const [dx, dy] = toward ? [toward[0] - from[0], toward[1] - from[1]] : [part.x - from[0], part.y - from[1]];
    return { volts, amperes, flow: ac ? [0, 0] : [sign * Math.sign(dx), sign * Math.sign(dy)], pins: all, ...(phase && { phase }) };
  }

  /** A transformer or potentiometer, which the netlist writes as two parts. */
  #twoPart(part: Part): PartReading | undefined {
    const all = pins(part), coil = part.kind === "T";
    const names = coil ? [`L${part.name}_1`, `L${part.name}_2`] : [`${part.name}_1`, `${part.name}_2`];
    const read = (name: string, a: Point, b: Point) => {
      const amperes = this.moment.amperes.get(name), { ac } = this.moment;
      const [p, q] = [a, b].map((point) => this.nets.at.get(key(point)) ?? "0") as [string, string];
      if (amperes === undefined) return undefined;
      if (!ac) return { volts: (this.netVolts(p) ?? 0) - (this.netVolts(q) ?? 0), amperes, flow: [Math.sign(amperes) * Math.sign(b[0] - a[0]), Math.sign(amperes) * Math.sign(b[1] - a[1])] as const };
      const volts = ac.across(p, q), current = ac.through(name);
      return { volts: volts.size, amperes: current.size, flow: [0, 0] as const, phase: { volts: volts.degrees, amperes: current.degrees } };
    };
    const first = read(names[0]!, all[0]!, all[1]!);
    const second = coil ? read(names[1]!, all[2]!, all[3]!) : read(names[1]!, all[1]!, all[2]!);
    if (!first || !second) return undefined;
    // Along the body, not towards the slider.
    const [a, , b] = all as [Point, Point, Point], sign = Math.sign(first.amperes);
    const flow = coil || this.moment.ac ? first.flow : [sign * Math.sign(b[0] - a[0]), sign * Math.sign(b[1] - a[1])] as const;
    return { ...first, flow, second: { volts: second.volts, amperes: second.amperes } };
  }

  /** Position of a voltage on the colour scale, from 0 to 1. */
  position(volts: number): number {
    return this.high > this.low ? (volts - this.low) / (this.high - this.low) : 0;
  }

  colour(volts: number | undefined): string {
    if (volts === undefined) return "var(--ink)";
    const t = this.position(volts);
    return t < 0.5
      ? `color-mix(in oklab, var(--mid) ${(t * 200).toFixed(1)}%, var(--low))`
      : `color-mix(in oklab, var(--high) ${((t - 0.5) * 200).toFixed(1)}%, var(--mid))`;
  }
}

/** Says where the current goes, in words. */
export function flowWords(part: Part, reading: PartReading): string {
  if (reading.amperes === 0) return "";
  if (part.kind === "V") return reading.amperes < 0 ? "out of the + end" : "into the + end";
  if (part.kind === "X") return reading.amperes < 0 ? "out of the output" : "into the output";
  // An alternating current goes both ways. Its phase is counted from first pin to second.
  const [a, b] = pins(part) as [readonly [number, number], readonly [number, number]];
  const [dx, dy] = reading.phase ? [b[0] - a[0], b[1] - a[1]] : reading.flow;
  return dx > 0 ? "left to right" : dx < 0 ? "right to left" : dy > 0 ? "downwards" : "upwards";
}

const THERMAL_VOLTAGE = 0.025865; // at 27 °C, as in the solver

/** What a transistor is doing, in the words of a textbook. It is judged by the
 *  currents its voltages would cause if they stayed: while its charge moves, the
 *  currents in its wires say something else. numbers: its IS, BF and BR. */
export function transistorState(kind: Kind, reading: PartReading, numbers: readonly number[]): string {
  const [saturation = 0, forwardGain = 1, reverseGain = 1] = numbers;
  // A PNP is an NPN with every voltage reversed.
  const sign = kind === "B" ? -1 : 1, vbe = sign * reading.base!.volts, across = (volts: number) => saturation * Math.expm1(volts / THERMAL_VOLTAGE);
  const forward = across(vbe), reverse = across(vbe - sign * reading.volts);
  const ib = forward / forwardGain + reverse / reverseGain, ic = forward - reverse - reverse / reverseGain;
  if (Math.abs(ic) + Math.abs(ib) < 1e-6) return "off";
  if (ic < 0) return "conducting backwards";
  return ic < 0.9 * forwardGain * ib ? "saturated (fully on)" : "active (amplifying)";
}

/** What a MOSFET is doing. threshold: its VTO, usually negative for a PMOS. */
export function mosfetState(kind: Kind, reading: PartReading, threshold: number): string {
  // A PMOS is an NMOS with every voltage reversed.
  const sign = kind === "P" ? -1 : 1;
  const atSource = sign * (reading.gate! - threshold), atDrain = atSource - sign * reading.volts;
  if (atSource <= 0 && atDrain <= 0) return "off";
  if (sign * reading.volts < 0) return "conducting backwards";
  return atDrain > 0 ? "linear region (like a resistor)" : "saturation region (amplifying)";
}

/** What an op-amp is doing. value: its numbers. */
export function opampState(reading: PartReading, value: string): string {
  const number = (name: string) => numberOf("X", value, name) ?? 0;
  const low = number("LOW"), high = number("HIGH"), most = number("IMAX"), used = most > 0 ? Math.abs(reading.amperes) / most : 0;
  if (used > 0.98) return "at its largest current";
  // Behind its output resistance the voltage is further out. Close to its largest current that takes more, as in the solver.
  const inside = reading.volts - reading.amperes * number("ROUT") * (used > 1e-6 ? Math.atanh(used) / used : 1);
  const share = (inside - low) / (high - low);
  return share > 0.999 ? "at its highest output" : share < 0.001 ? "at its lowest output" : "amplifying";
}

/** Power is positive when the part absorbs it. */
export function powerWords(part: Part, reading: PartReading): string {
  const watts = reading.pins ? reading.pins.reduce((all, pin) => all + pin.volts * pin.amperes, 0) : reading.volts * reading.amperes + (reading.base ? reading.base.volts * reading.base.amperes : 0) + (reading.gate ?? 0) * (reading.gateCurrent ?? 0)
    + (reading.second ? reading.second.volts * reading.second.amperes : 0);
  const amount = engineering(Math.abs(watts), "W", 3);
  if (part.kind === "R" || watts === 0) return amount;
  return `${amount} ${watts < 0 ? "delivered" : "absorbed"}`;
}

