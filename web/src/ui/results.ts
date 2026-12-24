// The solver's answer at one moment, arranged for the drawing and side panel.
import { type Part, key, pins } from "../circuit/drawing";
import type { Nets } from "../circuit/netlist";
import { engineering } from "../format";
import type { DcResult, TransientResult } from "../protocol";
import { type Numbers, type Waves, range, valueAt } from "../waves";

export interface PartReading {
  /** Voltage of the first pin minus the second. */
  readonly volts: number;
  /** From the first pin to the second, through the part. */
  readonly amperes: number;
  /** Where current really flows on the drawing. (0,0) if there is none. */
  readonly flow: readonly [dx: number, dy: number];
  /** Only for a transistor. The numbers above are then those from collector to
   *  emitter, and the current is the one into the collector. */
  readonly base?: { readonly volts: number; readonly amperes: number };
}

/** Voltages and currents by name, and the ends of the colour scale. */
interface Moment {
  readonly volts: ReadonlyMap<string, number>;
  readonly amperes: ReadonlyMap<string, number>;
  readonly low: number;
  readonly high: number;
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
    low: Math.min(0, ...volts),
    high: Math.max(0, ...volts),
  };
}

/** A transient answer that can be read at any moment. */
export class Recording {
  readonly waves: Waves;
  readonly #low: number;
  readonly #high: number;
  readonly #noise: { V: number; A: number };

  constructor(readonly result: TransientResult) {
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
    this.#low = Math.min(0, low);
    this.#high = Math.max(0, high);
    this.#noise = { V: result.voltageError, A: result.currentError }; // as for DC
  }

  at(time: number): Moment {
    const volts = new Map([["0", 0]]), amperes = new Map<string, number>();
    for (const { id, unit, values } of this.waves.signals) {
      const v = valueAt(this.waves.times, values, time);
      (unit === "V" ? volts : amperes).set(id.slice(2, -1), Math.abs(v) <= this.#noise[unit] ? 0 : v);
    }
    return { volts, amperes, low: this.#low, high: this.#high };
  }
}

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

  part(part: Part): PartReading | undefined {
    const transistor = part.kind === "Q";
    const amperes = this.moment.amperes.get(transistor ? `${part.name}.c` : part.name);
    const all = pins(part);
    const [a, b] = transistor ? [all[0], all[2]] : all;
    if (amperes === undefined || !a || !b) return undefined;
    const at = (p: typeof a) => this.netVolts(this.nets.at.get(key(p))) ?? 0;
    const sign = Math.sign(amperes);
    return {
      volts: at(a) - at(b), amperes, flow: [sign * Math.sign(b[0] - a[0]), sign * Math.sign(b[1] - a[1])],
      ...(transistor && { base: { volts: at(all[1]!) - at(b), amperes: this.moment.amperes.get(`${part.name}.b`) ?? 0 } }),
    };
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
  const [dx, dy] = reading.flow;
  return dx > 0 ? "left to right" : dx < 0 ? "right to left" : dy > 0 ? "downwards" : "upwards";
}

/** What a transistor is doing, in the words of a textbook. */
export function transistorState(reading: PartReading, forwardGain: number): string {
  const ic = reading.amperes, ib = reading.base!.amperes;
  if (Math.abs(ic) + Math.abs(ib) < 1e-6) return "off";
  if (ic < 0) return "conducting backwards";
  return ic < 0.9 * forwardGain * ib ? "saturated (fully on)" : "active (amplifying)";
}

/** Power is positive when the part absorbs it. */
export function powerWords(part: Part, reading: PartReading): string {
  const watts = reading.volts * reading.amperes + (reading.base ? reading.base.volts * reading.base.amperes : 0);
  const amount = engineering(Math.abs(watts), "W", 3);
  if (part.kind === "R" || watts === 0) return amount;
  return `${amount} ${watts < 0 ? "delivered" : "absorbed"}`;
}

