// Runs the solver away from the page, so the page stays responsive.
import { type Request, type Response, isTransient } from "./protocol";
import createKomvos from "./wasm/komvos.mjs";

const loading = createKomvos();

self.onmessage = async ({ data }: MessageEvent<Request>) => {
  try {
    const komvos = await loading;
    const start = performance.now();
    const { netlist, transient } = data.job;
    const result = transient ? komvos.solveTransient(netlist, transient.stop, transient.steady) : komvos.solveDc(netlist);
    const response: Response = { id: data.id, result, milliseconds: performance.now() - start };
    // Hand the number arrays over instead of copying them.
    const buffers = [result.voltages.buffer, result.currents.buffer];
    if (isTransient(result)) buffers.push(result.times.buffer);
    self.postMessage(response, { transfer: buffers });
  } catch (error) {
    self.postMessage({ id: data.id, error: String(error) } satisfies Response);
  }
};
