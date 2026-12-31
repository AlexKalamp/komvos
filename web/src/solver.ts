import type { Again, Equations, ImportedModels, Job, Place, Request, Response, Result } from "./protocol";

export class Cancelled extends Error {}

/** Runs circuits in a Web Worker, one at a time. */
export class Solver {
  #worker = this.#start();
  #nextId = 0;
  #pending: { id: number; resolve: (r: Result | Equations | ImportedModels) => void; reject: (e: Error) => void } | undefined;

  /** progress: called after each run of a sweep. */
  constructor(readonly progress: (done: number, of: number) => void = () => {}) {}

  /** Starting a new run cancels the one in progress. */
  solve(job: Job): Promise<Result> {
    return this.#run({ job }) as Promise<Result>;
  }

  /** The equations behind the answer, at one place of it. */
  explain(job: Job, at: Place): Promise<Equations> {
    return this.#run({ job, explain: at }) as Promise<Equations>;
  }

  /** What is in a manufacturer's model file. */
  readModels(text: string): Promise<ImportedModels> {
    return this.#run({ models: text }) as Promise<ImportedModels>;
  }

  /** One of them with other settings. */
  readModel(model: Again): Promise<ImportedModels> {
    return this.#run({ model }) as Promise<ImportedModels>;
  }

  #run(request: { job: Job; explain?: Place } | { models: string } | { model: Again }): Promise<Result | Equations | ImportedModels> {
    this.cancel();
    return new Promise((resolve, reject) => {
      const id = this.#nextId++;
      this.#pending = { id, resolve, reject };
      this.#worker.postMessage({ id, ...request } satisfies Request);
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
      if ("done" in data) return this.progress(data.done, data.of);
      // After a crash the WebAssembly module cannot be used again.
      if ("error" in data) return this.#restart(new Error(data.error));
      this.#pending.resolve(data.result);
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
