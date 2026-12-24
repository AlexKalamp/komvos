// Messages between the page and the solver's Web Worker.
import type { DcResult } from "./wasm/komvos.mjs";

export type { DcResult };
export type Request = { id: number; netlist: string };
/** milliseconds: time spent solving, without loading or messaging. */
export type Response = { id: number; result: DcResult; milliseconds: number } | { id: number; error: string };
