// Messages between the page and the solver's Web Worker.
import type { AcResult, DcResult, DcSweepResult, Equations, FourierResult, ImportedModels, Runs, TransientResult } from "./wasm/komvos.mjs";

export type { AcResult, DcResult, DcSweepResult, Equations, FourierResult, ImportedModels, Runs, TransientResult };
export interface Job {
  readonly netlist: string;
  /** stop: seconds, or 0 to let the solver choose. Without this or ac, DC. */
  readonly transient?: { readonly stop: number; readonly steady: boolean };
  /** With a transient: find the harmonics of this many hertz in its waves, instead of the waves. */
  readonly fundamental?: number;
  /** Frequencies in hertz. */
  readonly ac?: { readonly start: number; readonly stop: number };
  /** The netlist has a .dc line, or repeats the analysis with .step or .mc. The answer is then a Family. */
  readonly sweep?: boolean;
}
/** The answers of all runs of a sweep, in order. */
export interface Family {
  readonly runs: Runs;
  readonly results: readonly (DcSweepResult | TransientResult | AcResult)[];
}
export type Result = DcResult | TransientResult | AcResult | FourierResult | Family;
export const isFamily = (r: Result): r is Family => "results" in r;
export const isTransient = (r: Result | DcSweepResult): r is TransientResult => "times" in r;
export const isFourier = (r: Result): r is FourierResult => "fundamental" in r;
export const isAc = (r: Result | DcSweepResult): r is AcResult => "frequencies" in r;

/** explain: return the equations of one run instead, at this time, frequency or value of a DC sweep. */
export interface Place { readonly at: number; readonly run: number }
/** models: the text of a model file to read, instead of a circuit to solve. */
/** One model of a file, to be worked out again. changes: name, value, name, value and so on. */
export interface Again { source: string; original: string; changes: string[] }

export type Request = { id: number } & ({ job: Job; explain?: Place } | { models: string } | { model: Again });
/** done: how many runs of a sweep are solved so far. */
export type Response = { id: number; result: Result | Equations | ImportedModels } | { id: number; error: string } | { id: number; done: number; of: number };

/** To the worker of a live run. A run is started, then asked to go on again and again. */
export type LiveRequest = { id: number } & (
  /** span: the seconds that a screen shows, or 0 to let the solver choose. */
  | { start: { netlist: string; span: number; steady: boolean } }
  | { until: number }
  | { change: string }
  | { span: number }
  | { stop: true });
/** followed: whether the run could go on with the changed circuit, from this time on. */
export type LiveResponse = { id: number } & ({ pieces: TransientResult[]; time: number } | { followed: boolean; time: number } | { error: string });
