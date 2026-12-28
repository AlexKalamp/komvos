// What the spectrum view needs to know about a circuit: the basic frequency of its waves.
import type { Analysis, Drawing } from "./drawing";
import { parseValue, splitSpec } from "./value";

export interface SpectrumSettings {
  readonly on: boolean;
  /** Hertz, as typed. Empty takes it from a source. */
  readonly frequency: string;
  /** Bars on a scale of decibels, which shows small harmonics beside large ones. */
  readonly decibels: boolean;
}

export const NO_SPECTRUM: SpectrumSettings = { on: false, frequency: "", decibels: false };
export const spectrumOf = (a: Analysis): SpectrumSettings => a.spectrum ?? NO_SPECTRUM;
/** Whether it is on show. A sweep has its own curves, and only a transient has waves. */
export const wantsSpectrum = (a: Analysis): boolean => a.type === "transient" && a.sweep?.on !== true && spectrumOf(a).on;

export interface SpectrumPlan {
  readonly frequency?: number;
  /** The source it was taken from, or none if it was typed. */
  readonly from?: string;
  readonly problem?: string;
}

/** The slowest source that repeats sets the frequency, unless one was typed. */
export function planSpectrum(d: Drawing): SpectrumPlan {
  const { frequency } = spectrumOf(d.analysis);
  if (frequency !== "") {
    const hertz = parseValue(frequency);
    return hertz !== undefined && hertz > 0 ? { frequency: hertz } : { problem: "Use a frequency such as 50, 1k or 10meg, or leave it empty." };
  }
  let slowest: { frequency: number; from: string } | undefined;
  for (const { kind, name, value } of d.parts) {
    if (kind !== "V" && kind !== "I") continue;
    const spec = splitSpec(kind, value), number = (i: number) => parseValue(spec?.texts[i] ?? "") ?? 0;
    const hertz = spec?.shape === "sin" && number(1) !== 0 ? number(2) : spec?.shape === "pulse" && number(0) !== number(1) ? 1 / number(6) : 0;
    if (hertz > 0 && Number.isFinite(hertz) && !(slowest && slowest.frequency <= hertz)) slowest = { frequency: Number(hertz.toPrecision(12)), from: name };
  }
  return slowest ?? { problem: "No source here repeats. Type the basic frequency of the wave." };
}
