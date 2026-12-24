// Waveform arithmetic for the plot. No page elements here, so it can be tested
// without a browser.

export type Numbers = Float64Array<ArrayBuffer>;

export interface Signal {
  /** "V(n1)" or "I(R1)": also the heading in the CSV file. */
  readonly id: string;
  readonly unit: "V" | "A";
  readonly values: Numbers;
}

export interface Waves {
  readonly times: Numbers;
  readonly signals: readonly Signal[];
}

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
      if (values[j]! < values[low]!) low = j;
      if (values[j]! > values[high]!) high = j;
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
export function toCsv({ times, signals }: Waves): string {
  const rows = [["time", ...signals.map((s) => s.id)].join()];
  for (let i = 0; i < times.length; ++i) rows.push([times[i], ...signals.map((s) => s.values[i])].join());
  return rows.join("\n") + "\n";
}
