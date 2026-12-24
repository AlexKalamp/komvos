// Messages between the page and the solver's Web Worker.
import type { DcResult, TransientResult } from "./wasm/komvos.mjs";

export type { DcResult, TransientResult };
export interface Job {
  readonly netlist: string;
  /** stop: seconds, or 0 to let the solver choose. Without this, DC. */
  readonly transient?: { readonly stop: number; readonly steady: boolean };
}
export type Result = DcResult | TransientResult;
export const isTransient = (r: Result): r is TransientResult => "times" in r;

export type Request = { id: number; job: Job };
/** milliseconds: time spent solving, without loading or messaging. */
export type Response = { id: number; result: Result; milliseconds: number } | { id: number; error: string };
