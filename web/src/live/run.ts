// A live run as the page sees it: time that passes at a chosen speed, never beyond what is solved.
import type { LiveRequest, LiveResponse, TransientResult } from "../protocol";
import { roundUp } from "./measure";
import { Past } from "./past";

/** What the run is made of at a moment: enough to restart it, or to know a switch in the past. */
export interface Setup {
  readonly netlist: string;
  readonly steady: boolean;
  /** Seconds that a screen shows, or 0 to let the solver choose. */
  readonly span: number;
  /** Values of the parts by name, as the netlist has them. */
  readonly values: ReadonlyMap<string, string>;
}

/** A screen takes about this many seconds of the reader's time, unless they choose. */
const SCREEN_TIME = 5;
/** Look this far ahead, in seconds of the reader's time. Less, and pictures wait for the solver. More, and so
 *  does a change, because what is solved already stays. */
const AHEAD = 0.05;
/** A tab in the background gets no frames. Time does not catch up afterwards. */
const LONGEST_FRAME = 0.1;

export class LiveRun {
  past = new Past();
  /** The moment on show, in seconds of the circuit. */
  now = 0;
  paused = false;
  /** The solver's last word: its status and messages. */
  last: Pick<TransientResult, "status" | "diagnostics"> | undefined;
  /** Something went wrong outside the solver. */
  problem: string | undefined;
  /** Seconds of one screen, ten round squares wide. */
  width = 0;
  /** The same, as the solver would have it. */
  suggested = 0;
  /** Circuit seconds per second, if the reader chose. */
  #chosen: number | undefined;
  #worker: Worker | undefined;
  #id = 0;
  #busy = false;
  #setup: Setup | undefined;
  /** Changed since, and not yet sent. */
  #waiting: Setup | undefined;
  /** Sent, and not yet answered. */
  #sent: Setup | undefined;
  /** Values since the start, by the time they took hold. */
  #values: { from: number; values: ReadonlyMap<string, string> }[] = [];
  /** How fast time really passed lately. */
  #reached = { wall: 0, circuit: 0, share: 1 };

  /** restarted: the circuit changed more than a run can follow. */
  constructor(readonly events: { changed(): void; restarted(): void }) {}

  get running(): boolean { return this.#setup !== undefined; }
  get failed(): boolean { return this.last?.status === "failed" || this.problem !== undefined; }
  /** No more is coming, and all of it has been shown. */
  get over(): boolean { return this.failed && this.now >= this.past.end; }
  get netlist(): string | undefined { return (this.#waiting ?? this.#setup)?.netlist; }

  get speed(): number { return this.#chosen ?? this.automaticSpeed; }
  set speed(speed: number) {
    this.#chosen = speed;
    this.#reached = { wall: 0, circuit: 0, share: 1 };
  }
  get automaticSpeed(): number { return this.width > 0 ? roundUp((0.7 * this.width) / SCREEN_TIME) : 0; }
  /** How much of the chosen speed this device manages, from 0 to 1. */
  get share(): number { return this.#reached.share; }

  start(setup: Setup): void {
    this.#setup = setup;
    this.#waiting = this.#sent = undefined;
    this.past = new Past();
    this.now = 0;
    this.width = this.suggested = 0;
    this.paused = false;
    this.last = this.problem = undefined;
    this.#values = [{ from: 0, values: setup.values }];
    this.#reached = { wall: 0, circuit: 0, share: 1 };
    ++this.#id; // answers to the last run are ignored
    this.#ask({ start: { netlist: setup.netlist, span: setup.span, steady: setup.steady } });
  }

  stop(): void {
    if (!this.#setup) return;
    ++this.#id;
    this.#setup = this.#waiting = undefined;
    this.#chosen = undefined;
    this.#busy = false;
    this.#send({ stop: true });
  }

  /** The circuit as it is now. The run goes on with it if it can, and starts again if not. */
  follow(setup: Setup): void {
    if (!this.#setup || setup.netlist === this.netlist) return;
    // A paused reader looks at the past. A change belongs to now.
    this.paused = false;
    this.#waiting = setup;
    this.#next();
  }

  /** seconds: for one screen, or 0 for the solver's choice. */
  setWidth(seconds: number): void {
    if (!this.#setup || this.width === 0 || seconds === this.width) return;
    this.width = seconds;
    this.#send({ span: seconds });
  }

  pause(paused: boolean): void {
    this.paused = paused;
    this.#reached = { wall: 0, circuit: 0, share: 1 };
  }

  /** Values of the parts at a moment. */
  valuesAt(time: number): ReadonlyMap<string, string> {
    return (this.#values.findLast(({ from }) => from <= time) ?? this.#values[0])?.values ?? new Map();
  }

  /** Lets time pass. wall: seconds since the last frame. */
  frame(wall: number): void {
    if (!this.#setup || this.paused || this.width === 0) return;
    const wanted = Math.min(wall, LONGEST_FRAME) * this.speed, before = this.now;
    this.now = Math.min(this.now + wanted, Math.max(this.now, this.past.end));
    const r = this.#reached;
    r.wall += wanted;
    r.circuit += this.now - before;
    if (r.wall > this.speed && !this.failed) this.#reached = { wall: 0, circuit: 0, share: r.circuit / r.wall };
    this.#next();
  }

  #next(): void {
    if (this.#busy || !this.#setup) return;
    if (this.#waiting && this.width > 0 && !this.failed) {
      this.#sent = this.#waiting;
      return this.#ask({ change: this.#sent.netlist });
    }
    if (this.#waiting && this.failed) return this.#restart();
    const until = this.now + AHEAD * this.speed;
    if (!this.paused && !this.failed && this.width > 0 && this.past.end < until) this.#ask({ until });
  }

  #restart(): void {
    const next = this.#waiting!;
    this.start(next);
    this.events.restarted();
  }

  /** One question at a time. */
  #ask(question: { start: { netlist: string; span: number; steady: boolean } } | { until: number } | { change: string }): void {
    this.#busy = true;
    this.#send(question);
  }

  #send(message: Omit<Extract<LiveRequest, { start: unknown }>, "id"> | { until: number } | { change: string } | { span: number } | { stop: true }): void {
    this.#worker ??= this.#load();
    this.#worker.postMessage({ id: this.#id, ...message } as LiveRequest);
  }

  #load(): Worker {
    const worker = new Worker(new URL("./worker.ts", import.meta.url), { type: "module" });
    worker.onmessage = ({ data }: MessageEvent<LiveResponse>) => { if (data.id === this.#id) this.#hear(data); };
    worker.onerror = (event) => {
      event.preventDefault();
      this.#hear({ id: this.#id, error: event.message || "it could not be loaded" });
    };
    return worker;
  }

  #hear(data: LiveResponse): void {
    this.#busy = false;
    if ("error" in data) {
      // After a crash the WebAssembly module cannot be used again.
      this.#worker?.terminate();
      this.#worker = undefined;
      this.problem = data.error;
    } else if ("pieces" in data) {
      for (const piece of data.pieces) {
        if (piece.status !== "failed" || piece.times.length > 0) this.past.append(piece);
        // A warning stays: the next few steps may be fine, but what it was about still happened.
        const old = this.last?.diagnostics.filter((d) => !piece.diagnostics.some((e) => e.code === d.code)) ?? [];
        const diagnostics = piece.status === "failed" ? piece.diagnostics : [...old, ...piece.diagnostics];
        this.last = { status: piece.status === "failed" ? "failed" : diagnostics.length > 0 ? "warning" : "solved", diagnostics };
      }
      if (this.width === 0 && data.pieces[0]!.stop > 0) {
        // Ten round squares, not narrower than the solver suggests.
        this.width = this.suggested = 10 * roundUp(data.pieces[0]!.stop / 10);
        if (this.width !== data.pieces[0]!.stop) this.#send({ span: this.width });
      }
    } else if (!data.followed) return this.#restart();
    else {
      // Another change may have come while this one was on its way.
      const sent = this.#sent!;
      this.#setup = sent;
      this.#values.push({ from: data.time, values: sent.values });
      if (this.#waiting === sent) this.#waiting = undefined;
      if (this.#values.length > 2 && this.#values[1]!.from <= this.past.start) this.#values.shift();
    }
    this.events.changed();
    this.#next();
  }
}
