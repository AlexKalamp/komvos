// Runs the solver away from the page, so the page stays responsive.
import type { Family, Request, Response } from "./protocol";
import createKomvos from "./wasm/komvos.mjs";

const loading = createKomvos();

self.onmessage = async ({ data }: MessageEvent<Request>) => {
  try {
    const komvos = await loading;
    if ("models" in data) return self.postMessage({ id: data.id, result: komvos.readModels(data.models) } satisfies Response);
    if ("model" in data) return self.postMessage({ id: data.id, result: komvos.readModel(data.model.source, data.model.original, data.model.changes) } satisfies Response);
    const { explain, job: { netlist, transient, fundamental, ac, sweep } } = data;
    const solve = (run: number) => transient ? komvos.solveTransient(netlist, transient.stop, transient.steady, run)
      : ac ? komvos.solveAc(netlist, ac.start, ac.stop, run) : komvos.solveDcSweep(netlist, run);
    const solveAll = (): Family => {
      const runs = komvos.listRuns(netlist), results = [];
      for (let run = 0; run < runs.count; ++run) {
        results.push(solve(run));
        if (runs.count > 1) self.postMessage({ id: data.id, done: run + 1, of: runs.count } satisfies Response);
      }
      return { runs, results };
    };
    const equations = ({ at, run }: NonNullable<typeof explain>) => transient ? komvos.explainTransient(netlist, transient.stop, transient.steady, at, run)
      : ac ? komvos.explainAc(netlist, at, run) : komvos.explainDc(netlist, at, run);
    const result = explain ? equations(explain) : sweep ? solveAll() : transient && fundamental ? komvos.solveFourier(netlist, transient.stop, transient.steady, fundamental) : transient || ac ? solve(0) as Exclude<ReturnType<typeof solve>, { values: unknown }> : komvos.solveDc(netlist);
    // Hand the number arrays over instead of copying them.
    const arrays = "results" in result ? [result.runs, ...result.results] : [result];
    const buffers = arrays.flatMap((part) => Object.values(part)).filter((v) => v instanceof Float64Array).map((v) => v.buffer as ArrayBuffer);
    self.postMessage({ id: data.id, result } satisfies Response, { transfer: buffers });
  } catch (error) {
    self.postMessage({ id: data.id, error: String(error) } satisfies Response);
  }
};
