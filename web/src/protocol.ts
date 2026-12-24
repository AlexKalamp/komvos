// Messages between the page and the solver's Web Worker.
import type { AcResult, DcResult, Equations, TransientResult } from "./wasm/komvos.mjs";

export type { AcResult, DcResult, Equations, TransientResult };
export interface Job {
  readonly netlist: string;
  /** stop: seconds, or 0 to let the solver choose. Without this or ac, DC. */
  readonly transient?: { readonly stop: number; readonly steady: boolean };
  /** Frequencies in hertz. */
  readonly ac?: { readonly start: number; readonly stop: number };
}
export type Result = DcResult | TransientResult | AcResult;
export const isTransient = (r: Result): r is TransientResult => "times" in r;
export const isAc = (r: Result): r is AcResult => "frequencies" in r;

/** explain: return the equations instead, at this time or frequency. */
export type Request = { id: number; job: Job; explain?: number };
export type Response = { id: number; result: Result | Equations } | { id: number; error: string };
