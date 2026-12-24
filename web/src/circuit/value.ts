// Reads part values as the solver does (solver/src/value.cpp). A test checks
// that the two always agree.
import type { Kind } from "./drawing";

const SCALES: Record<string, number> = {
  t: 1e12, g: 1e9, meg: 1e6, k: 1e3, m: 1e-3, u: 1e-6, n: 1e-9, p: 1e-12, f: 1e-15, "": 1,
};

export function parseValue(text: string): number | undefined {
  const match = /^([+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?)(meg|[tgkmunpf])?(ohms?|volts?|v|a)?$/i.exec(text);
  if (!match) return undefined;
  const [, number, scale = "", unit = ""] = match;
  if (scale === "" && unit.toLowerCase() === "a") return undefined; // ngspice reads "10A" as 10 atto
  const value = Number(number) * SCALES[scale.toLowerCase()]!;
  return Number.isFinite(value) ? value : undefined;
}

/** Accepts what people paste, such as "4.7 kΩ" or "10 µA", in netlist form. */
export function tidyValue(text: string): string {
  return text.replace(/\s+/g, "").replace(/[µμ]/g, "u").replace(/[ΩΩ]/g, "ohm");
}

export const UNITS: Record<Kind, string> = { R: "Ω", V: "V", I: "A", G: "" };

/** Explains why a value cannot be used, or returns undefined if it can. */
export function valueProblem(kind: Kind, text: string): string | undefined {
  const value = parseValue(text);
  if (value === undefined) return "Use a number such as 100, 4.7k, 10m or 1meg.";
  if (kind === "R" && (value <= 0 || !Number.isFinite(1 / value))) return "Resistance must be greater than zero.";
  return undefined;
}
