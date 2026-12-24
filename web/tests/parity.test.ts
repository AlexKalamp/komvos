// Runs the same circuits through the native program and the WebAssembly build.
// Both are compiled from the same source, and must agree.
import { execFileSync } from "node:child_process";
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { beforeAll, describe, expect, test } from "vitest";
import { normalise } from "../src/circuit/drawing";
import { EXAMPLES } from "../src/circuit/examples";
import { toNetlist } from "../src/circuit/netlist";
import { parseValue } from "../src/circuit/value";
import createKomvos, { type MainModule } from "../src/wasm/komvos.mjs";

const root = new URL("../../", import.meta.url);
const native = new URL("build/komvos", root).pathname;

/** Largest difference allowed, relative to the native value. */
const TOLERANCE = 1e-12;

interface NativeResult {
  status: string;
  diagnostics: { code: string; line: number; message: string }[];
  voltages: Record<string, number>;
  currents: Record<string, number>;
  unknowns: number;
}

let komvos: MainModule;
beforeAll(async () => {
  if (!existsSync(native)) throw new Error("Build the native program first: cmake -S solver -B build && cmake --build build");
  const wasmBinary = readFileSync(new URL("../src/wasm/komvos.wasm", import.meta.url));
  komvos = await createKomvos({ wasmBinary });
});

function runNative(netlist: string): NativeResult {
  try {
    return JSON.parse(execFileSync(native, ["--json", "-"], { input: netlist, encoding: "utf8" }));
  } catch (error) {
    // Exit code 1 means the circuit was refused; the result is still printed.
    const failure = error as { status: number; stdout: string };
    if (failure.status !== 1) throw error;
    return JSON.parse(failure.stdout);
  }
}

function expectSame(netlist: string): string {
  const expected = runNative(netlist);
  const actual = komvos.solveDc(netlist);
  expect(actual.status).toBe(expected.status);
  expect(actual.unknowns).toBe(expected.unknowns);
  expect(actual.diagnostics.map(({ code, line, message }) => ({ code, line, message }))).toEqual(expected.diagnostics);
  for (const [names, values, reference] of [
    [actual.nodes, actual.voltages, expected.voltages],
    [actual.parts, actual.currents, expected.currents],
  ] as const) {
    expect([...names].sort()).toEqual(Object.keys(reference).sort());
    names.forEach((name, i) => {
      const want = reference[name]!;
      expect(Math.abs(values[i]! - want), name).toBeLessThanOrEqual(TOLERANCE * Math.abs(want));
    });
  }
  return actual.status;
}

interface NativeTransient {
  status: string;
  times: number[];
  voltages: Record<string, number[]>;
  currents: Record<string, number[]>;
}

type Values = ArrayLike<number>;
const peak = (v: Values): number => Array.from(v).reduce((most, x) => Math.max(most, Math.abs(x)), 0);
const farthest = (a: Values, b: Values): number => peak(Array.from(a, (v, i) => v - b[i]!));
/** The value of a wave at rising times, on straight lines between its points. */
function sample(times: Values, values: Values, at: Values): number[] {
  let i = 1;
  return Array.from(at, (t) => {
    while (i < times.length - 1 && times[i]! < t) ++i;
    const from = times[i - 1]!, to = times[i]!;
    return values[i - 1]! + ((values[i]! - values[i - 1]!) * (t - from)) / (to - from);
  });
}
/** Largest difference between two waves at 5000 evenly spaced times. */
function gap(timesA: Values, a: Values, timesB: Values, b: Values): number {
  const stop = timesB[timesB.length - 1]!;
  const at = Array.from({ length: 5001 }, (_, i) => (stop * i) / 5000);
  return farthest(sample(timesA, a, at), sample(timesB, b, at));
}
/**
 * Allowed for that, relative to the peak. Measured: at worst 3.3e-6 (14). The
 * steps themselves are chosen for an error of about 5e-4.
 */
const WAVES = 1e-4;

describe("validation/transient", () => {
  const url = new URL("validation/transient/", root);
  test.each(readdirSync(url).filter((name) => name.endsWith(".cir")))("%s", (name) => {
    const netlist = readFileSync(new URL(name, url), "utf8");
    const expected = runNative(netlist) as unknown as NativeTransient;
    const actual = komvos.solveTransient(netlist, 0, false);
    expect(actual.status).toBe(expected.status);
    expect(actual.status).toBe("solved");
    expect([...actual.nodes].sort()).toEqual(Object.keys(expected.voltages).sort());
    const n = actual.times.length;
    const signals: [string, Float64Array, number[]][] = [
      ...actual.nodes.map((name, i) => [name, actual.voltages.subarray(i * n, (i + 1) * n), expected.voltages[name]!] as [string, Float64Array, number[]]),
      ...actual.parts.map((name, i) => [name, actual.currents.subarray(i * n, (i + 1) * n), expected.currents[name]!] as [string, Float64Array, number[]]),
    ];
    // The two use different sin, exp and pow functions, which may differ in the
    // last digit. pow sets the step size, so the times drift apart slightly too.
    if (!/^[dq]/im.test(netlist)) {
      // Measured: identical in most circuits, at worst 2e-10 of the peak (10).
      expect(n).toBe(expected.times.length);
      expect(farthest(actual.times, expected.times), "times").toBeLessThanOrEqual(1e-9 * peak(expected.times));
      for (const [name, mine, theirs] of signals) expect(farthest(mine, theirs), name).toBeLessThanOrEqual(1e-9 * peak(theirs));
      return;
    }
    // A diode's exponential enlarges those last digits until the two choose
    // different steps, so compare the waves at the same times instead.
    for (const [name, mine, theirs] of signals)
      expect(gap(actual.times, mine, expected.times, theirs), name).toBeLessThanOrEqual(WAVES * peak(theirs));
  });
});

test("a transient that cannot run says why", () => {
  const r = komvos.solveTransient("V1 a 0 SIN(0 1 1g)\nR1 a 0 1k\n", 1, false);
  expect([r.status, r.diagnostics[0]!.code, r.times.length, r.voltages.length]).toEqual(["failed", "too-many-steps", 0, 0]);
  expect(komvos.solveTransient("V1 a 0 5\nC1 a b\n", 0, false).diagnostics[0]!.code).toBe("syntax");
});

test("with no stop time the solver chooses one", () => {
  const r = komvos.solveTransient("V1 a 0 5\nR1 a b 1k\nC1 b 0 1u\n", 0, false);
  expect(r.stop).toBe(5e-3);
  expect(r.times.at(-1)).toBe(5e-3);
});

describe.each(["circuits", "errors"])("validation/%s", (folder) => {
  const url = new URL(`validation/${folder}/`, root);
  const files = readdirSync(url).filter((name) => name.endsWith(".cir"));
  test.each(files)("%s", (name) => {
    const status = expectSame(readFileSync(new URL(name, url), "utf8"));
    if (folder === "errors") expect(status).toBe("failed");
    else expect(status).not.toBe("failed");
  });
});

test("a circuit big enough to make WebAssembly memory grow", () => {
  const lines = ["V1 n0 0 10"];
  for (let i = 0; i < 1900; ++i) lines.push(`Ra${i} n${i} n${i + 1} ${1 + (i % 7)}k`, `Rb${i} n${i + 1} 0 ${1 + (i % 5)}meg`);
  expect(expectSame(lines.join("\n"))).toBe("solved");
});

test("text that is not a netlist", () => {
  expect(expectSame("καλημέρα\n\"quoted\" \\ text\n")).toBe("failed");
  expect(expectSame("")).toBe("failed");
});

test.each(EXAMPLES)("the drawing of $source matches the validated circuit", ({ source, drawing }) => {
  const netlist = toNetlist(normalise(drawing));
  const reference = readFileSync(new URL(`validation/${source}.cir`, root), "utf8");
  const { type, stop } = drawing.analysis;
  if (type === "transient") {
    const tran = `.tran ${/^\.tran (.+)$/m.exec(reference)![1]}`;
    expect(parseValue(stop)).toBe(parseValue(tran.split(" ")[2]!));
    // With the same .tran line, the same circuit gives the very same numbers.
    const mine = komvos.solveTransient(netlist.replace(".end", tran), 0, false), theirs = komvos.solveTransient(reference, 0, false);
    expect(mine.status).toBe("solved");
    expect(mine.times).toEqual(theirs.times);
    const wave = (r: typeof mine, name: string) => {
      const i = r.parts.indexOf(name), n = r.times.length;
      return r.currents.subarray(i * n, (i + 1) * n);
    };
    expect([...mine.parts].sort()).toEqual([...theirs.parts].sort());
    for (const name of mine.parts) {
      const a = wave(mine, name), b = wave(theirs, name), size = b.reduce((m, v) => Math.max(m, Math.abs(v)), 0);
      expect(a.reduce((m, v, i) => Math.max(m, Math.abs(v - b[i]!)), 0), name).toBeLessThanOrEqual(1e-9 * size);
    }
    return;
  }
  const drawn = komvos.solveDc(netlist);
  const validated = komvos.solveDc(reference);
  expect(drawn.status).toBe(validated.status);
  expect(drawn.diagnostics.map((d) => d.code)).toEqual(validated.diagnostics.map((d) => d.code));
  // Node names differ, so compare currents, which carry the part names.
  const largest = Math.max(...validated.currents.map(Math.abs), 0);
  expect([...drawn.parts].sort()).toEqual([...validated.parts].sort());
  drawn.parts.forEach((name, i) => {
    const want = validated.currents[validated.parts.indexOf(name)]!;
    expect(Math.abs(drawn.currents[i]! - want), name).toBeLessThanOrEqual(1e-12 * largest);
  });
});

test("the page and the solver read values alike", () => {
  const numbers = ["1", "-2.5", "+3", ".5", "5.", "1e3", "1.5E-3", "", "-", ".", "1e", "1e+", "4k7", "1..2", "0x10", "nan", "inf", "1e999", "1e-999", "2e+3", "200", "0.0012", "1,5", "1e308"];
  const scales = ["", "t", "G", "meg", "MEG", "k", "m", "M", "u", "n", "p", "f", "x", "mil"];
  const units = ["", "ohm", "Ohms", "V", "volts", "a", "A", " ", "s", "F", "h", "Hz", "sec"];
  for (const n of numbers) for (const s of scales) for (const u of units)
    expect(parseValue(n + s + u), `"${n + s + u}"`).toBe(komvos.parseValue(n + s + u));
});
