// Keeps a live run away from the page. The page asks for more a little ahead of what it shows.
import type { LiveRequest, LiveResponse, TransientResult } from "../protocol";
import createKomvos from "../wasm/komvos.mjs";

const loading = createKomvos();
type Run = InstanceType<Awaited<typeof loading>["LiveRun"]>;
let run: Run | undefined;

/** Milliseconds before the page hears what there is so far. A change waits no longer than this. */
const BUDGET = 30;
/** Tries at a step between looks at the clock. */
const TRIES = 20;

const post = (message: LiveResponse, transfer: Transferable[] = []): void => self.postMessage(message, { transfer });

function goOn(id: number, until: number): void {
  const pieces: TransientResult[] = [], begun = performance.now();
  do pieces.push(run!.advance(until, TRIES));
  while (pieces.at(-1)!.status !== "failed" && run!.time() < until && performance.now() - begun < BUDGET);
  post({ id, pieces, time: run!.time() }, pieces.flatMap((p) => [p.times, p.voltages, p.currents].map((v) => v.buffer)));
}

self.onmessage = async ({ data }: MessageEvent<LiveRequest>) => {
  try {
    const komvos = await loading;
    if ("start" in data) {
      run?.delete();
      run = new komvos.LiveRun(data.start.netlist, data.start.span, data.start.steady);
      goOn(data.id, 0);
    } else if ("stop" in data) {
      run?.delete();
      run = undefined;
    } else if (!run) return;
    else if ("until" in data) goOn(data.id, data.until);
    else if ("span" in data) run.setSpan(data.span);
    else post({ id: data.id, followed: run.change(data.change), time: run.time() });
  } catch (error) {
    post({ id: data.id, error: String(error) });
  }
};
