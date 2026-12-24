import type { DcResult, Request, Response } from "./protocol";

export type Run = { result: DcResult; milliseconds: number };

export class Cancelled extends Error {}

/** Runs netlists in a Web Worker, one at a time. */
export class Solver {
  #worker = this.#start();
  #nextId = 0;
  #pending: { id: number; resolve: (r: Run) => void; reject: (e: Error) => void } | undefined;

  /** Starting a new run cancels the one in progress. */
  solve(netlist: string): Promise<Run> {
    this.cancel();
    return new Promise((resolve, reject) => {
      const id = this.#nextId++;
      this.#pending = { id, resolve, reject };
      this.#worker.postMessage({ id, netlist } satisfies Request);
    });
  }

  /** The solver cannot be interrupted, so stop its worker and start another. */
  cancel(): void {
    if (this.#pending) this.#restart(new Cancelled("cancelled"));
  }

  #start(): Worker {
    const worker = new Worker(new URL("./worker.ts", import.meta.url), { type: "module" });
    worker.onmessage = ({ data }: MessageEvent<Response>) => {
      if (data.id !== this.#pending?.id) return;
      // After a crash the WebAssembly module cannot be used again.
      if ("error" in data) return this.#restart(new Error(data.error));
      this.#pending.resolve(data);
      this.#pending = undefined;
    };
    worker.onerror = (event) => {
      event.preventDefault();
      if (this.#pending) this.#restart(new Error(event.message || "the solver could not be loaded"));
    };
    return worker;
  }

  #restart(reason: Error): void {
    const pending = this.#pending;
    this.#pending = undefined;
    this.#worker.terminate();
    this.#worker = this.#start();
    pending?.reject(reason);
  }
}
