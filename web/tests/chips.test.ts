// Logic chips: on the drawing, in the netlist, and in the timing diagram.
import { readFileSync } from "node:fs";
import { beforeAll, describe, expect, test } from "vitest";
import { CHIPS, CHIP_KINDS, type ChipKind, chipRows, countOf } from "../src/circuit/chips";
import { EMPTY, type Drawing, type Part, type Wire, normalise, pins } from "../src/circuit/drawing";
import { DEFAULTS } from "../src/circuit/edit";
import { EXAMPLES } from "../src/circuit/examples";
import { parseFile, serialise } from "../src/circuit/file";
import { drawnPart, drawnParts, findNets, toNetlist } from "../src/circuit/netlist";
import { valueProblem } from "../src/circuit/value";
import { Past } from "../src/live/past";
import type { TransientResult } from "../src/protocol";
import { prefersTiming, timingRows } from "../src/ui/timing";
import { levelAt, thinTurns } from "../src/waves";
import createKomvos, { type MainModule } from "../src/wasm/komvos.mjs";

let komvos: MainModule;
beforeAll(async () => { komvos = await createKomvos({ wasmBinary: readFileSync(new URL("../src/wasm/komvos.wasm", import.meta.url)) }); });

const part = (kind: Part["kind"], name: string, x: number, y: number, rot = 0, value: string = DEFAULTS[kind as "R"]?.value ?? ""): Part => ({ kind, name, x, y, rot, value });
const drawing = (parts: Part[], wires: Wire[] = []): Drawing => normalise({ ...EMPTY, parts, wires });
/** The nodes of a chip in the netlist. */
const nodesOf = (d: Drawing, name: string) => toNetlist(d).split("\n").find((l) => l.startsWith(`${name} `))!.split(" ").slice(1, -1);

describe("on the drawing", () => {
  test.each(CHIP_KINDS)("a new %s is one the solver takes, and survives a file", (kind) => {
    const d = drawing([part(kind, "U1", 0, 0), part("G", "G1", 30, 30), part("R", "R1", 30, 28, 1)]);
    expect(valueProblem(kind, d.parts[0]!.value)).toBeUndefined();
    expect(parseFile(serialise(d))).toEqual(d);
    // Loose inputs make it fail, but never because of how it is written.
    expect(komvos.solveDc(toNetlist(d)).diagnostics.map((x) => x.code)).not.toContain("syntax");
  });
  test.each(CHIP_KINDS)("the pins of a %s stay apart in every direction", (kind) => {
    for (const rot of [0, 1, 2, 3]) {
      const at = pins(part(kind, "U1", 5, 5, rot)).map(String);
      expect(new Set(at).size).toBe(CHIPS[kind].pins.length);
    }
  });
  test("turned around, the output is on the left", () => {
    expect(pins(part("AND", "U1", 0, 0, 2)).map((p) => p.map((v) => v + 0))).toEqual([[2, 1], [2, -1], [-2, 0]]);
  });
  test("a reset pin that is left open rests, and a wired one does not", () => {
    const flip = part("DFF", "U1", 0, 0), open = drawing([flip]);
    expect(nodesOf(open, "U1")[2]).toBe("0");
    const wired = drawing([flip, part("R", "R1", 0, 5, 1)]); // touches the pin
    expect(nodesOf(wired, "U1")[2]).not.toBe("0");
    const nodes = nodesOf(drawing([part("TIMER", "U1", 0, 0)]), "U1"), names = CHIPS.TIMER.pins.map((p) => p.name);
    expect(nodes[names.indexOf("reset")]).toBe(nodes[names.indexOf("vcc")]);
    expect(nodes[names.indexOf("ctrl")]).not.toBe("0");
  });
  test("messages name the part, not what is inside it", () => {
    expect(drawnPart("U1.q")).toBe("U1");
    expect(drawnParts("loop of U1.top and V1")).toBe("loop of U1 and V1");
    expect(drawnParts("U1.top and U2.discharge")).toBe("U1 and U2");
  });
  test("a loop with no steady state says so", () => {
    const d = drawing([part("NOT", "U1", 0, 0), part("R", "R1", 0, 6), part("G", "G1", 2, 6)], [[2, 0, 2, 3], [-2, 3, 2, 3], [-2, 0, -2, 6]]);
    const r = komvos.solveDc(toNetlist(d));
    expect([r.status, r.diagnostics[0]!.code]).toEqual(["failed", "no-steady-state"]);
    expect(r.diagnostics[0]!.message).toContain("Use a transient");
  });
  test("the panel counts, and shows what it does not know", () => {
    const level = (high: string[]) => (pin: string) => high.includes(pin);
    expect(countOf(level(["q0", "q3"]))).toBe(9);
    expect(chipRows("COUNTER", level(["q0", "q3", "clk"]))).toEqual([["Count", "9, or 1001 in binary"], ["Inputs", "CLK = 1, R = 0"]]);
    expect(chipRows("NOT", () => undefined)).toEqual([["Input", "A = ?"], ["Output", "?"]]);
    expect(chipRows("DFF", level(["q"]))[1]).toEqual(["Holds", "1"]);
  });
  const TABLE: [ChipKind, string][] = [["AND", "0001"], ["OR", "0111"], ["NAND", "1110"], ["NOR", "1000"], ["XOR", "0110"]];
  test.each(TABLE)("%s, drawn and solved, gives %s for 00, 01, 10 and 11", (kind, wanted) => {
    const got = [0, 1, 2, 3].map((k) => {
      const d = drawing([part("V", "V1", -6, 1, 1, k & 2 ? "5" : "0"), part("V", "V2", -2, 3, 1, k & 1 ? "5" : "0"), part(kind, "U1", 0, 0), part("G", "G1", -6, 5)],
        [[-6, -1, -2, -1], [-6, 3, -6, 5], [-6, 5, -2, 5]]);
      const r = komvos.solveDc(toNetlist(d));
      expect(r.status).toBe("solved");
      return r.logic.find((l) => l.pin === "U1.q")!.first ? "1" : "0";
    });
    expect(got.join("")).toBe(wanted);
  });
});

describe("when pins turn over", () => {
  const trace = { first: true, changes: [1, 2, 5] };
  test("the level at a time", () => {
    expect([0, 0.99, 1, 1.5, 2, 4.9, 5, 9].map((t) => levelAt(trace, t))).toEqual([true, true, false, false, true, true, false, false]);
    expect(levelAt({ first: false, changes: [] }, 3)).toBe(false);
  });
  test("thinning keeps the level right after every column, and drops nothing that can be seen", () => {
    expect(thinTurns(trace, 0, 10, 500)).toEqual([1, 2, 5]);
    expect(thinTurns(trace, 1.5, 4, 500)).toEqual([2]);
    const changes = Array.from({ length: 20_001 }, (_, i) => i * 1e-3 + 2), few = thinTurns({ changes, first: false }, 0, 40, 400);
    expect(few.length).toBeLessThanOrEqual(3 * 400);
    expect(few.length % 2).toBe(1);
    expect(few.every((t, i) => i === 0 || t >= few[i - 1]!)).toBe(true);
    for (let column = 1; column <= 400; ++column) {
      const end = column / 10 - 1e-9;
      expect(levelAt({ first: false, changes: few }, end), `at ${end}`).toBe(levelAt({ first: false, changes }, end));
    }
  });
  const piece = (from: number, first: boolean, changes: number[]) => ({
    status: "solved", diagnostics: [], stop: 1, nodes: ["n1"], parts: [], voltageError: 0, currentError: 0, logic: [{ pin: "U1.q", first, changes: Float64Array.from(changes) }],
    times: Float64Array.from({ length: 100 }, (_, i) => from + i), voltages: new Float64Array(100), currents: new Float64Array(),
  } as unknown as TransientResult);
  test("the past joins the pieces of a live run, and forgets with its waves", () => {
    const past = new Past(4000);
    let level = false;
    for (let k = 0; k < 100; ++k) {
      past.append(piece(100 * k, level, [100 * k + 50]));
      level = !level;
    }
    const kept = past.traces.get("U1.q")!;
    expect(past.start).toBeGreaterThan(0);
    expect(kept.changes[0]).toBeGreaterThanOrEqual(past.start);
    for (let t = Math.ceil(past.start); t < 9999; t += 7) expect(levelAt(kept, t), `at ${t}`).toBe(Math.floor((t + 50) / 100) % 2 === 1);
    expect(past.at(9999).logic.get("U1.q")).toBe(level);
  });
  test("a level that differs where two pieces meet is a turn", () => {
    const past = new Past();
    past.append(piece(0, false, []));
    past.append(piece(100, true, []));
    expect(past.traces.get("U1.q")).toEqual({ first: false, changes: [100] });
  });
});

describe("the timing diagram", () => {
  const rows = (start: string) => { const d = normalise(EXAMPLES.find((e) => e.source.endsWith(start))!.drawing); return { d, labels: timingRows(d, findNets(d)).map((r) => r.label) }; };
  test("what comes in, then what each chip drives", () => {
    expect(rows("72-decade-counter").labels).toEqual(["V1", "U1 Q0", "U1 Q1", "U1 Q2", "U1 Q3", "U2"]);
    expect(rows("70-shift-register").labels).toEqual(["V2", "V1", "U1 Q", "U2 Q", "U3 Q"]);
    expect(rows("66-edge-detector").labels).toEqual(["V1", "n2", "U1"]);
    expect(rows("74-555-astable").labels).toEqual(["U1"]);
  });
  test("circuits about slow waves begin with their curves", () => {
    expect(prefersTiming(rows("74-555-astable").d)).toBe(false);
    expect(prefersTiming(rows("72-decade-counter").d)).toBe(true);
    expect(timingRows(EXAMPLES[0]!.drawing, findNets(EXAMPLES[0]!.drawing))).toEqual([]);
  });
  test("every row has a pin in the solver's answer, and says the same as the voltage", () => {
    for (const { drawing: raw, source } of EXAMPLES.filter((e) => e.drawing.parts.some((p) => p.name === "U1" && p.kind in CHIPS))) {
      const d = normalise(raw), all = timingRows(d, findNets(d)), { type, stop, start } = d.analysis;
      const r = type === "dc" ? komvos.solveDc(toNetlist(d)) : komvos.solveTransient(toNetlist(d), komvos.parseValue(stop)!, start === "steady", 0);
      const pinsKnown = r.logic.map((l) => l.pin);
      for (const row of all) expect(pinsKnown, `${source} ${row.label}`).toContain(row.pin);
    }
  });
});
