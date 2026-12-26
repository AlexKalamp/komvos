// What an oscilloscope and a multimeter work out from a stretch of a wave. Between two of the solver's points the
// wave is a straight line, as it is drawn, and the averages here are exact for that line.
import { type Numbers, indexAt, valueAt } from "../waves";

export interface Measured {
  readonly low: number;
  readonly high: number;
  /** The average: what a multimeter shows on DC. */
  readonly mean: number;
  readonly rms: number;
  /** RMS of what is left without the average: what a multimeter shows on AC. */
  readonly ac: number;
  /** In hertz. Undefined unless the wave repeats at least twice, evenly. */
  readonly frequency: number | undefined;
}

/** A wave must swing this share of its height to either side of a level before the next crossing counts, or a
 *  ripple around the level would count as many. */
const HYSTERESIS = 0.1;
/** Periods may differ this much from their average. */
const UNEVEN = 0.05;

/** The times at which the wave rises through a level, or falls. */
export function crossings(times: Numbers, values: Numbers, level: number, rising: boolean, margin: number, from: number, to: number): number[] {
  const out: number[] = [], sign = rising ? 1 : -1;
  let ready = false;
  for (let i = indexAt(times, from); i < times.length && times[i]! <= to; ++i) {
    const above = sign * (values[i]! - level);
    if (above <= -margin) ready = true;
    if (!ready || above < 0 || i === 0) continue;
    const before = sign * (values[i - 1]! - level);
    // The point before may already be above, if the level was only just missed there.
    const at = before >= 0 ? times[i - 1]! : times[i - 1]! + ((times[i]! - times[i - 1]!) * -before) / (above - before);
    if (at >= from) out.push(at);
    ready = false;
  }
  return out;
}

/** Mean and mean square of a wave less a constant, over a stretch of time. */
function averages(times: Numbers, values: Numbers, less: number, from: number, to: number): { mean: number; square: number } {
  let mean = 0, square = 0, t = from, v = valueAt(times, values, from) - less;
  const add = (time: number, value: number) => {
    const h = time - t;
    mean += (h * (v + value)) / 2;
    square += (h * (v * v + v * value + value * value)) / 3;
    [t, v] = [time, value];
  };
  for (let i = indexAt(times, from) + 1; i < times.length && times[i]! < to; ++i) add(times[i]!, values[i]! - less);
  add(to, valueAt(times, values, to) - less);
  return { mean: mean / (to - from), square: square / (to - from) };
}

export function measure(times: Numbers, values: Numbers, from: number, to: number): Measured | undefined {
  from = Math.max(from, times[0] ?? Infinity);
  to = Math.min(to, times[times.length - 1] ?? -Infinity);
  if (!(to > from)) return undefined;
  let low = Math.min(valueAt(times, values, from), valueAt(times, values, to)), high = Math.max(valueAt(times, values, from), valueAt(times, values, to));
  for (let i = indexAt(times, from) + 1; i < times.length && times[i]! < to; ++i) {
    low = Math.min(low, values[i]!);
    high = Math.max(high, values[i]!);
  }
  let frequency: number | undefined, whole: [number, number] = [from, to];
  // A swing this small is rounding.
  if (high - low > 1e-9 * Math.max(Math.abs(low), Math.abs(high))) {
    const at = crossings(times, values, (low + high) / 2, true, HYSTERESIS * (high - low), from, to);
    const first = at[0]!, last = at[at.length - 1]!, period = (last - first) / (at.length - 1);
    if (at.length >= 3 && at.every((t, i) => i === 0 || Math.abs(t - at[i - 1]! - period) <= UNEVEN * period)) {
      frequency = 1 / period;
      // Over part of a period, the average of a sine is not zero.
      whole = [first, last];
    }
  }
  const { mean, square } = averages(times, values, 0, ...whole);
  // Not the difference of the two squares: with a small ripple on a large voltage, only rounding would be left.
  return { low, high, mean, rms: Math.sqrt(square), ac: Math.sqrt(averages(times, values, mean, ...whole).square), frequency };
}

export interface Trigger { readonly rising: boolean; /** Undefined: half way up the wave. */ readonly level: number | undefined }

/** Where a screen of this width should begin so that a repeating wave stands still: the latest crossing with a full
 *  screen after it, which goes one tenth in from the left. Undefined if the wave does not cross the level. */
export function triggered(times: Numbers, values: Numbers, { rising, level }: Trigger, now: number, width: number): number | undefined {
  const last = now - 0.9 * width, from = Math.max(times[0] ?? 0, last - 2 * width);
  const seen = measure(times, values, from, now);
  if (!seen || last < from) return undefined;
  const at = crossings(times, values, level ?? (seen.low + seen.high) / 2, rising, HYSTERESIS * (seen.high - seen.low), from, last);
  return seen.high > seen.low && at.length > 0 ? at[at.length - 1]! - 0.1 * width : undefined;
}

/** 1, 2 or 5 times a power of ten, not below the value. */
export function roundUp(value: number): number {
  const power = 10 ** Math.floor(Math.log10(value) + 1e-9);
  // Written as text and back, or 5 times 1e-6 would be 0.0000049999.
  return Number(`${[1, 2, 5, 10].find((digit) => digit * power >= value * (1 - 1e-9))! }e${Math.round(Math.log10(power))}`);
}

/** Squares from the middle of the screen to the zero line, upwards, and volts per square. */
export interface Scale { readonly zero: number; readonly per: number }

/** A scale that shows all of a wave from low to high on a screen eight squares high. It stays as it is while the wave
 *  still fits and fills a fair part of the screen, or the picture would jump all the time. */
export function fitScale(low: number, high: number, now: Scale | undefined): Scale {
  low = Math.min(low, 0);
  high = Math.max(high, 0);
  const swing = high - low;
  if (!(swing > 1e-12)) return now ?? { zero: 0, per: 1 };
  const zero = low > -0.05 * swing ? -3 : high < 0.05 * swing ? 3 : 0;
  const per = roundUp(zero === 0 ? Math.max(high, -low) / 3.8 : swing / 6.8);
  if (now && high / now.per + now.zero <= 4 && low / now.per + now.zero >= -4 && now.per <= 2.5 * per && (zero === now.zero || now.zero === 0)) return now;
  return { zero, per };
}

/** A number from roundUp, moved up or down the row 1, 2, 5, 10, 20 and so on. */
export function stepBy(value: number, steps: number): number {
  const power = Math.floor(Math.log10(value) + 1e-9), digit = Math.round(value / 10 ** power);
  const place = 3 * power + [1, 2, 5].indexOf(digit) + steps;
  return Number(`${[1, 2, 5][((place % 3) + 3) % 3]}e${Math.floor(place / 3)}`);
}
