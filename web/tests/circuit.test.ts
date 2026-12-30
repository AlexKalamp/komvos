import { describe, expect, test } from "vitest";
import { type Drawing, type Part, type Point, type Wire, EMPTY, key, normalise, pins } from "../src/circuit/drawing";
import { DEFAULTS, addPart, isFree, nextName, removePart, removeWires, replacePart, wireRun } from "../src/circuit/edit";
import { EXAMPLES } from "../src/circuit/examples";
import { NO_SWEEP, type SweepSettings, planSweep } from "../src/circuit/sweep";
import { BadFile, fromLink, parseFile, serialise, sweepEnds, sweepProblem, toLink } from "../src/circuit/file";
import { History } from "../src/circuit/history";
import { drawnPart, drawnParts, findNets, toNetlist } from "../src/circuit/netlist";
import { NAMED_PARTS, ledColour, namedPart } from "../src/circuit/named";
import { coils, halves, isClosed, joinSpec, parseValue, reshape, splitSpec, storesCharge, tidyValue, valueProblem } from "../src/circuit/value";
import { Readings, flowWords, mosfetState, opampState, transistorState } from "../src/ui/results";

const R = (name: string, x: number, y: number, rot = 0): Part => ({ kind: "R", name, x, y, rot, value: "1k" });
const drawing = (parts: Part[], wires: Wire[] = []): Drawing => normalise({ ...EMPTY, parts, wires });
const net = (d: Drawing, x: number, y: number) => findNets(d).at.get(`${x},${y}`);
const DIVIDER = EXAMPLES[0]!.drawing;

describe("connections", () => {
  test("a wire end on another wire connects", () => {
    const d = drawing([R("R1", 2, 0), R("R2", 6, 5, 1)], [[4, 0, 10, 0], [6, 0, 6, 3]]);
    expect(net(d, 6, 3)).toBe(net(d, 4, 0));
  });
  test("wires that only cross do not connect", () => {
    const d = drawing([R("R1", 2, 0), R("R2", 6, 5, 1)], [[4, 0, 10, 0], [6, -3, 6, 3]]);
    expect(net(d, 6, 3)).not.toBe(net(d, 4, 0));
  });
  test("a pin on the middle of a wire connects", () => {
    const d = drawing([R("R1", 2, 0), R("R2", 6, 2, 1)], [[4, 0, 10, 0]]);
    expect(net(d, 6, 0)).toBe(net(d, 4, 0));
  });
  test("touching pins connect without a wire", () => {
    const d = drawing([R("R1", 2, 0), R("R2", 6, 0)]);
    expect(toNetlist(d)).toBe("R1 n1 n2 1k\nR2 n2 n3 1k\n.end\n");
  });
  test("overlapping and split wires get one standard form", () => {
    expect(drawing([], [[0, 0, 5, 0], [3, 0, 9, 0], [9, 0, 7, 0], [2, 2, 2, 2]]).wires).toEqual([[0, 0, 9, 0]]);
  });
});

test("the first pin is the source's + end, at the top by default", () => {
  expect(pins({ ...R("V1", 0, 0, 1), kind: "V" })).toEqual([[0, -2], [0, 2]]);
});

describe("editing", () => {
  const names = (d: Drawing) => toNetlist(d);
  test.each(EXAMPLES)("moving a part of $source keeps its connections", ({ drawing: raw, source }) => {
    const d = normalise(raw);
    // Far enough out to be clear of everything else.
    for (const part of d.parts)
      for (const [dx, dy] of [[0, -31], [-67, 0], [41, 33]] as const)
        expect(names(replacePart(d, { ...part, x: part.x + dx, y: part.y + dy })), `${source} ${part.name}`).toBe(names(d));
  });
  test.each(EXAMPLES)("every small move or turn in $source keeps its connections", ({ drawing: raw, source }) => {
    const d = normalise(raw);
    const nets = findNets(d);
    const netsUnder = ([x, y]: Point) => [
      nets.at.get(key([x, y])),
      ...d.wires.filter(([x1, y1, x2, y2]) => (x === x1 && x === x2 && (y - y1) * (y - y2) <= 0) || (y === y1 && y === y2 && (x - x1) * (x - x2) <= 0))
        .map(([x1, y1]) => nets.at.get(key([x1, y1]))),
    ].filter((name) => name !== undefined);
    for (const part of d.parts) {
      const own = pins(part).map((p) => nets.at.get(key(p)));
      for (let dx = -3; dx <= 3; ++dx)
        for (let dy = -3; dy <= 3; ++dy) {
          const moved = { ...part, x: part.x + dx, y: part.y + dy };
          // A pin put exactly on a wire or pin of another net joins it. That is right too.
          if (pins(moved).some((p, i) => netsUnder(p).some((name) => name !== own[i]))) continue;
          expect(names(replacePart(d, moved)), `${source} ${part.name} ${dx},${dy}`).toBe(names(d));
        }
      const otherPins = d.parts.filter((p) => p !== part).flatMap(pins).join(" ").split(" ");
      for (const rot of [0, 1, 2, 3]) {
        // Turned upside down, a pin can land on a neighbour's pin. Touching
        // pins connect, so that change is right.
        const swapped = rot === (part.rot + 2) % 4 && part.kind !== "G";
        if (swapped && pins(part).some((p) => otherPins.includes(p.join()))) continue;
        expect(names(replacePart(d, { ...part, rot })), `${source} ${part.name} turned to ${rot}`).toBe(names(d));
      }
    }
  });
  test("turning a wired part keeps its connections", () => {
    const d = normalise(EXAMPLES[1]!.drawing);
    const r5 = d.parts.find((p) => p.name === "R5")!;
    for (const rot of [1, 2, 3]) expect(names(replacePart(d, { ...r5, rot })), `rot ${rot}`).toBe(names(d));
  });
  test("moving there and back leaves no stray connections", () => {
    const d = normalise(DIVIDER);
    const r1 = d.parts[1]!;
    const back = replacePart(replacePart(d, { ...r1, x: r1.x + 5 }), r1);
    expect(names(back)).toBe(names(d));
  });
  test("a part dropped on a wire goes into it", () => {
    const d = addPart(drawing([R("R1", 2, 0), R("R2", 22, 0)], [[4, 0, 20, 0]]), R("R3", 12, 0));
    expect(names(d)).toBe("R1 n1 n2 1k\nR2 n3 n4 1k\nR3 n2 n3 1k\n.end\n");
  });
  test("names use the first free number", () => {
    expect(nextName(drawing([R("R1", 0, 0), R("R3", 9, 9)]), "R")).toBe("R2");
  });
  test("a part cannot hide another", () => {
    const d = drawing([R("R1", 0, 0)]);
    expect(isFree(d, R("R2", 0, 0, 1))).toBe(false);
    expect(isFree(d, R("R2", 1, 0))).toBe(true);
  });
  test("a wire is selected up to the next junction or pin", () => {
    const d = drawing([R("R1", 2, 0)], [[4, 0, 8, 0], [8, 0, 8, 5], [8, 5, 12, 5], [12, 5, 12, 9], [12, 5, 15, 5]]);
    const run = wireRun(d, d.wires.findIndex((w) => w.join() === "8,0,8,5"));
    expect(run.map((i) => d.wires[i]!.join()).sort()).toEqual(["4,0,8,0", "8,0,8,5", "8,5,12,5"]);
    expect(removeWires(d, run).wires).toHaveLength(2);
  });
  test("removing a part leaves its wires", () => {
    const d = normalise(DIVIDER);
    expect(removePart(d, "R1").wires).toHaveLength(d.wires.length);
  });
  test("undo and redo; typing in one box is one step", () => {
    const h = new History(EMPTY);
    h.push(DIVIDER);
    h.push({ ...DIVIDER, title: "a" }, "title");
    h.push({ ...DIVIDER, title: "ab" }, "title");
    h.undo();
    expect(h.present).toBe(DIVIDER);
    h.redo();
    expect(h.present.title).toBe("ab");
    h.undo();
    h.undo();
    expect(h.present).toBe(EMPTY);
    expect(h.canUndo).toBe(false);
  });
});

describe("saving", () => {
  test.each(EXAMPLES)("$source survives a file and a link", async ({ drawing: raw }) => {
    const d = normalise(raw);
    expect(parseFile(serialise(d))).toEqual(d);
    const code = await toLink(d);
    expect(code).toMatch(/^[\w-]+$/);
    expect(await fromLink(code)).toEqual(d);
  });
  const change = (edit: (data: any) => void) => {
    const data = JSON.parse(serialise(DIVIDER));
    edit(data);
    return JSON.stringify(data);
  };
  test.each([
    ["not JSON", "hello"],
    ["null", "null"],
    ["another format", "{}"],
    ["a newer version", change((d) => (d.version = 2))],
    ["an unknown part", change((d) => (d.parts[0][0] = "X"))],
    ["a duplicate name", change((d) => (d.parts[1][1] = "R2"))],
    ["a netlist hidden in a name", change((d) => (d.parts[1][1] = "R1 0 0 1\nR9"))],
    ["a netlist hidden in a value", change((d) => (d.parts[1][5] = "1k\nR9 0 0 1"))],
    ["a zero resistance", change((d) => (d.parts[1][5] = "0"))],
    ["a fractional position", change((d) => (d.parts[1][2] = 0.5))],
    ["a huge position", change((d) => (d.parts[1][2] = 1e9))],
    ["a slanted wire", change((d) => (d.wires[0] = [0, 0, 1, 1]))],
    ["a netlist hidden in a source", change((d) => (d.parts[0][5] = "SIN(0 1 1k)\nR9 0 0 1"))],
    ["a netlist hidden inside brackets", change((d) => (d.parts[0][5] = "SIN(0 1 1k\nR9)"))],
    ["a source with a missing number", change((d) => (d.parts[0][5] = "PULSE(0 5 0 1u 1u 1m)"))],
    ["a sine on a resistor", change((d) => (d.parts[1][5] = "SIN(0 1 1k)"))],
    ["a bad stop time", change((d) => (d.analysis = ["transient", "-1", "zero"]))],
    ["a netlist hidden in the stop time", change((d) => (d.analysis = ["transient", "1\nR9 0 0 1", "zero"]))],
    ["a bad frequency", change((d) => (d.analysis = ["ac", "", "zero", "0", "1k"]))],
    ["a netlist hidden in a frequency", change((d) => (d.analysis = ["ac", "", "zero", "1", "1k\nR9 0 0 1"]))],
    ["a netlist hidden after an AC amplitude", change((d) => (d.parts[0][5] = "5 AC 1\nR9 0 0 1"))],
    ["a netlist hidden before an AC amplitude", change((d) => (d.parts[0][5] = "5\nR9 0 0 1 AC 1"))],
    ["an AC amplitude on a resistor", change((d) => (d.parts[1][5] = "1k AC 1"))],
    ["a bad start", change((d) => (d.analysis = ["transient", "1m", "x"]))],
    ["too many parts", change((d) => (d.parts = Array(1001).fill(d.parts[0])))],
  ])("refuses %s", (_, text) => {
    expect(() => parseFile(text)).toThrow(BadFile);
  });
  test("refuses damaged links and links that unpack to something huge", async () => {
    const code = await toLink(DIVIDER);
    await expect(fromLink(code.slice(0, -9))).rejects.toThrow(BadFile);
    await expect(fromLink("%%%")).rejects.toThrow(BadFile);
    const bomb = await toLink({ ...EMPTY, title: "a".repeat(5_000_000) });
    expect(bomb.length).toBeLessThan(20_000);
    await expect(fromLink(bomb)).rejects.toThrow(BadFile);
  });
});

describe("sweeps", () => {
  const at = (kind: Part["kind"], name: string, value: string): Part => ({ kind, name, x: 0, y: 0, rot: 0, value });
  const plan = (parts: Part[], sweep: Partial<SweepSettings> = {}, type: "dc" | "transient" | "ac" = "dc") =>
    planSweep({ ...EMPTY, parts, analysis: { ...EMPTY.analysis, type, sweep: { ...NO_SWEEP, on: true, ...sweep } } })!;
  const V = at("V", "V1", "12"), R = at("R", "R1", "1k"), C = at("C", "C1", "1u"), K = at("K", "RP1", "R=10k POS=25");

  test("nothing without the button", () => {
    expect(planSweep(DIVIDER)).toBeUndefined();
    expect(plan([V, R], { on: false })).toBeUndefined();
  });
  test("useful choices before any are made", () => {
    expect(plan([R, V]).lines).toEqual([".dc V1 0 12 0.06"]);
    expect(plan([at("V", "V1", "SIN(1 2 1k)")]).lines).toEqual([".dc V1 -1 3 0.02"]);
    expect(plan([K]).lines).toEqual([".dc POT(RP1_1,RP1_2) 0 100 0.5"]);
    expect(plan([V, R, C], {}, "transient").lines).toEqual([".step C1 list 5e-7 0.000001 0.000002"]);
    expect(plan([V, R], { curves: "values" }).lines[1]).toBe(".step R1 list 500 1000 2000");
    expect(plan([V, R, C], { curves: "tolerance" }, "ac").lines).toEqual([".mc 100 1 R1=5 C1=10"]);
  });
  test("a part that is gone gives way to another", () => {
    expect(plan([V, R], { along: "V9" }).along!.part.name).toBe("V1");
    // The limits were for the part that is gone.
    expect(plan([V, R], { along: "R9", from: "100", to: "200" }).lines).toEqual([".dc V1 0 12 0.06"]);
    expect(plan([V, R], { curves: "values", of: "C9", values: "1u" }).lines[1]).toBe(".step R1 list 500 1000 2000");
    // One part cannot be both along the axis and the reason for the curves.
    expect(plan([V, R], { along: "R1", curves: "values", of: "R1" }).of!.part.name).toBe("V1");
    expect(plan([V, R, at("R", "R2", "1k")], { along: "R1", curves: "tolerance" }).lines[1]).toBe(".mc 100 1 R2=5");
  });
  test.each([
    ["no part to sweep", [C], {}, /Add a source/],
    ["a bad end", [V], { from: "x" }, /Use numbers/],
    ["equal ends", [V], { from: "3", to: "3000m" }, /must differ/],
    ["a resistance of zero", [V, R], { along: "R1", from: "0" }, /above zero/],
    ["a slider past its end", [K], { to: "120" }, /0 to 100/],
    ["too many values", [V, R], { curves: "values", values: "1 2 3 4 5 6 7 8 9" }, /Up to 8/],
    ["a bad value", [V, R], { curves: "values", values: "1k 2x\n.end" }, /Use numbers/],
    ["nothing else to change", [V], { curves: "values" }, /no other part/],
    ["a bad tolerance", [V, R], { curves: "tolerance", R: "100" }, /below 100/],
    ["no tolerance", [V, R], { curves: "tolerance", R: "0" }, /has a tolerance/],
  ] as [string, Part[], Partial<SweepSettings>, RegExp][])("%s is explained, and never reaches the solver", (_, parts, sweep, words) => {
    const { lines, problem } = plan(parts, sweep);
    expect(problem).toMatch(words);
    expect(lines).toEqual([]);
  });
  test("files keep the settings, and refuse bad ones", () => {
    const d = { ...DIVIDER, analysis: { ...DIVIDER.analysis, sweep: { ...NO_SWEEP, on: true, along: "R1", seed: 7 } } };
    expect(parseFile(serialise(d))).toEqual(normalise(d));
    expect(JSON.parse(serialise(d)).sweep).toEqual({ on: true, along: "R1", seed: 7 });
    expect(serialise(DIVIDER)).not.toContain("sweep");
    const file = (sweep: unknown) => JSON.stringify({ ...JSON.parse(serialise(DIVIDER)), sweep });
    for (const bad of [null, 5, [], { on: "yes" }, { curves: "x" }, { seed: 1.5 }, { seed: -1 }, { values: "1".repeat(201) }])
      expect(() => parseFile(file(bad)), JSON.stringify(bad)).toThrow(BadFile);
    // Something from a later version is left out.
    expect(parseFile(file({ on: true, colour: "red" })).analysis.sweep).toEqual({ ...NO_SWEEP, on: true });
  });
});

test("pasted units are tidied", () => {
  expect(tidyValue(" 4.7 kΩ ")).toBe("4.7kohm");
  expect(parseValue(tidyValue("10 µA"))).toBeCloseTo(1e-5, 15);
});
test("unusable values are explained", () => {
  expect(valueProblem("R", "4k7")).toMatch(/such as/);
  expect(valueProblem("R", "0")).toMatch(/greater than zero/);
  expect(valueProblem("V", "0")).toBeUndefined();
});

test("values made of several numbers", () => {
  for (const [kind, text] of [["C", "1u"], ["C", "1u IC=-2"], ["L", "1m IC=20m"], ["V", "SIN(1 2 1k)"], ["I", "PULSE(0 5 0 1u 1u 1m 3m)"], ["V", "5"]] as const) {
    expect(valueProblem(kind, text), text).toBeUndefined();
    expect(joinSpec(kind, splitSpec(kind, text)!)).toBe(text);
  }
  expect(valueProblem("C", "0")).toBe("Capacitance must be greater than zero.");
  expect(valueProblem("C", "1u IC=x")).toMatch(/such as/);
  expect(valueProblem("C", "1u 5")).toMatch(/not complete/);
  expect(valueProblem("V", "SIN(0 1 0)")).toBe("Frequency must be greater than zero.");
  expect(valueProblem("V", "PULSE(0 5 -1 1u 1u 1m 3m)")).toBe("Delay cannot be negative.");
  expect(valueProblem("V", "PULSE(0 5 0 1u 1u 1m 1m)")).toMatch(/repeat no sooner/);
  expect(valueProblem("C", tidyValue("10 µF"))).toBeUndefined();
});
test("changing the shape of a source keeps its size", () => {
  expect(reshape("V", "12", "sin")).toBe("SIN(0 12 1k)");
  expect(reshape("V", "SIN(1 2 1k)", "pulse")).toBe("PULSE(0 2 0 1u 1u 500u 1m)");
  expect(reshape("I", "PULSE(0 5m 0 1u 1u 1m 3m)", "dc")).toBe("5m");
});

describe("diodes and transistors", () => {
  const DIODE = "IS=10f N=1", NPN = "IS=10f BF=100 BR=1";
  const Q = (name: string, rot = 0, value = NPN): Part => ({ kind: "Q", name, x: 0, y: 0, rot, value });

  test("pins are in SPICE order: anode, cathode and collector, base, emitter", () => {
    expect(pins({ kind: "D", name: "D1", x: 0, y: 0, rot: 0, value: DIODE })).toEqual([[-2, 0], [2, 0]]);
    expect(pins(Q("Q1"))).toEqual([[0, -2], [-2, 0], [0, 2]]);
    expect(pins(Q("Q1", 1)).map((p) => p.map((v) => v + 0))).toEqual([[2, 0], [0, -2], [-2, 0]]);
  });
  test("parts with the same numbers share a model line", () => {
    const d = drawing([Q("Q1"), { ...Q("Q2"), x: 9 }, { ...Q("Q3", 0, "IS=10f BF=50 BR=1"), x: 18 },
      { kind: "D", name: "D1", x: 27, y: 0, rot: 0, value: DIODE }]);
    expect(toNetlist(d)).toBe("Q1 n1 n2 n3 NPN1\nQ2 n4 n5 n6 NPN1\nQ3 n7 n8 n9 NPN2\nD1 n10 n11 DIODE3\n" +
      `.model NPN1 NPN(${NPN})\n.model NPN2 NPN(IS=10f BF=50 BR=1)\n.model DIODE3 D(${DIODE})\n.end\n`);
  });
  test("their numbers are read, written and checked", () => {
    expect(splitSpec("Q", NPN)!.texts).toEqual(["10f", "100", "1", "", "", "", "", "", ""]);
    expect(joinSpec("Q", splitSpec("Q", NPN)!)).toBe(NPN);
    expect(joinSpec("D", { shape: "dc", texts: ["1n", "2"] })).toBe("IS=1n N=2");
    expect(valueProblem("D", DIODE)).toBeUndefined();
    for (const bad of ["", "10f", "IS=10f", "IS=0 N=1", "N=1 IS=10f", "IS=10f N=-1", "IS=10f N=1 EG=1", "IS=10f N=1\n.end"])
      expect(valueProblem("D", bad), bad).toBeDefined();
  });
  test("they survive a file and a link", async () => {
    const d = drawing([Q("Q1", 3), { kind: "D", name: "D1", x: 9, y: 0, rot: 2, value: DIODE }]);
    expect(parseFile(serialise(d))).toEqual(d);
    expect(await fromLink(await toLink(d))).toEqual(d);
  });
});

test("a transistor's readings and state", () => {
  const d = drawing([{ kind: "Q", name: "Q1", x: 0, y: 0, rot: 0, value: "IS=10f BF=100 BR=1" }]);
  const read = (collector: number, base: number, vce = 4.9, vbe = 0.65) => new Readings({
    volts: new Map([["n1", 0.1 + vce], ["n2", 0.1 + vbe], ["n3", 0.1]]), low: 0, high: 5,
    amperes: new Map([["Q1.c", collector], ["Q1.b", base], ["Q1.e", -collector - base]]),
  }, findNets(d)).part(d.parts[0]!)!;
  const r = read(1e-3, 1e-5);
  expect([r.volts, r.amperes, r.base!.amperes]).toEqual([4.9, 1e-3, 1e-5]);
  expect(r.base!.volts).toBeCloseTo(0.65, 12);
  expect(r.flow.map((v) => v + 0)).toEqual([0, 1]); // collector at the top, emitter at the bottom
  const state = (r: ReturnType<typeof read>) => transistorState("Q", r, [10e-15, 100, 1]);
  expect(state(r)).toBe("active (amplifying)");
  expect(state(read(1e-3, 1e-4, 0.05))).toBe("saturated (fully on)");
  expect(state(read(1e-12, 1e-12, 5, 0.2))).toBe("off");
  expect(state(read(-1e-3, 2e-3, -0.5, 0.1))).toBe("conducting backwards");
  // While its charge moves, its currents alone would mislead.
  expect(state(read(5e-3, -1e-3, 0.08, 0.7))).toBe("saturated (fully on)"); // being emptied
  expect(state(read(-1e-5, 1e-3, 5, 0.1))).toBe("off"); // being filled
});

describe("charge", () => {
  const OLD = { D: "IS=10f N=1", Q: "IS=10f BF=100 BR=1", M: "VTO=2 KP=100m LAMBDA=0", P: "VTO=-2 KP=100m LAMBDA=0" } as const;
  const kinds = ["D", "Q", "M", "P"] as const;
  test("drawings from before it load unchanged and store none", async () => {
    for (const kind of kinds) {
      const part: Part = { kind, name: kind === "P" ? "M1" : `${kind}1`, x: 0, y: 0, rot: 0, value: OLD[kind] };
      expect(valueProblem(kind, part.value)).toBeUndefined();
      expect(joinSpec(kind, splitSpec(kind, part.value)!)).toBe(part.value);
      expect(storesCharge(kind, part.value)).toBe(false);
      expect(parseFile(serialise(drawing([part])))).toEqual(drawing([part]));
      expect(await fromLink(await toLink(drawing([part])))).toEqual(drawing([part]));
    }
  });
  test("new parts store some, and otherwise keep the same numbers", () => {
    for (const kind of kinds) {
      const { value } = DEFAULTS[kind];
      expect(valueProblem(kind, value)).toBeUndefined();
      expect(joinSpec(kind, splitSpec(kind, value)!)).toBe(value);
      expect(storesCharge(kind, value)).toBe(true);
      expect(value.startsWith(`${OLD[kind]} `)).toBe(true);
    }
  });
  test("each number may be left out", () => {
    expect(splitSpec("D", "IS=10f N=1 CJO=4p M=0.4")!.texts).toEqual(["10f", "1", "", "", "", "4p", "", "0.4"]);
    expect(joinSpec("D", { shape: "dc", texts: ["10f", "1", "", "", "", "4p", "", "0.4"] })).toBe("IS=10f N=1 CJO=4p M=0.4");
    expect(storesCharge("D", "IS=10f N=1 TT=0 VJ=1 M=0.4")).toBe(false);
    for (const bad of ["IS=10f N=1 CJO=4p TT=1n", "IS=10f N=1 TT=1n TT=1n", "IS=10f N=1 TT", "IS=10f N=1 TT=1=2"])
      expect(valueProblem("D", bad), bad).toBeDefined();
  });
  test("bad numbers are explained", () => {
    expect(valueProblem("D", "IS=10f N=1 TT=-1n")).toBe("Storage time cannot be negative.");
    expect(valueProblem("D", "IS=10f N=1 CJO=1p VJ=0")).toBe("Junction potential must be greater than zero.");
    expect(valueProblem("D", "IS=10f N=1 CJO=1p M=1")).toBe("Grading must be from 0 to 0.9.");
    expect(valueProblem("M", "VTO=2 KP=1 LAMBDA=0 CGS=-1p")).toBe("Gate-source capacitance cannot be negative.");
  });
});

describe("MOSFETs", () => {
  const N = "VTO=2 KP=100m LAMBDA=0", P = "VTO=-2 KP=100m LAMBDA=0";
  const M = (kind: "M" | "P", name = "M1", rot = 0): Part => ({ kind, name, x: 0, y: 0, rot, value: kind === "M" ? N : P });
  const at = (part: Part) => pins(part).map((p) => p.map((v) => v + 0));

  test("pins are drain, gate and source, and a PMOS has its source at the top", () => {
    expect(at(M("M"))).toEqual([[0, -2], [-2, 0], [0, 2]]);
    expect(at(M("P"))).toEqual([[0, 2], [-2, 0], [0, -2]]);
    expect(at(M("P", "M1", 3))).toEqual([[2, 0], [0, 2], [-2, 0]]);
  });
  test("both kinds are numbered together, as in SPICE", () => {
    expect(nextName(drawing([M("M")]), "P")).toBe("M2");
    expect(nextName(drawing([M("P")]), "M")).toBe("M2");
  });
  test("the netlist joins the body to the source, and a file and a link keep the kind", async () => {
    const d = drawing([M("M"), { ...M("P", "M2"), x: 9 }]);
    expect(toNetlist(d)).toBe("M1 n1 n2 n3 n3 NMOS1\nM2 n4 n5 n6 n6 PMOS2\n" + `.model NMOS1 NMOS(${N})\n.model PMOS2 PMOS(${P})\n.end\n`);
    expect(parseFile(serialise(d))).toEqual(d);
    expect(await fromLink(await toLink(d))).toEqual(d);
  });
  test("a name must have the letter of its kind", () => {
    const named = (kind: "M" | "P", name: string) => () => parseFile(serialise(drawing([M(kind, name)])));
    expect(named("P", "P1")).toThrow("bad name");
    expect(named("M", "R1")).toThrow("bad name");
  });
  test("bad numbers are explained", () => {
    expect(valueProblem("M", N)).toBeUndefined();
    expect(valueProblem("M", "VTO=-2 KP=1m LAMBDA=0.01")).toBeUndefined(); // conducts at 0 V
    expect(valueProblem("P", "VTO=-2 KP=0 LAMBDA=0")).toBe("Strength (KP) must be greater than zero.");
    expect(valueProblem("P", "VTO=-2 KP=1 LAMBDA=-1")).toBe("Channel-length modulation cannot be negative.");
  });
  test("readings and states", () => {
    const read = (kind: "M" | "P", drain: number, gate: number, amperes: number) => {
      const d = drawing([M(kind)]);
      const nets = findNets(d), volts = new Map([["n1", drain], ["n2", gate], ["n3", 0]]);
      return new Readings({ volts, low: 0, high: 5, amperes: new Map([["M1.d", amperes], ["M1.g", 0], ["M1.s", -amperes]]) }, nets).part(d.parts[0]!)!;
    };
    const r = read("M", 5, 3, 0.05);
    expect([r.volts, r.gate, r.amperes]).toEqual([5, 3, 0.05]);
    expect(r.flow.map((v) => v + 0)).toEqual([0, 1]);
    expect(mosfetState("M", r, 2)).toBe("saturation region (amplifying)");
    expect(mosfetState("M", read("M", 5, 2, 0), 2)).toBe("off");
    expect(mosfetState("M", read("M", 0.1, 5, 0.03), 2)).toBe("linear region (like a resistor)");
    expect(mosfetState("M", read("M", -1, 5, -0.3), 2)).toBe("conducting backwards");
    // A PMOS carries current from the source at the top down to the drain.
    const p = read("P", -5, -3, -0.05);
    expect(p.flow.map((v) => v + 0)).toEqual([0, 1]);
    expect(mosfetState("P", p, -2)).toBe("saturation region (amplifying)");
    expect(mosfetState("P", read("P", -5, -1, 0), -2)).toBe("off");
    expect(mosfetState("P", read("P", -0.1, -5, -0.03), -2)).toBe("linear region (like a resistor)");
    expect(mosfetState("P", read("P", 1, -5, 0.3), -2)).toBe("conducting backwards");
  });
});

describe("op-amps", () => {
  const IDEAL = "GAIN=1meg LOW=-15 HIGH=15";
  const X = (rot = 0, value = IDEAL): Part => ({ kind: "X", name: "X1", x: 0, y: 0, rot, value });
  const at = (part: Part) => pins(part).map((p) => p.map((v) => v + 0));

  test("pins are the + input, the - input and the output, and turn with the part", () => {
    expect(at(X())).toEqual([[-2, 1], [-2, -1], [2, 0]]);
    expect(at(X(1))).toEqual([[-1, -2], [1, -2], [0, 2]]);
    expect(at(X(2))).toEqual([[2, -1], [2, 1], [-2, 0]]);
    expect(at(X(3))).toEqual([[1, 2], [-1, 2], [0, -2]]);
  });
  test("the netlist, a file and a link keep its numbers", async () => {
    const d = drawing([X(), { ...X(1, "GAIN=200k LOW=0 HIGH=5"), name: "X2", x: 9 }]);
    expect(toNetlist(d)).toBe("X1 n1 n2 n3 AMP1\nX2 n4 n5 n6 AMP2\n" +
      `.model AMP1 OPAMP(${IDEAL})\n.model AMP2 OPAMP(GAIN=200k LOW=0 HIGH=5)\n.end\n`);
    expect(parseFile(serialise(d))).toEqual(d);
    expect(await fromLink(await toLink(d))).toEqual(d);
  });
  test("bad numbers are explained", () => {
    expect(valueProblem("X", IDEAL)).toBeUndefined();
    expect(valueProblem("X", "GAIN=0 LOW=-15 HIGH=15")).toBe("Gain must be greater than zero.");
    expect(valueProblem("X", "GAIN=1k LOW=5 HIGH=5")).toBe("The lowest output must be below the highest.");
    expect(valueProblem("X", "GAIN=1k LOW=5")).toMatch(/not complete/);
    expect(valueProblem("X", `${IDEAL} SR=1meg`)).toMatch(/slew rate needs a gain-bandwidth/);
    expect(valueProblem("X", `${IDEAL} IMAX=20m`)).toMatch(/needs an output resistance/);
    expect(valueProblem("X", `${IDEAL} GBW=1meg SR=500k ROUT=75 IMAX=25m VOS=-1m`)).toBeUndefined();
  });
  test("a slew rate may be typed as data sheets give it", () => {
    expect(["0.5V/us", "13 V/µs", "500k"].map(tidyValue)).toEqual(["0.5meg", "13meg", "500k"]);
  });
  test("a real one keeps its name with other output limits, and is at its limit behind its output resistance", () => {
    const real = NAMED_PARTS.X![0]!.value;
    expect(namedPart("X", real.replace("HIGH=14", "HIGH=11"))!.name).toBe("LM741");
    expect(namedPart("X", real.replace("SR=500k", "SR=400k"))).toBeUndefined();
    expect(namedPart("X", IDEAL)).toBeUndefined();
    const reading = (volts: number, amperes: number) => ({ volts, amperes, between: 0, flow: [0, 0] as const });
    expect(opampState(reading(13.2, -10e-3), real)).toBe("at its highest output");
    expect(opampState(reading(2, -24.8e-3), real)).toBe("at its largest current");
    expect(opampState(reading(2, -10e-3), real)).toBe("amplifying");
  });
  test("readings say what the output does", () => {
    const d = drawing([X()]);
    const read = (out: number, amperes: number) => new Readings({
      volts: new Map([["n1", 1], ["n2", 0.25], ["n3", out]]), low: -15, high: 15, amperes: new Map([["X1", amperes]]),
    }, findNets(d)).part(d.parts[0]!)!;
    const r = read(5, -2e-3); // the solver counts current into the output
    expect([r.volts, r.between]).toEqual([5, 0.75]);
    expect(r.flow.map((v) => v + 0)).toEqual([1, 0]);
    expect(flowWords(d.parts[0]!, r)).toBe("out of the output");
    expect(opampState(r, IDEAL)).toBe("amplifying");
    expect(opampState(read(15, 0), IDEAL)).toBe("at its highest output");
    expect(opampState(read(-15, 0), IDEAL)).toBe("at its lowest output");
  });
});

describe("AC", () => {
  test("a source's amplitude and phase stay through every change", () => {
    for (const text of ["5 AC 1", "0 AC 1 -30", "SIN(0 1 1k) AC 2", "PULSE(0 5 0 1u 1u 1m 3m) AC 1 90"]) {
      expect(valueProblem("V", text), text).toBeUndefined();
      expect(joinSpec("V", splitSpec("V", text)!)).toBe(text);
    }
    expect(reshape("V", "5 AC 1 30", "sin")).toBe("SIN(0 5 1k) AC 1 30");
    expect(reshape("V", "SIN(0 5 1k) AC 1 30", "dc")).toBe("5 AC 1 30");
    expect(joinSpec("V", { shape: "dc", texts: ["5", "", "30"] })).toBe("5 AC 0 30");
    expect(valueProblem("V", "5 AC x")).toMatch(/such as/);
    expect(tidyValue("30°")).toBe("30");
  });
  test("old files open, and only a changed sweep makes files longer", () => {
    const at = (analysis: unknown) => parseFile(JSON.stringify({ ...JSON.parse(serialise(DIVIDER)), analysis })).analysis;
    expect(at(["transient", "1m", "zero"])).toEqual({ type: "transient", stop: "1m", start: "zero", from: "", to: "" });
    expect(at(["ac", "", "zero", "10", "1k"])).toEqual({ type: "ac", stop: "", start: "zero", from: "10", to: "1k" });
    expect(JSON.parse(serialise({ ...DIVIDER, analysis: at(["ac", "", "zero"]) })).analysis).toEqual(["ac", "", "zero"]);
  });
  test("either end of a sweep may come first", () => {
    expect(sweepEnds("1meg", "10")).toEqual([10, 1e6]);
    expect(sweepEnds("", "")).toEqual([1, 1e6]);
    expect([sweepProblem("", ""), sweepProblem("1k", "10")]).toEqual([undefined, undefined]);
    expect(sweepProblem("1k", "1000")).toMatch(/differ/);
    expect(sweepProblem("-1", "")).toMatch(/greater/);
  });
});

describe("the parts pack", () => {
  const make = (kind: Part["kind"], name: string, value: string = DEFAULTS[kind].value, rot = 0): Part => ({ kind, name, x: 0, y: 0, rot, value });
  const at = (part: Part) => pins(part).map((p) => p.map((v) => v + 0));
  const lines = (part: Part) => toNetlist(drawing([part])).split("\n").slice(0, -2);

  test("pins: a PNP has its emitter at the top, a slider points up, a transformer has four", () => {
    expect(at(make("B", "Q1"))).toEqual([[0, 2], [-2, 0], [0, -2]]);
    expect(at(make("K", "RP1"))).toEqual([[-2, 0], [0, -2], [2, 0]]);
    expect(at(make("K", "RP1", undefined, 1))).toEqual([[0, -2], [2, 0], [0, 2]]);
    expect(at(make("T", "T1"))).toEqual([[-2, -2], [-2, 2], [2, -2], [2, 2]]);
  });
  test("names count on through every kind with the same letter", () => {
    const d = drawing([make("D", "D1"), { ...make("B", "Q1"), x: 9 }]);
    expect([nextName(d, "Z"), nextName(d, "E"), nextName(d, "Q"), nextName(d, "K"), nextName(d, "S"), nextName(d, "T")]).toEqual(["D2", "D2", "Q2", "RP1", "S1", "T1"]);
  });
  test("new parts are usable, and survive a file and a link", async () => {
    for (const [kind, name] of [["Z", "D1"], ["E", "D1"], ["B", "Q1"], ["S", "S1"], ["K", "RP1"], ["T", "T1"]] as const) {
      const part = make(kind, name), d = drawing([part]);
      expect(valueProblem(kind, part.value), kind).toBeUndefined();
      expect(joinSpec(kind, splitSpec(kind, part.value)!)).toBe(part.value);
      expect(parseFile(serialise(d))).toEqual(d);
      expect(await fromLink(await toLink(d))).toEqual(d);
    }
    expect(() => parseFile(serialise(drawing([make("K", "R1")])))).toThrow("bad name");
  });
  test("their lines in the netlist", () => {
    expect(lines(make("Z", "D1", "BV=5.1 IBV=5m IS=10f N=1"))).toEqual(["D1 n1 n2 ZENER1", ".model ZENER1 D(BV=5.1 IBV=5m IS=10f N=1)"]);
    expect(lines(make("E", "D1", "IS=1e-18 N=1.8"))).toEqual(["D1 n1 n2 LED1", ".model LED1 D(IS=1e-18 N=1.8)"]);
    expect(lines(make("B", "Q1", "IS=10f BF=100 BR=1"))).toEqual(["Q1 n1 n2 n3 PNP1", ".model PNP1 PNP(IS=10f BF=100 BR=1)"]);
    expect(lines(make("S", "S1", "CLOSED AT=1m"))).toEqual(["S1 n1 n2 CLOSED AT=1m"]);
    expect(lines(make("K", "RP1", "R=4k POS=75"))).toEqual(["RP1_1 n1 n2 1000", "RP1_2 n2 n3 3000"]);
    expect(lines(make("T", "T1", "RATIO=20 L=10 K=0.999 RS=20"))).toEqual(["LT1_1 n1 n2 10 RS=20", "LT1_2 n3 n4 0.025 RS=0.05", "KT1 LT1_1 LT1_2 0.999"]);
  });
  test("the solver's names lead back to the drawing", () => {
    expect(["LT1_1", "LT12_2", "KT1", "RP3_2", "D1.rs", "LT1_2.rs", "R1", "L1", "Q1"].map(drawnPart)).toEqual(["T1", "T12", "T1", "RP3", "D1", "T1", "R1", "L1", "Q1"]);
    expect(drawnParts("LT1_2 and D1.rs, RP1_1, KT1, L1")).toBe("T1 (second coil) and D1, RP1, T1, L1");
  });
  test("a slider at either end leaves a little resistance", () => {
    expect(halves("R=10k POS=0")).toEqual([10000, 1]);
    expect(halves("R=10k POS=100")).toEqual([1, 10000]);
  });
  test("a switch flips once, at its time", () => {
    expect([isClosed("OPEN"), isClosed("CLOSED"), isClosed("OPEN AT=1m"), isClosed("OPEN AT=1m", 0.9e-3), isClosed("OPEN AT=1m", 1e-3), isClosed("CLOSED AT=1m", 2e-3), isClosed("OPEN", 1)])
      .toEqual([false, true, false, false, true, false, false]);
    expect(reshape("S", "OPEN AT=1m", "closed")).toBe("CLOSED AT=1m");
    expect(valueProblem("S", "OPEN AT=-1")).toBe("Flips at cannot be negative.");
    for (const bad of ["", "open", "OPEN RON=1", "OPEN AT=", "OPEN\nR9 0 0 1", "OPEN AT=1\nR9"]) expect(valueProblem("S", bad), bad).toBeDefined();
  });
  test("bad numbers are explained", () => {
    expect(valueProblem("K", "R=10k POS=101")).toBe("Slider position must be from 0 to 100.");
    expect(valueProblem("T", "RATIO=10 L=1 K=1")).toMatch(/below 1/);
    expect(valueProblem("T", "RATIO=1e9 L=1 K=0.9")).toMatch(/from 0.0001/);
    expect(valueProblem("Z", "BV=0 IBV=5m IS=10f N=1")).toBe("Breakdown voltage must be greater than zero.");
    expect(tidyValue("50 %")).toBe("50");
    expect(coils("RATIO=3 L=1 K=0.9").inductance).toEqual([1, 0.111111111111]);
  });
  test("diodes drawn before they had a series resistance are unchanged", () => {
    for (const old of ["IS=10f N=1", "IS=10f N=1 TT=10n CJO=4p"]) expect(joinSpec("D", splitSpec("D", old)!)).toBe(old);
    expect(splitSpec("D", "IS=10f N=1 RS=2 BV=100 TT=1n")!.texts).toEqual(["10f", "1", "2", "100", "1n", "", "", ""]);
  });
  test("a PNP's state, a switch's position and a transformer's two coils", () => {
    const read = (part: Part, volts: number[], amperes: Record<string, number>, time?: number) =>
      new Readings({ volts: new Map(volts.map((v, i) => [`n${i + 1}`, v])), amperes: new Map(Object.entries(amperes)), low: 0, high: 1, ...(time !== undefined && { time }) },
        findNets(drawing([part]))).part(part)!;
    const pnp = make("B", "Q1"), numbers = [10e-15, 100, 1];
    const on = read(pnp, [0, 4.35, 5], { "Q1.c": -1e-3, "Q1.b": -1e-5 });
    expect(transistorState("B", on, numbers)).toBe("active (amplifying)");
    expect(on.flow.map((v) => v + 0)).toEqual([0, 1]); // from the emitter at the top, downwards
    expect(transistorState("B", read(pnp, [4.95, 4.3, 5], { "Q1.c": -1e-3, "Q1.b": -1e-4 }), numbers)).toBe("saturated (fully on)");
    expect(transistorState("B", read(pnp, [0, 5, 5], { "Q1.c": 0, "Q1.b": 0 }), numbers)).toBe("off");
    const flips = make("S", "S1", "OPEN AT=1m");
    expect([read(flips, [5, 0], { S1: 0 }).closed, read(flips, [5, 5], { S1: 1 }, 2e-3).closed]).toEqual([false, true]);
    const t = read(make("T", "T1"), [10, 0, 1, 0], { LT1_1: 0.1, LT1_2: -1 });
    expect([t.volts, t.amperes, t.second]).toEqual([10, 0.1, { volts: 1, amperes: -1 }]);
  });
  test("common parts are recognised by their numbers", () => {
    for (const [kind, list] of Object.entries(NAMED_PARTS) as [Part["kind"], (typeof NAMED_PARTS)["D"]][])
      for (const { name, value } of list!) {
        expect(valueProblem(kind, value), name).toBeUndefined();
        expect(joinSpec(kind, splitSpec(kind, value)!)).toBe(value);
        expect(namedPart(kind, value)!.name).toBe(name);
      }
    expect(namedPart("D", NAMED_PARTS.D![0]!.value.replace("600m", "0.6"))!.name).toBe("1N4148");
    expect(namedPart("D", "IS=10f N=1")).toBeUndefined();
    expect(new Set(NAMED_PARTS.E!.map((led) => ledColour(led.value))).size).toBe(4);
  });
});
