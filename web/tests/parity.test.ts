// Runs the same circuits through the native program and the WebAssembly build.
// Both are compiled from the same source, and must agree.
import { keptModel } from "../src/circuit/imported";
import { execFileSync } from "node:child_process";
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { beforeAll, describe, expect, test } from "vitest";
import { EMPTY, type Part, normalise } from "../src/circuit/drawing";
import { EXAMPLES } from "../src/circuit/examples";
import { sweepEnds } from "../src/circuit/file";
import { NAMED_PARTS } from "../src/circuit/named";
import { findNets, toNetlist } from "../src/circuit/netlist";
import { parseValue, valueProblem } from "../src/circuit/value";
import { makeRounds, makeTable } from "../src/equations";
import { type AcResult, type DcSweepResult, type Family, type TransientResult } from "../src/protocol";
import { type SweepSettings, NO_SWEEP, forSweep, planSweep } from "../src/circuit/sweep";
import { Curves, DcCurve, firstVoltages, playFamily, Recording, Sweep } from "../src/ui/results";
import { NO_SPECTRUM, planSpectrum } from "../src/circuit/spectrum";
import { Harmonics, percent } from "../src/ui/harmonics";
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
  logic: NativeLogic;
  unknowns: number;
}
/** 0 or 1 at first, and the times it turns over, for each pin of a chip. */
type NativeLogic = Record<string, { first: number; changes: number[] }>;


/** The solver, with the first run of a sweep unless another is asked for. */
type Komvos = Pick<MainModule, "parseValue" | "solveDc" | "listRuns" | "solveFourier"> & {
  solveDcSweep(netlist: string, run?: number): ReturnType<MainModule["solveDcSweep"]>;
  solveTransient(netlist: string, stop: number, steady: boolean, run?: number): ReturnType<MainModule["solveTransient"]>;
  solveAc(netlist: string, start: number, stop: number, run?: number): ReturnType<MainModule["solveAc"]>;
  explainDc(netlist: string, value?: number, run?: number): ReturnType<MainModule["explainDc"]>;
  explainAc(netlist: string, frequency: number, run?: number): ReturnType<MainModule["explainAc"]>;
  explainTransient(netlist: string, stop: number, steady: boolean, time: number, run?: number): ReturnType<MainModule["explainTransient"]>;
};
let komvos: Komvos;
let m: MainModule;
beforeAll(async () => {
  if (!existsSync(native)) throw new Error("Build the native program first: cmake -S solver -B build && cmake --build build");
  const wasmBinary = readFileSync(new URL("../src/wasm/komvos.wasm", import.meta.url));
  m = await createKomvos({ wasmBinary });
  komvos = {
    parseValue: (text) => m.parseValue(text), solveDc: (n) => m.solveDc(n), solveFourier: (n, stop, steady, f) => m.solveFourier(n, stop, steady, f), listRuns: (n) => m.listRuns(n),
    solveDcSweep: (n, run = 0) => m.solveDcSweep(n, run),
    solveTransient: (n, stop, steady, run = 0) => m.solveTransient(n, stop, steady, run),
    solveAc: (n, start, stop, run = 0) => m.solveAc(n, start, stop, run),
    explainDc: (n, value = 0, run = 0) => m.explainDc(n, value, run),
    explainAc: (n, frequency, run = 0) => m.explainAc(n, frequency, run),
    explainTransient: (n, stop, steady, time, run = 0) => m.explainTransient(n, stop, steady, time, run),
  };
});

/** A validated circuit, with what its .include line brings in put before its end. */
function readCircuit(url: URL): string {
  const text = readFileSync(url, "utf8"), file = /^\.include (.+)$/m.exec(text)?.[1];
  // One of the mistakes on purpose asks for a file that is not there.
  if (!file || !existsSync(new URL(file, url))) return text;
  const { models } = m.readModels(readFileSync(new URL(file, url), "utf8"));
  return text.replace(/^\.include .+$/m, "").replace(/^\.end$/m, () => `${models.map((x) => x.netlist).join("")}.end`);
}

function runNative(netlist: string): NativeResult {
  try {
    return JSON.parse(execFileSync(native, ["--json", "-"], { input: netlist, encoding: "utf8", maxBuffer: 2 ** 28 }));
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
  expectSameLogic(actual.logic, expected.logic, 0);
  return actual.status;
}

/** within: how far apart the times may be, in seconds. */
function expectSameLogic(actual: ReturnType<MainModule["solveDc"]>["logic"], expected: NativeLogic, within: number): void {
  expect(actual.map((t) => t.pin).sort()).toEqual(Object.keys(expected).sort());
  for (const { pin, first, changes } of actual) {
    const want = expected[pin]!;
    expect([first, changes.length], pin).toEqual([want.first === 1, want.changes.length]);
    expect(farthest(changes, want.changes), pin).toBeLessThanOrEqual(within);
  }
}

interface NativeTransient {
  status: string;
  times: number[];
  voltages: Record<string, number[]>;
  currents: Record<string, number[]>;
  logic: NativeLogic;
}

const isSwept = ({ drawing }: (typeof EXAMPLES)[number]): boolean => drawing.analysis.sweep?.on === true;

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
/**
 * Two mains supplies ring each time their diodes switch, which takes some 60,000 steps. The
 * native program differs from itself as much, by 3.4e-4 in 64, when one resistance changes
 * in its 14th digit. So the steps cause it, not the build. Their limit is the error of 5e-4
 * that the steps are chosen for.
 */
const RINGING: Record<string, number> = { "54-mains-supply.cir": 5e-4, "64-mains-regulated-supply.cir": 5e-4 };
/**
 * Three op-amps with a slew rate turn sharply between two points. Where the two programs place those points differs, and so
 * does the straight line between them, by up to 1.5e-3 of the peak. The points of 83 and 87 themselves are right, within 3e-4
 * of a run with steps a hundred times shorter. So these are compared with steps 20 times shorter, under the same limit as the others.
 */
const TURNS_SHARPLY: Record<string, [string, string]> = {
  "83-opamp-overload.cir": [".tran 2u ", ".tran 0.1u "],
  "86-slow-relaxation-oscillator.cir": [".tran 0.2u ", ".tran 0.01u "],
  "87-slow-precision-rectifier.cir": [".tran 0.5u ", ".tran 0.025u "],
};
/** Needs 665,000 steps. The site stops at 200,000, to spare the visitor's memory. */
const TOO_LONG = "60-flyback-converter.cir";
/** Komvos warns: the last digits of 62 are sensitive to rounding, a switch shorts the capacitors of 73 and live 16, and
 *  the Schmitt inverter of 79 begins between its two thresholds. The switching MOSFET of 95 is sensitive to rounding too. */
const WARNS = ["95-imported-mosfet-gate", "62-led-pulses", "73-debounced-switch", "79-slow-ramp", "16-switch-counts"];

describe("validation/transient", () => {
  const url = new URL("validation/transient/", root);
  test.each(readdirSync(url).filter((name) => name.endsWith(".cir")))("%s", (name) => {
    const written = readCircuit(new URL(name, url)), netlist = written.replace(...(TURNS_SHARPLY[name] ?? ["", ""]));
    expect(netlist !== written).toBe(name in TURNS_SHARPLY);
    const actual = komvos.solveTransient(netlist, 0, false);
    if (name === TOO_LONG) return void expect([actual.status, actual.diagnostics[0]!.code]).toEqual(["failed", "too-many-steps"]);
    const expected = runNative(netlist) as unknown as NativeTransient;
    expect(actual.status).toBe(expected.status);
    expect(actual.status).toBe(WARNS.includes(name.slice(0, -4)) ? "warning" : "solved");
    expect([...actual.nodes].sort()).toEqual(Object.keys(expected.voltages).sort());
    // A thousandth of a gate's shortest delay here, 10 ns.
    expectSameLogic(actual.logic, expected.logic, 1e-11);
    const n = actual.times.length;
    const signals: [string, Float64Array, number[]][] = [
      ...actual.nodes.map((name, i) => [name, actual.voltages.subarray(i * n, (i + 1) * n), expected.voltages[name]!] as [string, Float64Array, number[]]),
      ...actual.parts.map((name, i) => [name, actual.currents.subarray(i * n, (i + 1) * n), expected.currents[name]!] as [string, Float64Array, number[]]),
    ];
    // The two use different sin, exp and pow functions, which may differ in the
    // last digit. pow sets the step size, so the times drift apart slightly too.
    if (!/^[dqmx]/im.test(netlist)) {
      // Measured: identical in most circuits, at worst 2e-10 of the peak (10).
      expect(n).toBe(expected.times.length);
      expect(farthest(actual.times, expected.times), "times").toBeLessThanOrEqual(1e-9 * peak(expected.times));
      // Where the times differ in their last digits, a steep sine does too. Then compare at the same times.
      for (const [name, mine, theirs] of signals)
        expect(Math.min(farthest(mine, theirs), gap(actual.times, mine, expected.times, theirs)), name).toBeLessThanOrEqual(1e-9 * peak(theirs));
      return;
    }
    // A curved part or an op-amp's gain enlarges those last digits until the two choose
    // different steps, so compare the waves at the same times instead.
    for (const [signal, mine, theirs] of signals)
      expect(gap(actual.times, mine, expected.times, theirs), signal).toBeLessThanOrEqual((RINGING[name] ?? WAVES) * peak(theirs));
  }, 60_000); // the native program checks its memory use, so the longest runs take seconds
});

describe("validation/ac", () => {
  const url = new URL("validation/ac/", root);
  test.each(readdirSync(url).filter((name) => name.endsWith(".cir")))("%s", (name) => {
    const netlist = readCircuit(new URL(name, url));
    const expected = runNative(netlist) as unknown as { status: string; frequencies: number[]; voltages: Record<string, [number, number][]>; currents: Record<string, [number, number][]> };
    const actual = komvos.solveAc(netlist, 0, 0);
    expect([actual.status, expected.status]).toEqual(["solved", "solved"]);
    const n = 2 * expected.frequencies.length;
    expect(farthest(actual.frequencies, expected.frequencies)).toBeLessThanOrEqual(1e-12 * peak(expected.frequencies));
    for (const [names, values, reference] of [[actual.nodes, actual.voltages, expected.voltages], [actual.parts, actual.currents, expected.currents]] as const) {
      expect([...names].sort()).toEqual(Object.keys(reference).sort());
      // Signals that cancel exactly, such as I(V1) in 15, leave only rounding.
      const rounding = 1e-12 * peak(Object.values(reference).flat(2));
      names.forEach((name, i) => {
        const want = reference[name]!.flat();
        expect(farthest(values.subarray(i * n, (i + 1) * n), want), name).toBeLessThanOrEqual(Math.max(1e-9 * peak(want), rounding));
      });
    }
  });
});

describe("validation/fourier", () => {
  const url = new URL("validation/fourier/", root);
  type Native = { status: string; frequency: number } & Record<"voltages" | "currents", Record<string, { harmonics: [number, number][]; distortion: number | null }>>;
  test.each(readdirSync(url).filter((name) => name.endsWith(".cir")))("%s", (name) => {
    const netlist = readCircuit(new URL(name, url)), expected = runNative(netlist) as unknown as Native;
    const [, stop] = /^\.tran \S+ (\S+)/m.exec(netlist)!;
    const actual = komvos.solveFourier(netlist, parseValue(stop!)!, !/uic/.test(netlist), expected.frequency);
    expect([actual.status, expected.status]).toEqual(["solved", "solved"]);
    let at = 0;
    for (const [names, values, reference] of [[actual.nodes, actual.voltages, expected.voltages], [actual.parts, actual.currents, expected.currents]] as const) {
      expect([...names].sort()).toEqual(Object.keys(reference).sort());
      names.forEach((signal, i) => {
        const { harmonics, distortion } = reference[signal]!, want = harmonics.flat(), size = want.length;
        // Both are allowed to miss by 1e-4 of the largest harmonic. They should agree far better.
        expect(farthest(values.subarray(i * size, (i + 1) * size), want), signal).toBeLessThanOrEqual(Math.max(1e-6 * peak(want), 1e-12));
        const mine = actual.distortions[at++]!;
        if (distortion === null) expect(mine, signal).toBeNaN();
        else expect(Math.abs(mine - distortion), signal).toBeLessThanOrEqual(1e-6 * Math.max(1, distortion));
      });
    }
  }, 20_000);
});

describe("the spectrum view", () => {
  const square = "V1 in 0 PULSE(-1 1 0 1n 1n 499.999u 1m)\nR1 in out 1k\nR2 out 0 1k\n";
  test("the harmonics of a square wave", () => {
    const played = new Harmonics(komvos.solveFourier(square, 0, false, 1e3), square);
    const rows = played.rows("V(out)");
    expect(rows).toHaveLength(21);
    expect([1, 3, 5].map((k) => rows[k]!.size * k * Math.PI)).toEqual([2, 2, 2].map((v) => expect.closeTo(v, 4)));
    expect(rows.filter((r) => r.harmonic % 2 === 0).every((r) => r.size === 0)).toBe(true); // not a trace of rounding
    expect(rows[1]!.degrees).toBeCloseTo(0, 2);
    expect(rows[1]!.hertz).toBe(1000);
    expect(played.distortion("V(out)")).toBe(percent(Math.hypot(...[3, 5, 7, 9, 11, 13, 15, 17, 19].map((k) => 1 / k)))); // 1/k for every odd one, up to the 20th
    expect(played.view.chosen).toEqual(["V(in)", "V(out)"]);
    expect(played.view.describe(3)).toBe("harmonic 3, 3 kHz");
    expect(played.view.reading("V(out)", 1)).toBe("636.6 mV");
    // A difference of voltages, for the panel.
    expect(played.at(3).ac!.across("in", "out").size).toBeCloseTo(2 / Math.PI / 3, 4);
    const lines = played.csv().trimEnd().split("\n");
    expect(lines).toHaveLength(22);
    expect(lines[0]).toBe("harmonic,frequency,V(in),V(in) degrees,V(out),V(out) degrees,I(V1),I(V1) degrees,I(R1),I(R1) degrees,I(R2),I(R2) degrees");
  });
  test("decibels, and gaps where there is nothing", () => {
    const { view } = new Harmonics(komvos.solveFourier(square, 5e-3, false, 1e3), square, true), curve = view.charts[0]!.curves.get("V(in)")!;
    expect(curve[0]).toBeCloseTo(20 * Math.log10(4 / Math.PI), 2);
    expect(curve[1]).toBeNaN();
  });
  test("what is not distorted is not said to be, nor to be perfect", () => {
    const sine = "V1 in 0 SIN(0 1 1k)\nR1 in 0 1k\nV2 a 0 5\nR2 a 0 1k\n", played = new Harmonics(komvos.solveFourier(sine, 5e-3, false, 1e3), sine);
    expect(played.distortion("V(in)")).toMatch(/^under 0\.0000\d%$/);
    expect(played.distortion("V(a)")).toBe("");
    expect(played.rows("V(a)")[0]!.size).toBeCloseTo(5, 9);
  });
  test("percentages show no digit that is not known", () => {
    expect([percent(0.0482831, 1e-7), percent(0.0482831, 1e-4), percent(0.0482831, 0.01), percent(0.05, 0.03), percent(3e-8, 1e-7), percent(NaN, NaN)]).toEqual(["4.828%", "4.8%", "5%", "under 8%", "under 0.00002%", ""]);
  });
  test("the basic frequency comes from the slowest source, unless it is typed", () => {
    const source = (name: string, value: string): Part => ({ kind: name[0] as "V", name, x: 0, y: 0, rot: 0, value });
    const plan = (frequency: string, ...parts: Part[]) => planSpectrum({ ...EMPTY, parts, analysis: { ...EMPTY.analysis, spectrum: { ...NO_SPECTRUM, frequency } } });
    const [slow, fast, still] = [source("V1", "SIN(0 5 50)"), source("I1", "PULSE(0 1m 0 1n 1n 5u 10u) AC 1"), source("V2", "12")];
    expect(plan("", fast, still, slow)).toEqual({ frequency: 50, from: "V1" });
    expect(plan("", fast, still)).toEqual({ frequency: 1e5, from: "I1" });
    expect(plan("2k", fast)).toEqual({ frequency: 2000 });
    expect(plan("", still, source("V3", "SIN(5 0 1k)")).problem).toMatch(/No source here repeats/);
    expect(plan("0", slow).problem).toMatch(/Use a frequency/);
  });
});

test("the site and the solver allow the same op-amps", () => {
  const start = "GAIN=100k LOW=-14 HIGH=14";
  for (const more of ["", "GBW=1meg", "GBW=0", "GBW=-1", "GBW=1meg SR=500k", "SR=500k", "GBW=1meg SR=0", "ROUT=75", "ROUT=0", "ROUT=-1", "ROUT=75 IMAX=25m", "IMAX=25m", "ROUT=0 IMAX=25m", "ROUT=75 IMAX=0", "VOS=-2m", "VOS=x"]) {
    const value = `${start} ${more}`.trim(), solved = komvos.solveDc(`V1 a 0 1\nX1 a b b M\nR1 b 0 1k\n.model M OPAMP(${value})\n`);
    expect(valueProblem("X", value) === undefined, value).toBe(!solved.diagnostics.some((d) => ["syntax", "invalid-value"].includes(d.code)));
  }
});

const LOW_PASS = "V1 in 0 AC 1\nR1 in out 1k\nC1 out 0 100n\n";

test("a sweep read at the corner of a filter, between solved frequencies", () => {
  const sweep = new Sweep(komvos.solveAc(LOW_PASS, 1, 1e6));
  const corner = Math.log10(1 / (2 * Math.PI * 1e3 * 100e-9));
  const { ac } = sweep.at(corner);
  const out = ac!.across("out", "0"), drop = ac!.across("in", "out");
  // Straight lines on the logarithmic axis are allowed to miss by 0.2%.
  expect(Math.abs(out.size / Math.SQRT1_2 - 1)).toBeLessThan(2e-3);
  expect(Math.abs(out.degrees + 45)).toBeLessThan(0.2);
  expect(Math.abs(drop.size / Math.SQRT1_2 - 1)).toBeLessThan(2e-3);
  expect(Math.abs(drop.degrees - 45)).toBeLessThan(0.2);
  expect(sweep.view.reading("V(in)", corner)).toBe("1 V, 0 dB, 0°");
  // Far below the corner the resistor's small voltage is still right: it is the
  // difference of two nearly equal voltages.
  const low = sweep.at(Math.log10(1.5)).ac!.across("in", "out");
  expect(Math.abs(low.size / (2 * Math.PI * 1.5 * 1e3 * 100e-9) - 1)).toBeLessThan(2e-3);
  expect(sweep.csv().split("\n")[0]).toBe("frequency,V(in),V(in) degrees,V(out),V(out) degrees,I(V1),I(V1) degrees,I(R1),I(R1) degrees,I(C1),I(C1) degrees");
});

test("a phase that passes 180 degrees does not jump, and silence is a gap", () => {
  const netlist = readFileSync(new URL("validation/ac/08-butterworth-ladder.cir", root), "utf8");
  const { charts } = new Sweep(komvos.solveAc(netlist, 0, 0)).view;
  const phase = charts[2]!.curves.get("V(out)")!;
  for (let i = 1; i < phase.length; ++i) expect(Math.abs(phase[i]! - phase[i - 1]!)).toBeLessThan(90);
  expect(phase.at(-1)).toBeLessThan(-400);
  const silent = new Sweep(komvos.solveAc("V1 a 0 AC 1\nR1 a 0 1\nV2 b 0 5\nR2 b 0 1\n", 1, 10)).view;
  expect(silent.charts[0]!.curves.get("V(b)")!.every(Number.isNaN)).toBe(true);
  expect(silent.reading("V(b)", 0.5)).toBe("0 V");
  expect(silent.chosen).toEqual(["V(a)"]);
});

test("a potentiometer divides like two resistors", () => {
  const at = (x: number, y: number, kind: Part["kind"], name: string, rot: number, value: string): Part => ({ kind, name, x, y, rot, value });
  const d = normalise({ ...EMPTY, parts: [at(0, 0, "V", "V1", 1, "10"), at(6, 0, "K", "RP1", 1, "R=4k POS=75"), at(0, 2, "G", "G1", 0, "")], wires: [[0, -2, 6, -2], [0, 2, 6, 2]] });
  const result = komvos.solveDc(toNetlist(d));
  expect(result.status).toBe("solved");
  expect(result.voltages[result.nodes.indexOf(findNets(d).at.get("8,0")!)]).toBeCloseTo(7.5, 9);
});

describe("common parts do about what their data sheets say", () => {
  const value = (name: string) => Object.entries(NAMED_PARTS).flatMap(([kind, list]) => list!.map((p) => ({ kind, ...p }))).find((p) => p.name === name)!;
  const volts = (netlist: string, node: string): number => {
    const r = komvos.solveDc(netlist);
    expect(r.status).toBe("solved");
    return r.voltages[r.nodes.indexOf(node)]!;
  };
  // Forward volts at a current. For a Zener diode, the reverse volts at its test current.
  test.each([["1N4148", 10e-3, 0.6, 0.85], ["1N4148", 100e-3, 0.8, 1], ["1N4001", 1, 0.85, 1.1], ["1N5819", 1, 0.38, 0.6], ["Red LED", 20e-3, 1.7, 2], ["Yellow LED", 20e-3, 1.9, 2.2],
    ["Green LED", 20e-3, 2.1, 2.4], ["Blue LED", 20e-3, 2.9, 3.4], ["1N4728A", 76e-3, 3.135, 3.465], ["1N4733A", 49e-3, 4.845, 5.355], ["1N4742A", 21e-3, 11.4, 12.6]] as const)("%s at %d A", (name, amperes, low, high) => {
    const { kind, value: model } = value(name);
    const v = volts(`I1 0 a ${amperes}\n${kind === "Z" ? "D1 0 a X" : "D1 a 0 X"}\nR1 a 0 1g\n.model X D(${model})\n`, "a");
    expect(v).toBeGreaterThan(low);
    expect(v).toBeLessThan(high);
  });
  // Base-emitter volts at a collector current.
  test.each([["2N3904", 10e-3, 0.65, 0.85], ["2N2222A", 150e-3, 0.6, 1.2], ["BC547B", 2e-3, 0.58, 0.7], ["2N3906", 10e-3, 0.65, 0.85], ["BC557B", 2e-3, 0.6, 0.75]] as const)("%s at %d A", (name, amperes, low, high) => {
    const { kind, value: model } = value(name), pnp = kind === "B";
    const gain = Number(/BF=(\d+)/.exec(model)![1]);
    const v = Math.abs(volts(`V1 c 0 ${pnp ? -5 : 5}\nI1 ${pnp ? "b 0" : "0 b"} ${amperes / gain}\nQ1 c b 0 X\n.model X ${pnp ? "PNP" : "NPN"}(${model})\n`, "b"));
    expect(v).toBeGreaterThan(low);
    expect(v).toBeLessThan(high);
  });
  // Typical numbers: gain-bandwidth in Hz, slew rate in V/us, short-circuit current in A, offset in V.
  test.each([["LM741", 1e6, 0.5, 25e-3, 1e-3], ["LM358", 0.7e6, 0.3, 30e-3, 3e-3], ["TL072", 3e6, 13, 40e-3, 3e-3], ["NE5532", 10e6, 9, 38e-3, 0.5e-3]] as const)("%s", (name, bandwidth, slew, short, offset) => {
    const { value: model } = value(name), line = `.model A OPAMP(${model})\n`, middle = name === "LM358" ? 1.5 : 0;
    // A gain of 100 leaves a hundredth of the bandwidth, where it has fallen by 3 dB.
    const ac = komvos.solveAc(`V1 in 0 ${middle / 100} AC 1\nX1 in n out A\nR1 n 0 100\nR2 n out 9.9k\n${line}`, bandwidth / 100, bandwidth / 99), out = 2 * ac.nodes.indexOf("out") * ac.frequencies.length;
    // Its output resistance costs a little.
    expect(Math.abs(Math.hypot(ac.voltages[out]!, ac.voltages[out + 1]!) / (100 / Math.SQRT2) - 1)).toBeLessThan(0.03);
    // A step of 1 V on a follower.
    const time = 1e-6 / slew, step = komvos.solveTransient(`V1 in 0 PULSE(${middle} ${middle + 10 * (middle ? 0.1 : 1)} 0 1p 1p 1 2)\nX1 in out out A\n${line}R1 out 0 100k\n`, 4 * time * (middle ? 0.25 : 1), true);
    const waves = new Recording(step).waves, v = waves.signals.find((s) => s.id === "V(out)")!.values;
    let steepest = 0;
    for (let i = 1; i < v.length; ++i) steepest = Math.max(steepest, (v[i]! - v[i - 1]!) / (waves.times[i]! - waves.times[i - 1]!));
    expect(steepest / 1e6 / slew).toBeGreaterThan(0.9);
    expect(steepest / 1e6 / slew).toBeLessThan(1.05);
    const shorted = komvos.solveDc(`V1 in 0 1\nX1 in 0 out A\nV2 out 0 0\n${line}`);
    expect(Math.abs(shorted.currents[shorted.parts.indexOf("V2")]!)).toBeGreaterThan(name === "LM358" ? 0.3 * short : 0.9 * short);
    expect(volts(`V1 in 0 ${middle}\nX1 in out out A\nR1 out 0 100k\n${line}`, "out") - middle).toBeCloseTo(offset, 4);
  });
  // Resistance when fully on, with 10 V at the gate.
  test.each([["2N7000", 0.2, 0.5, 5], ["IRF540N", 16, 0.02, 0.044], ["BS250", 0.2, 5, 14], ["IRF9540N", 11, 0.05, 0.117]] as const)("%s at %d A", (name, amperes, low, high) => {
    const { kind, value: model } = value(name), p = kind === "P";
    const ohms = Math.abs(volts(`V1 g 0 ${p ? -10 : 10}\nI1 ${p ? "d 0" : "0 d"} ${amperes}\nM1 d g 0 0 X\nR1 d 0 1meg\n.model X ${p ? "PMOS" : "NMOS"}(${model})\n`, "d")) / amperes;
    expect(ohms).toBeGreaterThan(low);
    expect(ohms).toBeLessThan(high);
  });
});

test("the site and the solver allow the same charge", () => {
  const letters = { D: "D1 a 0 X", Q: "Q1 a a 0 X", M: "M1 a a 0 0 X" } as const, types = { D: "D", Q: "NPN", M: "NMOS" } as const;
  const start = { D: "IS=10f N=1", Q: "IS=10f BF=100 BR=1", M: "VTO=2 KP=100m LAMBDA=0" } as const;
  const extras = { D: ["TT", "CJO", "VJ", "M"], Q: ["VAF", "IKF", "TF", "TR", "CJE", "CJC"], M: ["CGS", "CGD"] } as const;
  for (const kind of ["D", "Q", "M"] as const)
    for (const name of extras[kind])
      for (const number of ["0", "0.5", "0.9", "1", "4p", "-1", "-0.1", "1e-400", "x"]) {
        const value = `${start[kind]} ${name}=${number}`;
        const solved = komvos.solveDc(`I1 0 a 1u\nR1 a 0 1k\n${letters[kind]}\n.model X ${types[kind]}(${value})\n`);
        expect(valueProblem(kind, value) === undefined, value).toBe(!solved.diagnostics.some((d) => ["syntax", "invalid-value"].includes(d.code)));
      }
});

test("a gate's current is listed only when it charges", () => {
  const listed = (model: string) => {
    const netlist = `V1 g 0 SIN(0 1 1k) AC 1\nV2 d 0 5\nM1 d g 0 0 X\n.model X NMOS(VTO=2 KP=1m${model})\n`;
    return [new Recording(komvos.solveTransient(netlist, 1e-3, true)).view, new Sweep(komvos.solveAc(netlist, 1, 1e3)).view].map((v) => v.signals.includes("I(M1.g)"));
  };
  expect(listed("")).toEqual([false, false]);
  expect(listed(" CGS=1n")).toEqual([true, true]);
});

test("a latch comes with a warning that it has other states", () => {
  const latch = "V1 vdd 0 5\nM1 q p 0 0 MN\nM2 p q 0 0 MN\nR1 vdd q 10k\nR2 vdd p 10k\n.model MN NMOS(VTO=1 KP=1m)\n";
  const result = komvos.solveDc(latch);
  expect([result.status, ...result.diagnostics.map((d) => d.code)]).toEqual(["warning", "several-states"]);
  expect(Math.abs(result.voltages[result.nodes.indexOf("q")]! - result.voltages[result.nodes.indexOf("p")]!)).toBeGreaterThan(4);
});

test("the plot starts with the input and the op-amp outputs", () => {
  expect(firstVoltages(["V(a)", "V(b)", "V(c)", "V(d)", "V(e)", "V(out)"], "V1 a 0 1\nX1 b c OUT AMP1\n")).toEqual(["V(a)", "V(b)", "V(c)", "V(out)"]);
  expect(firstVoltages(["V(a)", "V(b)"], "V1 a 0 1\n")).toEqual(["V(a)", "V(b)"]);
});

describe("the equations", () => {
  const texts = (table: ReturnType<typeof makeTable>) => table.rows.map((r) => [r.label, ...r.cells.map((c) => c?.text ?? "")]);
  test("of a DC circuit", () => {
    const table = makeTable(komvos.explainDc("V1 a 0 10\nR1 a b 1k\nR2 b 0 3k\n"), "dc");
    expect(table.unknowns).toEqual(["V(a)", "V(b)", "I(V1)"]);
    expect(texts(table)).toEqual([
      ["Current balance at a", "1 mS", "-1 mS", "1", ""],
      ["Current balance at b", "-1 mS", "1.333 mS", "", ""],
      ["Voltage across V1", "1", "", "", "10 V"],
    ]);
    expect(table.answers).toEqual(["10 V", "7.5 V", "-2.5 mA"]);
    expect(table.rows[1]!.cells[1]!.shares).toEqual([{ part: "R1", text: "1 mS", why: "1/R" }, { part: "R2", text: "333.3 µS", why: "1/R" }]);
  });
  test("of an AC circuit", () => {
    const table = makeTable(komvos.explainAc(LOW_PASS, 1591.549430919), "ac");
    expect(texts(table)[1]).toEqual(["Current balance at out", "-1 mS", "(1 + j1) mS", "", ""]);
    expect(table.rows[1]!.cells[1]!.shares[1]).toEqual({ part: "C1", text: "j1 mS", why: "jωC" });
    expect(table.answers[1]).toBe("707.1 mV\nat -45°");
  });
  test("of one step of a transient", () => {
    const e = komvos.explainTransient("V1 a 0 5\nR1 a b 1k\nC1 b 0 1u\n", 5e-3, false, 1e-3);
    expect(e.time).toBeGreaterThanOrEqual(1e-3);
    expect(e.time - e.step).toBeLessThan(1e-3);
    const share = makeTable(e, "transient").rows[1]!.cells[1]!.shares[1]!;
    expect(share.why).toBe("2C/h");
    expect(Math.abs(e.solution[2]! - 5 * (1 - Math.exp(-e.time / 1e-3)))).toBeLessThan(5e-3);
  });
  // Every table must be true: the numbers shown, times the answers, give the known side.
  test.each(EXAMPLES.filter((e) => !e.source.startsWith("errors/") && !isSwept(e)))("of $source add up", ({ source, drawing }) => {
    const { type, stop, from, to } = drawing.analysis;
    const netlist = toNetlist(normalise(drawing));
    const e = type === "dc" ? komvos.explainDc(netlist) : type === "ac" ? komvos.explainAc(netlist, Math.sqrt(sweepEnds(from, to).reduce((a, b) => a * b)))
      : komvos.explainTransient(netlist, parseValue(stop)!, drawing.analysis.start === "steady", parseValue(stop)! / 3);
    expect(e.status).toBe(WARNS.some((name) => source.endsWith(name)) ? "warning" : "solved");
    const n = e.names.length;
    if (!e.readable) return void expect(n).toBeGreaterThan(12);
    const left = new Float64Array(2 * n), size = new Float64Array(n);
    e.entryParts.forEach((_, k) => {
      const row = e.entryRows[k]!, column = e.entryColumns[k]!, a = e.entryValues[2 * k]!, b = e.entryValues[2 * k + 1]!;
      const [x, y] = column === n ? [-1, 0] : [e.solution[2 * column]!, e.solution[2 * column + 1]!];
      left[2 * row]! += a * x - b * y;
      left[2 * row + 1]! += a * y + b * x;
      size[row] = Math.max(size[row]!, Math.hypot(a, b) * Math.hypot(x, y));
    });
    for (let row = 0; row < n; ++row) expect(Math.hypot(left[2 * row]!, left[2 * row + 1]!), e.names[row]).toBeLessThanOrEqual(1e-9 * size[row]!);
  }, 30_000); // the mains supplies take seconds, and longer on a busy computer
  test("and Newton's rounds", () => {
    const e = komvos.explainDc("V1 a 0 5\nR1 a b 1k\nD1 b 0 DX\n.model DX D(IS=10f N=1)\n");
    const { helped, rounds } = makeRounds(e);
    expect(helped).toEqual([]);
    expect(rounds.length).toBeGreaterThan(2);
    expect(rounds[0]!.change).toBe("");
    expect(rounds.at(-1)!.volts).toEqual(["5 V", "692.89 mV"]);
    expect(e.changes.at(-1)).toBeLessThan(1e-6);
  });
  test("of a circuit too large to list", () => {
    const e = komvos.explainDc("V1 n0 0 1\n" + Array.from({ length: 20 }, (_, i) => `R${i} n${i} n${i + 1} 1k`).join("\n") + "\nRL n20 0 1k\n");
    expect([e.status, e.readable, e.names.length, e.entryParts.length]).toEqual(["solved", false, 22, 0]);
  });
});

/** Every run of a netlist, by name of the part changed. */
function solveRuns(netlist: string, type: "dc" | "transient" | "ac") {
  const runs = komvos.listRuns(netlist);
  return { runs, results: Array.from({ length: runs.count }, (_, run) => type === "transient" ? komvos.solveTransient(netlist, 0, false, run)
    : type === "ac" ? komvos.solveAc(netlist, 0, 0, run) : komvos.solveDcSweep(netlist, run)) };
}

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

describe("validation/sweeps", () => {
  const folder = new URL("validation/sweeps/", root);
  test.each(readdirSync(folder).filter((name) => name.endsWith(".cir")))("%s", (name) => {
    // The site always has a range for DC. A single point is compared as the end of one.
    const netlist = readCircuit(new URL(name, folder)).replace(/^\.op$/m, ".dc V1 6 12 6");
    const { runs } = JSON.parse(execFileSync(native, ["--json", "-"], { input: netlist, encoding: "utf8", maxBuffer: 2 ** 28 })) as { runs: Record<string, any>[] };
    const type = /^\.tran/m.test(netlist) ? "transient" : /^\.ac/m.test(netlist) ? "ac" : "dc";
    const mine = solveRuns(netlist, type);
    expect(mine.runs.count).toBe(runs.length);
    mine.results.forEach((r, run) => {
      const want = runs[run]!;
      expect(r.status).toBe(want.status);
      r.nodes.forEach((node, i) => {
        const n = r.voltages.length / r.nodes.length, a = r.voltages.subarray(i * n, (i + 1) * n);
        const b = [want.voltages[node]].flat(3).map((v: number | null) => v ?? NaN) as number[];
        if ("times" in r) expect(gap(r.times, a, want.times, b), node).toBeLessThanOrEqual(WAVES * peak(b));
        else expect(farthest(a, b), node).toBeLessThanOrEqual(1e-10 * peak(b));
      });
    });
  });
});

describe("a sweep on the site", () => {
  const at = (kind: Part["kind"], name: string, x: number, value: string): Part => ({ kind, name, x, y: 0, rot: 1, value });
  const divider = (sweep: Partial<SweepSettings>, r2 = "3k") => normalise({ ...EMPTY, analysis: { ...EMPTY.analysis, sweep: { ...NO_SWEEP, on: true, ...sweep } },
    parts: [at("V", "V1", 0, "10"), at("R", "R1", 6, "1k"), { ...at("R", "R2", 6, r2), y: 4 }, { ...at("G", "G1", 6, ""), y: 6 }], wires: [[0, -2, 6, -2], [0, 2, 0, 6], [0, 6, 6, 6]] });
  const play = (d: ReturnType<typeof divider>, run = 0) => {
    const plan = planSweep(d)!, netlist = toNetlist(forSweep(d, plan), undefined, plan.lines);
    expect(plan.problem).toBeUndefined();
    const { runs, results } = solveRuns(netlist, "dc");
    return playFamily({ runs, results }, plan, netlist, run);
  };
  const out = "V(n2)";

  test("along the value of a source", () => {
    const p = play(divider({ from: "-4", to: "4" }));
    expect(p).toBeInstanceOf(DcCurve);
    expect(p.view.positions.length).toBe(201);
    expect([p.view.reading(out, 2), p.view.reading(out, 0), p.view.reading(out, 2, 1)]).toEqual(["1.5 V", "0 V", "1.5 V (+750 mV)"]);
    expect(p.at(2)!.amperes.get("R1")).toBeCloseTo(0.5e-3, 12);
    expect(p.csv().split("\n").length).toBe(203);
    expect(p.csv().startsWith("V1,V(n1),V(n2),I(V1),I(R1),I(R2),P(R1),P(R2)\n-4,-4,-3,")).toBe(true);
  });
  test("downwards, the axis still rises", () => {
    const up = play(divider({ from: "0", to: "8" })), down = play(divider({ from: "8", to: "0" }));
    expect(down.view.positions[0]).toBe(0);
    expect(farthest(down.view.positions, up.view.positions)).toBeLessThan(1e-12);
    expect(down.view.reading(out, 6)).toBe("4.5 V");
  });
  test("a load takes the most power when it equals its source", () => {
    const { view } = play(divider({ along: "R2", from: "100", to: "4100" }));
    const power = view.charts[2]!.curves.get("P(R2)")!;
    expect(view.positions[power.indexOf(Math.max(...power))]).toBeCloseTo(1000, 6);
    expect(Math.max(...power)).toBeCloseTo(0.025, 12);
  });
  test("one curve for each value", () => {
    const p = play(divider({ curves: "values", of: "R2", values: "3k 1k", show: out }), 1);
    expect(p).toBeInstanceOf(Curves);
    expect((p as Curves).labels).toEqual(["R2 = 1 kΩ", "R2 = 3 kΩ"]);
    expect(p.view.reading(out, 10)).toBe("7.5 V");
    expect(p.view.chosen).toEqual([out]);
    const rows = p.csv().trim().split("\n");
    expect(rows.length).toBe(1 + 2 * 201);
    expect(rows[0]!.startsWith("R2,V1,")).toBe(true);
    expect([rows[1]!.split(",")[0], rows[202]!.split(",")[0]]).toEqual(["1000", "3000"]);
  });
  test("parts within their tolerance", () => {
    const d = divider({ curves: "tolerance", R: "10" }), p = play(d) as Curves;
    const s = p.view.family!.summary(out, 10)!;
    const least = 30 * 0.9 / (3 * 0.9 + 1.1), most = 30 * 1.1 / (3 * 1.1 + 0.9);
    expect(s.low).toBeGreaterThan(least);
    expect(s.high).toBeLessThan(most);
    expect((s.high - s.low) / (most - least)).toBeGreaterThan(0.6);
    expect(Math.abs(s.mean - 7.5)).toBeLessThan(0.1);
    // The same seed gives the same parts, another seed gives others.
    expect(play(d).csv()).toBe(p.csv());
    expect(play(divider({ curves: "tolerance", R: "10", seed: 2 })).csv()).not.toBe(p.csv());
    const rows = p.csv().trim().split("\n").map((r) => r.split(","));
    expect(rows[0]!.slice(0, 4)).toEqual(["run", "R1", "R2", "V1"]);
    expect(rows[1]!.slice(0, 3)).toEqual(["0", "1000", "3000"]);
    // The listed resistors must give the listed voltage.
    const last = rows.at(-1)!.map(Number), [r1, r2, v1] = [last[1]!, last[2]!, last[3]!];
    expect(last[0]).toBe(100);
    expect(last[rows[0]!.indexOf(out)]).toBeCloseTo((v1 * r2) / (r1 + r2), 9);
  });
  test("a point without an answer leaves a gap", () => {
    const d = divider({}), plan = planSweep(d)!, netlist = toNetlist(d, undefined, plan.lines);
    const result = komvos.solveDcSweep(netlist);
    for (const all of [result.voltages, result.currents]) for (let i = 100; i < all.length; i += 201) all[i] = NaN;
    const p = new DcCurve({ ...result, failed: 1, status: "warning" }, plan, netlist);
    expect(p.at(5)).toBeUndefined();
    expect(p.view.reading(out, 5)).toBe("no answer");
    expect(p.view.reading(out, 6)).toBe("4.5 V");
    expect(p.summary).toBe("Solved for 200 values of V1, from 0 V to 10 V.");
    expect(p.csv().split("\n")[101]).toBe("5,,,,,,,");
  });
  test("a run without an answer is left out, and said so", () => {
    const plan = planSweep(divider({ curves: "values", of: "R2" }))!, netlist = toNetlist(divider({}), undefined, plan.lines);
    const { runs, results } = solveRuns(netlist, "dc");
    const bad = { ...results[0]!, status: "failed" as const, diagnostics: [{ severity: "error" as const, code: "x", message: "No.", line: 0, parts: [], nodes: [] }] };
    const some = new Curves({ runs, results: [bad, ...results.slice(1)] } as Family, plan, netlist, 0);
    expect([some.run, some.result.status, some.result.diagnostics[0]!.message]).toEqual([1, "warning", "No. (R2 = 1.5 kΩ)"]);
    expect(some.view.family!.runs.map((r) => r.run)).toEqual([1, 2]);
    expect(new Curves({ runs, results: [bad, bad, bad] } as Family, plan, netlist, 0).result.status).toBe("failed");
  });
  test("a slider from end to end", () => {
    const d = normalise({ ...divider({ along: "RP1" }), parts: [at("V", "V1", 0, "10"), at("K", "RP1", 6, "R=10k POS=100"), { ...at("G", "G1", 6, ""), y: 2 }], wires: [[0, -2, 6, -2], [0, 2, 6, 2]] });
    const p = play(d), wiper = `V(${findNets(d).at.get("8,0")})`;
    const values = p.view.charts[0]!.curves.get(wiper)!;
    p.view.positions.forEach((percent, i) => expect(Math.abs(values[i]! - percent / 10)).toBeLessThan(2e-3));
  });
});

describe.each(["circuits", "errors"])("validation/%s", (folder) => {
  const url = new URL(`validation/${folder}/`, root);
  const files = readdirSync(url).filter((name) => name.endsWith(".cir"));
  test.each(files)("%s", (name) => {
    const status = expectSame(readCircuit(new URL(name, url)));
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

/** The coils of a drawn transformer T1 are L1 and L2 in the validated circuits. */
const named = <T extends { parts: string[] }>(result: T): T => ({ ...result, parts: result.parts.map((p) => p.replace(/^LT1_/, "L").replace("RP1_1", "R5").replace("RP1_2", "R6")) });

/** A line without its step, with every number read. */
const readLine = (line: string): (string | number)[] => line.trim().split(/[\s=]+/).map((word) => (/^[\d.+-]/.test(word) ? parseValue(word) ?? word : word));

test.each(EXAMPLES.filter(isSwept))("the sweep drawn in $source matches the validated one", ({ source, drawing }) => {
  const d = normalise(drawing), plan = planSweep(d)!;
  const reference = readCircuit(new URL(`validation/${source}.cir`, root));
  const line = (name: string) => new RegExp(`^\\.${name} .+$`, "m").exec(reference)?.[0];
  const dc = line("dc"), step = line("step"), mc = line("mc");
  expect(plan.problem).toBeUndefined();
  expect(plan.lines.length).toBe([dc, step, mc].filter((l) => l).length);
  // The site takes 201 points and 100 random circuits. The rest is the same.
  if (dc) expect(readLine(plan.lines[0]!).slice(0, 4)).toEqual(readLine(dc).slice(0, 4));
  if (step) expect(readLine(plan.lines.at(-1)!)).toEqual(readLine(step));
  if (mc) {
    const parts = (l: string) => l.split(" ").slice(3).sort();
    expect(parts(plan.lines[0]!)).toEqual(parts(mc));
  }
  if (drawing.analysis.type === "ac") {
    // An example may show only part of the validated range.
    const [low, high] = sweepEnds(drawing.analysis.from, drawing.analysis.to), [from, to] = line("ac")!.split(" ").slice(3).map((t) => parseValue(t)!);
    expect(low >= from! && high <= to!).toBe(true);
  }
  const lines = reference.split("\n").filter((l) => /^\.(dc|step|mc|tran|ac) /.test(l)).join("\n");
  const { type } = drawing.analysis;
  const mine = solveRuns(toNetlist(forSweep(d, plan)).replace(/\.end$/m, lines), type), theirs = solveRuns(reference, type);
  expect(mine.runs).toEqual(theirs.runs);
  mine.results.forEach((r, run) => {
    const want = theirs.results[run]!;
    expect(r.status).toBe("solved");
    const axis = (x: typeof r): Values => "times" in x ? x.times : "frequencies" in x ? x.frequencies : x.values;
    expect(axis(r)).toEqual(axis(want));
    const n = want.currents.length / want.parts.length;
    expect([...r.parts].sort()).toEqual([...want.parts].sort());
    r.parts.forEach((name, i) => {
      const j = want.parts.indexOf(name), a = r.currents.subarray(i * n, (i + 1) * n), b = want.currents.subarray(j * n, (j + 1) * n);
      expect(farthest(a, b), name).toBeLessThanOrEqual(1e-9 * peak(want.currents));
    });
  });
  // What the example shows first must exist in it.
  const view = (type === "dc" ? new DcCurve(mine.results[0] as DcSweepResult, plan, toNetlist(d)).view
    : type === "ac" ? new Sweep(mine.results[0] as AcResult).view : new Recording(mine.results[0] as TransientResult).view);
  expect(view.signals).toContain(drawing.analysis.sweep!.show);
});

test.each(EXAMPLES.filter((e) => !isSwept(e)))("the drawing of $source matches the validated circuit", ({ source, drawing }) => {
  const netlist = toNetlist(normalise(drawing));
  // What is changed during a run is up to the visitor, so compare the circuit before that.
  const reference = readCircuit(new URL(`validation/${source}.cir`, root)).replace(/^\.change.*\n/gm, "");
  const { type, stop, from, to } = drawing.analysis;
  if (type === "ac") {
    const ac = /^\.ac .+$/m.exec(reference)![0];
    expect(sweepEnds(from, to)).toEqual(ac.split(" ").slice(3).map(parseValue));
    const mine = named(komvos.solveAc(netlist.replace(/\.end$/m, ac), 0, 0)), theirs = komvos.solveAc(reference, 0, 0);
    expect(mine.status).toBe("solved");
    expect(mine.frequencies).toEqual(theirs.frequencies);
    expect([...mine.parts].sort()).toEqual([...theirs.parts].sort());
    const n = 2 * mine.frequencies.length;
    mine.parts.forEach((name, i) => {
      const j = theirs.parts.indexOf(name), want = theirs.currents.subarray(j * n, (j + 1) * n);
      expect(farthest(mine.currents.subarray(i * n, (i + 1) * n), want), name).toBeLessThanOrEqual(1e-9 * peak(want));
    });
    return;
  }
  if (type === "transient") {
    const tran = `.tran ${/^\.tran (.+)$/m.exec(reference)![1]}`;
    expect(parseValue(stop)).toBe(parseValue(tran.split(" ")[2]!));
    // With the same .tran line, the same circuit gives the very same numbers.
    const mine = named(komvos.solveTransient(netlist.replace(/\.end$/m, tran), 0, false)), theirs = komvos.solveTransient(reference, 0, false);
    expect([mine.status, theirs.status]).toEqual(Array(2).fill(WARNS.includes(source.split("/")[1]!) ? "warning" : "solved"));
    const wave = (r: typeof mine, name: string) => {
      const i = r.parts.indexOf(name), n = r.times.length;
      return r.currents.subarray(i * n, (i + 1) * n);
    };
    expect([...mine.parts].sort()).toEqual([...theirs.parts].sort());
    if (drawing.parts.some((p) => p.kind === "T")) {
      // A transformer's coils come in another order here, so sums round differently in the
      // last digit, and the steps drift apart as they do between the two builds.
      for (const name of mine.parts)
        expect(gap(mine.times, wave(mine, name), theirs.times, wave(theirs, name)), name).toBeLessThanOrEqual(WAVES * peak(wave(theirs, name)));
      return;
    }
    expect(mine.times).toEqual(theirs.times);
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

test("the examples with models hold what the importer makes of the files", () => {
  const models = EXAMPLES.flatMap((e) => e.drawing.models ?? []);
  expect(models.map((x) => x.name)).toEqual(["KOP741", "KSW", "KMOV"]);
  const found = ["bipolar-opamp.sub", "behavioural.lib"].flatMap((file) => m.readModels(readFileSync(new URL(`validation/models/${file}`, root), "utf8")).models);
  for (const model of models) expect(keptModel(found.find((x) => x.name === model.name)!)).toEqual(model);
});

test("the browser and the native program find the same in every model file", () => {
  const folder = new URL("validation/models/", root);
  for (const file of readdirSync(folder)) {
    const path = new URL(file, folder);
    const theirs = JSON.parse(execFileSync(native, ["--models", path.pathname, "--json"], { encoding: "utf8" })) as object[];
    expect(m.readModels(readFileSync(path, "utf8")).models.map(({ name, pins, problem, missing, unused, settings, netlist }) => ({ name, pins, problem, missing, unused, settings: Object.fromEntries(settings.map((s) => [s.name, s.value])), netlist })), file).toEqual(theirs);
  }
});

test("the page and the solver read values alike", () => {
  const numbers = ["1", "-2.5", "+3", ".5", "5.", "1e3", "1.5E-3", "", "-", ".", "1e", "1e+", "4k7", "1..2", "0x10", "nan", "inf", "1e999", "1e-999", "2e+3", "200", "0.0012", "1,5", "1e308"];
  const scales = ["", "t", "G", "meg", "MEG", "k", "m", "M", "u", "n", "p", "f", "x", "mil"];
  const units = ["", "ohm", "Ohms", "V", "volts", "a", "A", " ", "s", "F", "h", "Hz", "sec"];
  for (const n of numbers) for (const s of scales) for (const u of units)
    expect(parseValue(n + s + u), `"${n + s + u}"`).toBe(komvos.parseValue(n + s + u));
});
