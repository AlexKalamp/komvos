// Runs the solver away from the page, so the page stays responsive.
import type { Request, Response } from "./protocol";
import createKomvos from "./wasm/komvos.mjs";

const loading = createKomvos();

self.onmessage = async ({ data }: MessageEvent<Request>) => {
  try {
    const komvos = await loading;
    const start = performance.now();
    const result = komvos.solveDc(data.netlist);
    const response: Response = { id: data.id, result, milliseconds: performance.now() - start };
    // Hand the number arrays over instead of copying them.
    self.postMessage(response, { transfer: [result.voltages.buffer, result.currents.buffer] });
  } catch (error) {
    self.postMessage({ id: data.id, error: String(error) } satisfies Response);
  }
};
