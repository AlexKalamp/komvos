import { describe, expect, test } from "vitest";
import { type Drawing, type Part, type Wire, EMPTY, normalise, pins } from "../src/circuit/drawing";
import { addPart, isFree, nextName, removePart, removeWires, replacePart, wireRun } from "../src/circuit/edit";
import { EXAMPLES } from "../src/circuit/examples";
import { BadFile, fromLink, parseFile, serialise, toLink } from "../src/circuit/file";
import { History } from "../src/circuit/history";
import { findNets, toNetlist } from "../src/circuit/netlist";
import { joinSpec, parseValue, reshape, splitSpec, tidyValue, valueProblem } from "../src/circuit/value";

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
  test("moving a part keeps its connections", () => {
    for (const { drawing: raw, source } of EXAMPLES) {
      const d = normalise(raw);
      // Far enough out to be clear of everything else.
      for (const part of d.parts)
        for (const [dx, dy] of [[0, -31], [-37, 0], [41, 33]] as const)
          expect(names(replacePart(d, { ...part, x: part.x + dx, y: part.y + dy })), `${source} ${part.name}`).toBe(names(d));
    }
  });
  test("every small move or turn of every part keeps its connections", () => {
    for (const { drawing: raw, source } of EXAMPLES) {
      const d = normalise(raw);
      for (const part of d.parts) {
        for (let dx = -3; dx <= 3; ++dx)
          for (let dy = -3; dy <= 3; ++dy)
            expect(names(replacePart(d, { ...part, x: part.x + dx, y: part.y + dy })), `${source} ${part.name} ${dx},${dy}`).toBe(names(d));
        const otherPins = d.parts.filter((p) => p !== part).flatMap(pins).join(" ").split(" ");
        for (const rot of [0, 1, 2, 3]) {
          // Turned upside down, a pin can land on a neighbour's pin. Touching
          // pins connect, so that change is right.
          const swapped = rot === (part.rot + 2) % 4 && part.kind !== "G";
          if (swapped && pins(part).some((p) => otherPins.includes(p.join()))) continue;
          expect(names(replacePart(d, { ...part, rot })), `${source} ${part.name} turned to ${rot}`).toBe(names(d));
        }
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
