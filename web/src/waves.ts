// Waveform arithmetic for the plot. No page elements here, so it can be tested
// without a browser.

export type Numbers = Float64Array<ArrayBuffer>;

export interface Signal {
  /** "V(n1)", "I(R1)" or "P(R1)": also the heading in the CSV file. */
  readonly id: string;
  readonly unit: "V" | "A" | "W";
  readonly values: Numbers;
}

export interface Waves {
  readonly times: Numbers;
  readonly signals: readonly Signal[];
}

/** One chart of the plot. Charts share the horizontal axis but not a scale. */
export interface Chart {
  readonly title: string;
  /** Curves by signal id. NaN leaves a gap. */
  readonly curves: ReadonlyMap<string, Numbers>;
  /** A mark's text on the vertical axis. */
  label(value: number): string;
  ticks(low: number, high: number, about: number): number[];
  /** Curves that move less than this are flat, and get this much room around them. */
  readonly flat: { readonly below: number; readonly room: number };
  /** Values this far below the highest are cut off. */
  readonly depth: number;
}

/** What the plot needs to know. Positions run along the horizontal axis:
 *  seconds, powers of ten of the frequency, or the values of a part. */
export interface View {
  readonly positions: Numbers;
  readonly charts: readonly Chart[];
  readonly signals: readonly string[];
  /** Shown until the reader chooses. */
  readonly chosen: readonly string[];
  /** Where the cursor stands until the reader moves it. */
  readonly rest: number;
  readonly axis: string;
  describe(position: number): string;
  describeInterval(a: number, b: number): string;
  ticks(about: number): { labelled: { at: number; label: string }[]; plain: number[] };
  /** Text for the legend, with the change since another position if given. */
  reading(id: string, position: number, since?: number): string;
  /** A shorter one, for when many stand side by side. */
  brief?(id: string, position: number, since?: number): string;
  /** With several runs of the same circuit, one signal is on show at a time, with a curve for each run.
   *  Everything above then belongs to the selected run. */
  readonly family?: {
    readonly runs: readonly { readonly run: number; readonly view: View }[];
    /** By number of the run, also for those without an answer. */
    readonly labels: readonly string[];
    readonly selected: number;
    /** Whether the runs are random, rather than one for each value. */
    readonly tolerance: boolean;
    summary(id: string, position: number): { low: number; mean: number; high: number; show(v: number): string } | undefined;
  };
}

/** Marks for an axis of powers of ten, from 10^low to 10^high. */
export function logTicks(low: number, high: number, about: number): { labelled: number[]; plain: number[] } {
  if (!(high > low)) return { labelled: [], plain: [] };
  if (high - low < 1) return { labelled: ticks(10 ** low, 10 ** high, about).map(Math.log10), plain: [] };
  const step = Math.max(1, Math.ceil((high - low) / Math.max(1, about)));
  const roomy = about / (high - low) >= 3;
  const labelled: number[] = [], plain: number[] = [];
  for (let decade = Math.floor(low); decade <= high; ++decade)
    for (let digit = 1; digit < 10; ++digit) {
      const at = decade + Math.log10(digit);
      if (at < low - 1e-9 || at > high + 1e-9) continue;
      if (digit === 1 ? decade % step === 0 : roomy && (digit === 2 || digit === 5)) labelled.push(at);
      else if (step === 1 || digit === 1) plain.push(at);
    }
  return { labelled, plain };
}

/** Marks at multiples of the first of these steps that leaves room. */
const ticksFrom = (steps: readonly number[]) => (low: number, high: number, about: number): number[] => {
  const rough = (high - low) / Math.max(1, about);
  const step = steps.find((s) => s >= rough * 0.999) ?? steps.at(-1)!;
  const out: number[] = [];
  for (let k = Math.ceil(low / step - 1e-9); k * step <= high + step * 1e-9; ++k) out.push(k * step || 0);
  return out;
};
export const angleTicks = ticksFrom([1, 2, 5, 10, 15, 30, 45, 90, 180, 360, 720, 1440]);
/** 20 dB is ten times. */
export const decibelTicks = ticksFrom([0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 40, 60, 100, 200]);

/** Index of the last time that is not after t. */
export function indexAt(times: Numbers, t: number): number {
  let low = 0, high = times.length - 1;
  while (low < high) {
    const middle = (low + high + 1) >> 1;
    if (times[middle]! <= t) low = middle;
    else high = middle - 1;
  }
  return low;
}

/** The value at any time, on a straight line between the solver's points. */
export function valueAt(times: Numbers, values: Numbers, t: number): number {
  const i = indexAt(times, t);
  if (i + 1 >= times.length || t <= times[i]!) return values[i]!;
  const share = (t - times[i]!) / (times[i + 1]! - times[i]!);
  return values[i]! + share * (values[i + 1]! - values[i]!);
}

export function range(values: Numbers): [low: number, high: number] {
  let low = Infinity, high = -Infinity;
  for (const v of values) {
    if (v < low) low = v;
    if (v > high) high = v;
  }
  return [low, high];
}

/**
 * Points for drawing a curve in a number of pixel columns. Each column keeps its
 * first, lowest, highest and last point, so no spike is lost however many
 * points there are.
 */
export function thin(times: Numbers, values: Numbers, columns: number): [t: number, v: number][] {
  const out: [number, number][] = [];
  const n = times.length;
  if (n <= 4 * columns) {
    for (let i = 0; i < n; ++i) out.push([times[i]!, values[i]!]);
    return out;
  }
  const start = times[0]!, width = (times[n - 1]! - start) / columns;
  for (let i = 0; i < n; ) {
    const column = Math.min(columns - 1, Math.floor((times[i]! - start) / width));
    let low = i, high = i, j = i;
    for (; j < n && Math.min(columns - 1, Math.floor((times[j]! - start) / width)) === column; ++j) {
      if (values[j]! < values[low]! || Number.isNaN(values[low])) low = j;
      if (values[j]! > values[high]! || Number.isNaN(values[high])) high = j;
    }
    for (const k of [...new Set([i, low, high, j - 1])].sort((a, b) => a - b)) out.push([times[k]!, values[k]!]);
    i = j;
  }
  return out;
}

/** Round numbers covering low to high: steps of 1, 2 or 5 times a power of ten. */
export function ticks(low: number, high: number, about: number): number[] {
  const rough = (high - low) / Math.max(1, about);
  if (!(rough > 0) || !Number.isFinite(rough)) return [];
  const power = 10 ** Math.floor(Math.log10(rough));
  const step = power * ([1, 2, 5].find((digit) => digit * power >= rough * 0.999) ?? 10);
  const out: number[] = [];
  for (let k = Math.ceil(low / step - 1e-9); k * step <= high + step * 1e-9; ++k) out.push(k === 0 ? 0 : k * step);
  return out;
}

/** One row per time, in seconds, volts and amperes, with nothing rounded. */
export function toCsv({ times, signals }: Waves, axis = "time"): string {
  const rows = [[axis, ...signals.map((s) => s.id)].join()];
  for (let i = 0; i < times.length; ++i) rows.push([times[i], ...signals.map((s) => s.values[i])].join());
  return rows.join("\n") + "\n";
}
