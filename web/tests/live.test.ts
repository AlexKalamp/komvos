import { describe, expect, test } from "vitest";
import type { Drawing, Part } from "../src/circuit/drawing";
import { DC } from "../src/circuit/drawing";
import { addPart, removePart } from "../src/circuit/edit";
import { EXAMPLES } from "../src/circuit/examples";
import { parseFile, serialise } from "../src/circuit/file";
import { drawnPart, drawnParts, findNets, toNetlist } from "../src/circuit/netlist";
import { meterRows, metersOf, readMeter, scopesOf } from "../src/live/bench";
import { NO_INSTRUMENTS, nearestPin, netOf, probesOf, setClip, tidyInstruments } from "../src/live/instruments";
import { crossings, fitScale, measure, roundUp, stepBy, triggered } from "../src/live/measure";
import { Past } from "../src/live/past";
import type { TransientResult } from "../src/protocol";

const wave = (f: (t: number) => number, end: number, count: number) => {
  const times = Float64Array.from({ length: count + 1 }, (_, i) => (i * end) / count);
  return [times, times.map(f)] as const;
};
const sine = (t: number) => 1 + 2 * Math.sin(2 * Math.PI * 50 * t);

describe("measurements", () => {
  test("a sine: frequency, height, average and both kinds of RMS", () => {
    const [t, v] = wave(sine, 0.093, 20_000); // not a whole number of periods
    const m = measure(t, v, 0, 1)!;
    expect(m.frequency).toBeCloseTo(50, 5);
    expect(m.high - m.low).toBeCloseTo(4, 5);
    expect(m.mean).toBeCloseTo(1, 5);
    expect(m.ac).toBeCloseTo(Math.SQRT2, 5);
    expect(m.rms).toBeCloseTo(Math.sqrt(3), 5);
  });

  test("a square wave with uneven steps between the points", () => {
    const t: number[] = [], v: number[] = [];
    for (let k = 0; k < 8; ++k) {
      t.push(k, k + 1e-9, k + 0.25, k + 0.25 + 1e-9);
      v.push(0, 4, 4, 0);
    }
    const m = measure(Float64Array.from(t), Float64Array.from(v), 0, 7.9)!;
    expect(m.frequency).toBeCloseTo(1, 6);
    expect(m.mean).toBeCloseTo(1, 6);
    expect(m.rms).toBeCloseTo(2, 6);
  });

  test("a straight line between two points is averaged exactly", () => {
    const m = measure(Float64Array.of(0, 1), Float64Array.of(0, 3), 0, 1)!;
    expect([m.mean, m.rms]).toEqual([1.5, Math.sqrt(3)]);
  });

  test("no frequency for what does not repeat evenly, or is flat", () => {
    const [t, chirp] = wave((x) => Math.sin(40 * x * x), 3, 5000);
    expect(measure(t, chirp, 0, 3)!.frequency).toBeUndefined();
    const flat = measure(t, chirp.map(() => 5), 0, 3)!;
    expect([flat.low, flat.high, flat.frequency]).toEqual([5, 5, undefined]);
    expect(flat.mean).toBeCloseTo(5, 10);
    expect(flat.ac).toBeLessThan(1e-11);
    expect(measure(t, chirp.map((_, i) => 5 + 1e-13 * (i % 2)), 0, 3)!.frequency).toBeUndefined();
    expect(measure(t, chirp, 4, 5)).toBeUndefined();
  });

  test("a ripple around the level counts once", () => {
    const [t, v] = wave((x) => Math.sin(2 * Math.PI * x) + 0.05 * Math.sin(2 * Math.PI * 90 * x), 3.4, 20_000);
    expect(crossings(t, v, 0, true, 0.2, 0, 4).length).toBe(3);
    expect(crossings(t, v, 0, false, 0.2, 0, 4).length).toBe(3);
  });
});

test("the trigger puts the same part of a wave at the same place", () => {
  const [t, v] = wave(sine, 1, 100_000);
  for (const now of [0.5, 0.5073, 0.5211, 0.6999]) {
    const start = triggered(t, v, { rising: true, level: undefined }, now, 0.04)!;
    expect(start + 0.04).toBeLessThanOrEqual(now + 1e-9);
    expect(now - start - 0.04).toBeLessThanOrEqual(0.02);
    expect(((start + 0.004) * 50) % 1 < 1e-4 || ((start + 0.004) * 50) % 1 > 1 - 1e-4).toBe(true);
  }
  expect(triggered(t, v, { rising: true, level: 9 }, 0.5, 0.04)).toBeUndefined();
  expect(triggered(t, v, { rising: true, level: undefined }, 0.01, 0.04)).toBeUndefined();
});

test("a scale holds all of a wave, and does not jump while it still fits", () => {
  expect([0.013, 1, 1.01, 4.9e-6, 0.05, 700].map(roundUp)).toEqual([0.02, 1, 2, 5e-6, 0.05, 1000]);
  for (const [low, high] of [[0, 5], [-3, 3], [-12, 0], [2, 9], [-0.001, 0.02], [-15, 14]] as const) {
    const s = fitScale(low, high, undefined);
    expect(high / s.per + s.zero).toBeLessThanOrEqual(4);
    expect(low / s.per + s.zero).toBeGreaterThanOrEqual(-4);
    expect(fitScale(low * 0.8, high * 0.8, s)).toBe(s);
  }
  expect(fitScale(0, 0, undefined)).toEqual({ zero: 0, per: 1 });
});

const piece = (from: number, count: number): TransientResult => ({
  status: "solved", diagnostics: [], stop: 1, nodes: ["n1"], parts: ["R1"], logic: [], voltageError: 1e-9, currentError: 1e-12,
  times: Float64Array.from({ length: count }, (_, i) => from + i), voltages: Float64Array.from({ length: count }, (_, i) => 2 * (from + i)),
  currents: Float64Array.from({ length: count }, (_, i) => -(from + i)),
} as unknown as TransientResult);

test("the past grows, then forgets its oldest half, and never mixes up its columns", () => {
  const past = new Past(9000); // 3000 for each of three columns
  for (let k = 0; k < 100; ++k) past.append(piece(100 * k, 100));
  expect(past.end).toBe(9999);
  expect(past.start).toBeGreaterThan(9999 - 6000);
  expect(past.length).toBeGreaterThan(1000);
  expect(past.length).toBeLessThanOrEqual(6000);
  const t = past.times, v = past.signal("V(n1)")!, i = past.signal("I(R1)")!;
  t.forEach((time, k) => {
    if (k > 0) expect(time - t[k - 1]!).toBe(1);
    expect([v[k], i[k]]).toEqual([2 * time, -time]);
  });
  expect(past.at(9000.5).volts.get("n1")).toBe(18001);
  expect(past.signal("V(n7)")).toBeUndefined();
  past.append(piece(0, 0)); // nothing new
  expect(past.end).toBe(9999);
});

describe("probes", () => {
  const part = (kind: Part["kind"], name: string, x: number, y: number, value = ""): Part => ({ kind, name, x, y, rot: 1, value });
  // V1 on the left, R1 and C1 on the right in series.
  const d: Drawing = { title: "", analysis: DC, parts: [part("V", "V1", 0, 0, "SIN(0 1 1k)"), part("R", "R1", 6, 0, "1k"), part("C", "C1", 6, 4, "1u"), part("G", "G1", 0, 6)],
    wires: [[0, -2, 6, -2], [0, 2, 0, 6], [0, 6, 6, 6]] };
  const nets = findNets(d);

  test("the site picks the source and what comes out", () => {
    expect(probesOf(d, nets)).toEqual([{ part: "V1", pin: 0 }, { part: "C1", pin: 0 }, undefined, undefined]);
  });

  test.each(EXAMPLES)("in $source they look at different wires, not at ground", ({ drawing }) => {
    const all = findNets(drawing), seen = probesOf(drawing, all).filter((c) => c).map((clip) => netOf(drawing, all, clip));
    expect(seen.length).toBeGreaterThan(0);
    expect(new Set(seen).size).toBe(seen.length);
    expect(seen).not.toContain("0");
    expect(seen).not.toContain(undefined);
  });

  test("clipping one keeps the others, and a part that goes takes its clip along", () => {
    const next = setClip(d, "probe-2", { part: "R1", pin: 1 }, nets);
    expect(next.instruments!.probes).toEqual([{ part: "V1", pin: 0 }, { part: "C1", pin: 0 }, { part: "R1", pin: 1 }, undefined]);
    const meter = setClip(setClip(next, "red", { part: "C1", pin: 0 }, nets), "clamp", { part: "R1", pin: 0 }, nets).instruments!;
    expect([meter.red, meter.clamp]).toEqual([{ part: "C1", pin: 0 }, "R1"]);
    const left = tidyInstruments(meter, d.parts.filter((p) => p.name !== "C1" && p.name !== "R1"));
    expect(left).toEqual({ ...NO_INSTRUMENTS, probes: [{ part: "V1", pin: 0 }, undefined, undefined, undefined] });
    expect(setClip({ ...d, instruments: meter }, "red", undefined, nets).instruments).not.toHaveProperty("red");
  });

  test("a click on a wire finds the nearest pin of that wire", () => {
    const top = nets.at.get("0,-2");
    expect(nearestPin(d, (_, p) => nets.at.get(p.join()) === top, [5, -2])).toEqual({ part: "R1", pin: 0 });
    expect(nearestPin(d, () => false, [5, -2])).toBeUndefined();
  });
});

describe("instruments on the drawing", () => {
  const part = (kind: Part["kind"], name: string, x: number, y: number, rot = 1, value = ""): Part => ({ kind, name, x, y, rot, value });
  const divider: Drawing = { title: "", analysis: DC, parts: [part("V", "V1", 0, 4, 1, "10"), part("R", "R1", 6, 2, 1, "1k"), part("R", "R2", 6, 6, 1, "3k"), part("G", "G1", 6, 8)],
    wires: [[0, 2, 0, 0], [0, 0, 6, 0], [0, 6, 0, 8], [0, 8, 6, 8]] };

  test("a voltmeter and an oscilloscope change nothing for the solver, wherever they stand in the list", () => {
    const meter = part("U", "VM1", 6, 6), scope = part("O", "SC1", 8, 5, 0); // the first across R2, the second with two inputs somewhere
    expect(toNetlist({ ...divider, parts: [meter, ...divider.parts, scope] })).toBe(toNetlist(divider));
    // Dropped onto a wire it does not cut it.
    expect(toNetlist(addPart(divider, part("U", "VM1", 3, 0, 0)))).toBe(toNetlist(divider));
  });

  test("an ammeter goes into the wire, as a source of 0 V", () => {
    const d = addPart(divider, part("A", "AM1", 3, 0, 0));
    expect(toNetlist(d)).toContain("VAM1 n1 n2 0\n");
    expect(toNetlist(d)).toContain("R1 n2 n3 1k");
    expect(drawnPart("VAM1")).toBe("AM1");
    expect(drawnParts("loop of VAM1 and V1")).toBe("loop of AM1 and V1");
    expect(metersOf(d, findNets(d))[0]).toMatchObject({ name: "AM1", unit: "A", signals: ["I(VAM1)"] });
  });

  test("clips and settings survive a file, and bad ones are refused", () => {
    const d: Drawing = { ...divider, instruments: { ...NO_INSTRUMENTS, probes: [undefined, { part: "R2", pin: 0 }, undefined, undefined], red: { part: "R1", pin: 1 }, clamp: "R1", seconds: "0.002", trigger: "falling", source: 1, level: "2.5" } };
    expect(parseFile(serialise(d)).instruments).toEqual(d.instruments);
    expect(serialise(divider)).not.toContain("instruments");
    expect(parseFile(serialise(divider))).not.toHaveProperty("instruments");
    expect(parseFile(serialise(removePart(d, "R1"))).instruments).not.toHaveProperty("clamp");
    const broken = (instruments: unknown) => () => parseFile(JSON.stringify({ ...JSON.parse(serialise(divider)), instruments }));
    for (const bad of [7, [], { seconds: "-1" }, { seconds: 5 }, { volts: ["1"] }, { trigger: "often" }, { source: 4 }, { level: "x" }, { probes: [] }, { red: ["R1"] }, { clamp: 3 }])
      expect(broken(bad), JSON.stringify(bad)).toThrow("bad instrument settings");
    // A clip on a part or pin that is not there is left out.
    expect(broken({ red: ["R9", 0], black: ["R1", 5], clamp: "R9" })().instruments).toEqual(NO_INSTRUMENTS);
    const twice = { ...divider, parts: [...divider.parts, part("A", "AM1", 9, 9), part("V", "VAM1", 9, 19, 1, "1")] };
    expect(() => parseFile(serialise(twice))).toThrow("Two parts are called VAM1");
  });

  test("the meters read what a multimeter would", () => {
    const d: Drawing = { ...divider, parts: [...divider.parts, part("U", "VM1", 20, 6), part("O", "SC1", 30, 5, 0)], instruments: { ...NO_INSTRUMENTS, red: { part: "V1", pin: 0 }, black: { part: "R2", pin: 0 } } };
    const nets = findNets(d), [clip, loose] = metersOf(d, nets), past = new Past();
    const [times, sine] = wave((t) => 3 + 2 * Math.sin(2 * Math.PI * 50 * t), 0.1, 10_000);
    const voltages = new Float64Array(2 * times.length);
    voltages.set(sine);
    voltages.fill(1, times.length);
    past.append({ ...piece(0, 0), nodes: ["n1", "n2"], parts: [], times, voltages, currents: new Float64Array() });
    expect(clip).toMatchObject({ name: "Voltmeter", what: "n1 to n2" });
    expect(meterRows(readMeter(clip!, past, 0.013, 0.1), "V")).toEqual([["DC", "2 V"], ["AC", "1.414 V"]]);
    expect(loose!.what).toBe("loose to loose");
    expect(meterRows(readMeter(loose!, past, 0, 0.1), "V")[0]![1]).toMatch("loose lead");
    // An oscilloscope with nothing on it, beside the probes that the site chose.
    expect(scopesOf(d, nets)[0]).toEqual({ name: "SC1", nets: [undefined, undefined, undefined, undefined] });
  });
});

test("speeds and scales step through 1, 2 and 5", () => {
  expect([-3, -2, -1, 0, 1, 2, 3].map((k) => stepBy(0.02, k))).toEqual([0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2]);
  expect([stepBy(5e-6, 1), stepBy(1, -1), stepBy(1e-9, 27)]).toEqual([1e-5, 0.5, 1]);
});
