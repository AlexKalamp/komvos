// The recent past of a live run: everything the solver has sent, until memory runs out. Then the oldest half goes.
import type { TransientResult } from "../protocol";
import { type Numbers, type Waves, type Trace, countUntil, levelAt, range, valueAt } from "../waves";

export class Past {
  #times: Numbers = new Float64Array(1024);
  #signals: { id: string; unit: "V" | "A"; values: Numbers }[] = [];
  /** Pins of chips by name, and when they turned over. */
  #traces = new Map<string, { first: boolean; changes: number[] }>();
  #length = 0;
  #most = 0;
  /** What the solver could be wrong by, from rounding. Less than that counts as zero. */
  #noise = { V: 0, A: 0 };
  /** Lowest and highest voltage so far. Kept when old points go, so that a colour keeps its meaning. */
  low = 0;
  high = 0;

  /** room: how many numbers to keep. Each takes eight bytes. */
  constructor(readonly room = 4_000_000) {}

  append(piece: TransientResult): void {
    const count = piece.times.length;
    if (this.#signals.length === 0) {
      this.#signals = [...piece.nodes.map((name) => ({ id: `V(${name})`, unit: "V" as const, values: new Float64Array(1024) })),
        ...piece.parts.map((name) => ({ id: `I(${name})`, unit: "A" as const, values: new Float64Array(1024) }))];
      this.#most = Math.max(2048, Math.floor(this.room / (this.#signals.length + 1)));
    }
    this.#noise = { V: piece.voltageError, A: piece.currentError };
    if (count === 0) return;
    for (const { pin, first, changes } of piece.logic) {
      const trace = this.#traces.get(pin);
      if (!trace) this.#traces.set(pin, { first, changes: [...changes] });
      else {
        // It can start otherwise only if the circuit was changed.
        if (levelAt(trace, Infinity) !== first) trace.changes.push(piece.times[0]!);
        for (const t of changes) trace.changes.push(t);
      }
    }
    this.#makeRoom(count);
    const [low, high] = range(piece.voltages);
    this.low = Math.min(this.low, low);
    this.high = Math.max(this.high, high);
    this.#times.set(piece.times, this.#length);
    this.#signals.forEach(({ values }, i) => {
      const [all, k] = i < piece.nodes.length ? [piece.voltages, i] : [piece.currents, i - piece.nodes.length];
      values.set(all.subarray(k * count, (k + 1) * count), this.#length);
    });
    this.#length += count;
  }

  #makeRoom(count: number): void {
    const size = this.#times.length;
    if (this.#length + count <= size) return;
    const columns: { values: Numbers }[] = [{ values: this.#times }, ...this.#signals];
    if (size < this.#most) {
      const next = Math.max(2 * size, this.#length + count);
      for (const c of columns) {
        const old = c.values;
        c.values = new Float64Array(next);
        c.values.set(old.subarray(0, this.#length));
      }
    } else {
      const keep = Math.min(this.#length, Math.max(0, size - count), size >> 1);
      for (const c of columns) c.values.copyWithin(0, this.#length - keep, this.#length);
      this.#length = keep;
      const start = this.#times[0]!;
      for (const trace of this.#traces.values()) {
        const gone = countUntil(trace.changes, start);
        trace.first = trace.first !== (gone % 2 === 1);
        trace.changes.splice(0, gone);
      }
    }
    this.#times = columns[0]!.values;
  }

  get times(): Numbers { return this.#times.subarray(0, this.#length); }
  get start(): number { return this.#length > 0 ? this.#times[0]! : 0; }
  get end(): number { return this.#length > 0 ? this.#times[this.#length - 1]! : 0; }
  get length(): number { return this.#length; }

  /** Undefined if there is no such signal. Ground is all zeros. */
  signal(id: string): Numbers | undefined {
    if (id === "V(0)") return new Float64Array(this.#length);
    return this.#signals.find((s) => s.id === id)?.values.subarray(0, this.#length);
  }

  get traces(): ReadonlyMap<string, Trace> { return this.#traces; }

  get waves(): Waves {
    return { times: this.times, signals: this.#signals.map((s) => ({ ...s, values: s.values.subarray(0, this.#length) })) };
  }

  /** Voltages and currents by name, at one moment. */
  at(time: number): { volts: Map<string, number>; amperes: Map<string, number>; logic: Map<string, boolean> } {
    const out = { logic: new Map([...this.#traces].map(([pin, trace]) => [pin, levelAt(trace, time)])), volts: new Map([["0", 0]]), amperes: new Map<string, number>() }, times = this.times;
    if (this.#length > 0)
      for (const { id, unit, values } of this.#signals) {
        const v = valueAt(times, values, time);
        out[unit === "V" ? "volts" : "amperes"].set(id.slice(2, -1), Math.abs(v) <= this.#noise[unit] ? 0 : v);
      }
    return out;
  }
}
