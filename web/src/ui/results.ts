// The solver's answer, arranged for the drawing and the side panel.
import { type Part, key, pins } from "../circuit/drawing";
import type { Nets } from "../circuit/netlist";
import { engineering } from "../format";
import type { DcResult } from "../protocol";

export interface PartReading {
  /** Voltage of the first pin minus the second. */
  readonly volts: number;
  /** From the first pin to the second, through the part. */
  readonly amperes: number;
  /** Where current really flows on the drawing. (0,0) if there is none. */
  readonly flow: readonly [dx: number, dy: number];
}

export class Readings {
  readonly #volts: Map<string, number>;
  readonly #amperes: Map<string, number>;
  readonly low: number;
  readonly high: number;

  constructor(result: DcResult, readonly nets: Nets) {
    // Anything below the solver's own error estimate is rounding noise, such as
    // 1e-19 A in a balanced bridge. Show it as the zero it stands for.
    const clean = (values: Float64Array) => {
      const largest = values.reduce((most, v) => Math.max(most, Math.abs(v)), 0);
      return [...values].map((v) => (Math.abs(v) <= result.estimatedError * largest ? 0 : v));
    };
    const volts = clean(result.voltages), amperes = clean(result.currents);
    this.#volts = new Map([["0", 0], ...result.nodes.map((n, i) => [n, volts[i]!] as const)]);
    this.#amperes = new Map(result.parts.map((n, i) => [n, amperes[i]!]));
    this.low = Math.min(...this.#volts.values());
    this.high = Math.max(...this.#volts.values());
  }

  netVolts(net: string | undefined): number | undefined {
    return net === undefined ? undefined : this.#volts.get(net);
  }

  part(part: Part): PartReading | undefined {
    const amperes = this.#amperes.get(part.name);
    const [a, b] = pins(part);
    if (amperes === undefined || !a || !b) return undefined;
    const at = (p: typeof a) => this.netVolts(this.nets.at.get(key(p))) ?? 0;
    const sign = Math.sign(amperes);
    return { volts: at(a) - at(b), amperes, flow: [sign * Math.sign(b[0] - a[0]), sign * Math.sign(b[1] - a[1])] };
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

/** Power is positive when the part absorbs it. */
export function powerWords(part: Part, reading: PartReading): string {
  const watts = reading.volts * reading.amperes;
  const amount = engineering(Math.abs(watts), "W", 3);
  if (part.kind === "R" || watts === 0) return amount;
  return `${amount} ${watts < 0 ? "delivered" : "absorbed"}`;
}

