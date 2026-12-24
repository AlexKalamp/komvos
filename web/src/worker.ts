// Runs the solver away from the page, so the page stays responsive.
import type { Request, Response } from "./protocol";
import createKomvos from "./wasm/komvos.mjs";

const loading = createKomvos();

self.onmessage = async ({ data }: MessageEvent<Request>) => {
  try {
    const komvos = await loading;
    const { explain, job: { netlist, transient, ac } } = data;
    const solve = () => transient ? komvos.solveTransient(netlist, transient.stop, transient.steady)
      : ac ? komvos.solveAc(netlist, ac.start, ac.stop) : komvos.solveDc(netlist);
    const equations = (at: number) => transient ? komvos.explainTransient(netlist, transient.stop, transient.steady, at)
      : ac ? komvos.explainAc(netlist, at) : komvos.explainDc(netlist);
    const result = explain === undefined ? solve() : equations(explain);
    // Hand the number arrays over instead of copying them.
    const buffers = Object.values(result).filter((v) => v instanceof Float64Array).map((v) => v.buffer as ArrayBuffer);
    self.postMessage({ id: data.id, result } satisfies Response, { transfer: buffers });
  } catch (error) {
    self.postMessage({ id: data.id, error: String(error) } satisfies Response);
  }
};
