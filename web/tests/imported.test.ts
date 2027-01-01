// Parts from model files: how they are placed, saved, shared and copied, and what is refused when a file may come from anyone.
import { readFileSync, readdirSync } from "node:fs";
import { beforeAll, describe, expect, test } from "vitest";
import { type Drawing, type Part, EMPTY, normalise, pins } from "../src/circuit/drawing";
import { BadFile, fromLink, parseFile, serialise, toLink } from "../src/circuit/file";
import { copyGroup, groupOf, pasteText } from "../src/circuit/group";
import { type FoundModel, type Model, LOOKS, addModel, boxPins, changedModel, guessLook, keptModel, looksFor, modelsInUse, pinsOf, readModel, readPlaced, shortfalls, swapModel, withoutModels, writePlaced } from "../src/circuit/imported";
import { drawnPart, findNets, toNetlist } from "../src/circuit/netlist";
import { valueProblem } from "../src/circuit/value";
import { commentsAt, decode } from "../src/ui/importer";
import { Readings, dcMoment } from "../src/ui/results";
import createKomvos, { type MainModule } from "../src/wasm/komvos.mjs";

const folder = new URL("../../validation/models/", import.meta.url);
let komvos: MainModule, library: FoundModel[];
beforeAll(async () => {
  komvos = await createKomvos({ wasmBinary: readFileSync(new URL("../src/wasm/komvos.wasm", import.meta.url)) });
  library = readdirSync(folder).flatMap((file) => komvos.readModels(readFileSync(new URL(file, folder), "utf8")).models);
});
const taken = (m: FoundModel): Model => keptModel(m);
const sub = (name: string, value: string, x = 0, y = 0): Part => ({ kind: "SUB", name, x, y, rot: 0, value });
const RESISTOR: Model = { name: "TWO", netlist: ".subckt TWO a b\nR1 a b 1000\n.ends\n", missing: [], notice: "" };
const with2k = (): Model => ({ ...RESISTOR, netlist: RESISTOR.netlist.replace("1000", "2000") });
const one = (model = RESISTOR, value = "TWO BOX a,b"): Drawing => normalise({ ...EMPTY, models: [model], parts: [sub("X1", value), { kind: "V", name: "V1", x: 0, y: 6, rot: 0, value: "5" }, { kind: "G", name: "G1", x: 2, y: 6, rot: 0, value: "" }],
  wires: [[-4, 0, -4, 6], [-4, 6, -2, 6], [2, 6, 4, 6], [4, 0, 4, 6]] });

describe("the value of a placed part", () => {
  test("is written as it is read", () => {
    for (const text of ["KOP741 OPAMP5 1,2,3,4,5", "D_1 DIODE a,k", "Z9 BOX x"]) expect(writePlaced(readPlaced(text)!)).toBe(text);
  });
  test("and refused when it makes no sense", () => {
    for (const bad of ["", "A", "A NPN", "A NPN 1,2", "A NPN 1,2,2", "A NPN 1,2,3,4", "A NPN c,b,C", "A THING 1,2", "A BOX ", "A B C BOX 1", "A\nB BOX 1", "A BOX 1;2", `A BOX ${Array.from({ length: 41 }, (_, i) => i).join()}`]) {
      expect(readPlaced(bad), bad).toBeUndefined();
      expect(valueProblem("SUB", bad), bad).toBeDefined();
    }
  });
});

test("every model of the test files can be placed, saved, opened, shared and solved", async () => {
  const usable = library.filter((m) => m.problem === "");
  expect(usable.length).toBeGreaterThanOrEqual(7);
  for (const m of usable) {
    const look = guessLook(m);
    expect(looksFor(m.pins.length)).toContain(look);
    const value = writePlaced({ model: m.name, look, pins: m.pins });
    const d: Drawing = normalise({ ...EMPTY, ...addModel(EMPTY, taken(m)).drawing, parts: [sub("X1", value), { kind: "G", name: "G1", x: pins(sub("X1", value))[0]![0], y: pins(sub("X1", value))[0]![1], rot: 0, value: "" }] });
    expect(pins(d.parts[0]!), m.name).toHaveLength(m.pins.length);
    expect(pinsOf(d.models![0]!)).toEqual(m.pins);
    expect(parseFile(serialise(d)), m.name).toEqual(d);
    expect(await fromLink(await toLink(d)), m.name).toEqual(d);
    expect(toNetlist(d)).toContain(m.netlist);
    expect(komvos.solveDc(toNetlist(d)).diagnostics.map((x) => x.code), m.name).not.toContain("syntax");
  }
});

test("each pin of a symbol reaches the pin of the model that was chosen for it", () => {
  // Three resistors of different size from the pins to a common point inside.
  const model: Model = { name: "STAR", netlist: ".subckt STAR p q r\nR1 p m 1000\nR2 q m 2000\nR3 r m 3000\n.ends\n", missing: [], notice: "" };
  for (const order of ["p,q,r", "r,p,q", "q,r,p"]) {
    const d = normalise({ ...EMPTY, models: [model], parts: [sub("X1", `STAR NPN ${order}`)] });
    const nets = pins(d.parts[0]!), line = toNetlist(d).split("\n").find((l) => l.startsWith("X1 "))!.split(" ").slice(1, -1);
    expect(nets).toHaveLength(3);
    const own = order.split(",");
    // The netlist lists them in the model's order, the drawing in the symbol's.
    const plain = normalise({ ...EMPTY, parts: [{ ...d.parts[0]!, kind: "Q", name: "Q1", value: "IS=10f BF=100 BR=1" }] });
    const symbol = toNetlist(plain).split("\n")[0]!.split(" ").slice(1, 4);
    expect(["p", "q", "r"].map((pin) => symbol[own.indexOf(pin)])).toEqual(line);
  }
});

test("boxes keep their pins on the grid and apart", () => {
  for (let n = 1; n <= 40; ++n) {
    const all = boxPins(n);
    expect(new Set(all.map(String)).size).toBe(n);
    expect(all.every(([x, y]) => Number.isInteger(x) && Number.isInteger(y))).toBe(true);
  }
});

describe("models with the same name", () => {
  test("the very same is kept once, and another gets a new name", () => {
    const first = addModel(EMPTY, RESISTOR), again = addModel(first.drawing, RESISTOR), other = addModel(first.drawing, with2k());
    expect([again.name, again.drawing.models!.length]).toEqual(["TWO", 1]);
    expect([other.name, other.drawing.models!.length]).toEqual(["TWO_2", 2]);
    expect(other.drawing.models![1]!.netlist).toBe(".subckt TWO_2 a b\nR1 a b 2000\n.ends\n");
    expect(addModel(other.drawing, with2k()).name).toBe("TWO_2");
  });
  test("a copy takes its model along, into another circuit too", () => {
    const d = one(), text = copyGroup(d, groupOf(d, ["X1"]));
    const same = pasteText(d, text, [20, 0]).drawing, empty = pasteText(EMPTY, text, [0, 0]).drawing, clash = pasteText(one(with2k()), text, [20, 0]).drawing;
    expect([modelsInUse(same).length, same.parts.filter((p) => p.kind === "SUB").map((p) => p.name)]).toEqual([1, ["X1", "X2"]]);
    expect(modelsInUse(empty)).toEqual([RESISTOR]);
    expect(clash.parts.filter((p) => p.kind === "SUB").map((p) => p.value)).toEqual(["TWO BOX a,b", "TWO_2 BOX a,b"]);
    expect(modelsInUse(clash).map((m) => /R1 a b (\d+)/.exec(m.netlist)![1])).toEqual(["2000", "1000"]);
  });
  test("one that no part uses is not saved", () => {
    const d = one();
    expect(parseFile(serialise({ ...d, parts: d.parts.slice(1) })).models).toBeUndefined();
  });
});

describe("settings of a model", () => {
  const divider = () => library.find((m) => m.name === "KDIV")!;
  const again = (model: Model, changes: Record<string, string>): Model =>
    changedModel(model, komvos.readModel(model.choices!.source, model.choices!.original, Object.entries(changes).flat()).models[0]!, new Map(Object.entries(changes)));
  const two = () => {
    const first = addModel(EMPTY, keptModel(divider()));
    return { ...first.drawing, parts: [sub("X1", "KDIV BOX a,b,c"), sub("X2", "KDIV BOX a,b,c", 20)] };
  };
  test("one part gets its own version, and the other keeps the first", () => {
    const d = two(), changed = swapModel(d, d.parts[0]!, again(d.models![0]!, { R1: "4.7k" }));
    expect(changed.parts.map((p) => p.value)).toEqual(["KDIV_2 BOX a,b,c", "KDIV BOX a,b,c"]);
    expect(changed.models!.map((m) => m.choices!.settings[0])).toEqual([{ name: "R1", value: 1000, text: "" }, { name: "R1", value: 4700, text: "4.7k" }]);
    // Changing it again leaves no old versions behind, and the same change to the other makes them one again.
    const twice = swapModel(changed, changed.parts[0]!, again(changed.models![1]!, { R1: "3k" }));
    expect(twice.models!.map((m) => m.name)).toEqual(["KDIV", "KDIV_2"]);
    const both = swapModel(twice, twice.parts[1]!, again(twice.models![0]!, { R1: "3k" }));
    expect(both.parts.map((p) => p.value.split(" ")[0])).toEqual(["KDIV_2", "KDIV_2"]);
    const back = swapModel(both, both.parts[0]!, again(both.models![0]!, {}));
    expect(modelsInUse(back).map((m) => m.choices!.settings[0]!.value).sort()).toEqual([1000, 3000]);
  });
  test("they are saved, shared and copied along, and still work", async () => {
    const start = two(), d = normalise(swapModel(start, start.parts[0]!, again(keptModel(divider()), { RATIO: "{1/3}" })));
    const e = normalise({ ...d, parts: d.parts.slice(0, 1) });
    for (const read of [parseFile(serialise(e)), await fromLink(await toLink(e)), pasteText(EMPTY, copyGroup(e, groupOf(e, ["X1"])), [0, 0]).drawing]) {
      const model = modelsInUse(read)[0]!;
      expect(model.choices!.settings.map((s) => s.text)).toEqual(["", "{1/3}"]);
      expect(model.choices!.settings[1]!.value).toBeCloseTo(1 / 3, 15);
      expect(again(model, {}).netlist).toBe(divider().netlist);
    }
  });
  test("what makes no sense is refused with a reason", () => {
    const { source, original } = divider();
    for (const [changes, reason] of [[["R1", "lots"], "lots"], [["NONE", "1"], "no setting"], [["R1", ""], "R1"]] as const) expect(komvos.readModel(source, original, [...changes]).models[0]!.problem).toContain(reason);
  });
});

describe("a file or link from anyone", () => {
  const row = (netlist: string, name = "TWO"): unknown[] => [name, netlist, [], ""];
  test("a good model is read", () => { expect(readModel(row(RESISTOR.netlist))).toEqual(RESISTOR); });
  test("anything that could reach out of the model is refused", () => {
    for (const bad of [
      "", ".subckt TWO a b\nR1 a b 1\n", ".subckt OTHER a b\nR1 a b 1\n.ends\n", ".subckt TWO a b\n.ends\nR9 a 0 1\n", ".subckt TWO a b\n.ends\n.subckt Y a b\n.ends\n",
      ".subckt TWO a b\n.tran 1n 1\n.ends\n", ".subckt TWO a b\n.include x\n.ends\n", ".subckt TWO a b\n.end\n.ends\n", ".subckt TWO a b\n+ R1 a b 1\n.ends\n", ".subckt TWO a b\nR1 a b 1\r\n.ends\n",
      ".subckt TWO a b\n.ends\n.ends\n", ".subckt TWO a b\nR1 a b 1é\n.ends\n", ".subckt TWO a b\n.ends", `.subckt TWO a b\n${"R1 a b 1\n".repeat(30_000)}.ends\n`,
    ]) expect(readModel(row(bad)), bad.slice(0, 60)).toBeUndefined();
    for (const bad of [null, {}, [], ["TWO"], row(RESISTOR.netlist, "T O"), ["TWO", RESISTOR.netlist, [3], ""], ["TWO", RESISTOR.netlist, "x", ""], ["TWO", RESISTOR.netlist, [], 5], ["TWO", 5, [], ""], ["TWO", RESISTOR.netlist, ["x".repeat(401)], ""]])
      expect(readModel(bad)).toBeUndefined();
    const good = ["TWO", "source", [["R", 1, ""]]];
    expect(readModel([...row(RESISTOR.netlist), good])?.choices?.settings).toEqual([{ name: "R", value: 1, text: "" }]);
    for (const bad of [null, 5, [], ["TWO", "source"], ["TWO", "source", []], ["TWO", 5, good[2]], [5, "source", good[2]], ["TWO", "source", [["R", "1", ""]]], ["TWO", "source", [["R <b>", 1, ""]]], ["TWO", "source", [["R", 1]]], ["TWO", "x".repeat(200_001), good[2]]])
      expect(readModel([...row(RESISTOR.netlist), bad])).toBeUndefined();
  });
  test("so is a part without its model, or with other pins", () => {
    const data = JSON.parse(serialise(one())) as { models?: unknown };
    for (const models of [undefined, [], 5, [row(".subckt TWO a c\nR1 a c 1\n.ends\n")], [row(".subckt TWO a b c\nR1 a c 1\n.ends\n")], [row(RESISTOR.netlist), row(RESISTOR.netlist)]])
      expect(() => parseFile(JSON.stringify({ ...data, models }))).toThrow(BadFile);
  });
});

test("parts that lack something are named", () => {
  const short = { ...RESISTOR, missing: ["something"] };
  expect(shortfalls(one())).toEqual([]);
  expect(shortfalls(one(short))).toEqual(["X1 (TWO) lacks something that its file asks for"]);
});

test("the inside of a model stays inside", () => {
  const netlist = toNetlist(one());
  expect(withoutModels(netlist)).not.toContain("R1 a b");
  expect(drawnPart("X1.a")).toBe("X1");
  const result = komvos.solveDc(netlist);
  expect([...result.parts].sort()).toEqual(["V1", "X1.a", "X1.b"]);
});

test("the pins of an imported part read as formulas say, and its power is what it takes", () => {
  const d = one(), netlist = toNetlist(d);
  const reading = new Readings(dcMoment(komvos.solveDc(netlist)), findNets(d)).part(d.parts[0]!)!;
  // 5 V across 1 kOhm.
  const [a, b] = reading.pins!;
  expect([a!.label, b!.label]).toEqual(["a", "b"]);
  expect(Math.abs(a!.volts - b!.volts)).toBeCloseTo(5, 6);
  expect(a!.amperes).toBeCloseTo(-b!.amperes, 12);
  expect(Math.abs(a!.amperes)).toBeCloseTo(5e-3, 8);
  expect(Math.sign(a!.amperes)).toBe(Math.sign(a!.volts - b!.volts));
});

test("the browser build refuses with a reason, and survives damaged files", () => {
  // The native tests cover the reasons and 60,000 damaged files. What differs here is how the browser build throws.
  for (const [text, why] of [[".subckt F a b\nE1 a 0 VALUE={ddt(V(b))*2}\n.ends\n", "ddt"], [".subckt S a b\nX1 a b S\n.ends\n", "contains itself"], [".subckt J a b c\nJ1 a b c JM\n.model JM NJF(BETA=1m)\n.ends\n", "JFET"]] as const) {
    const { models } = komvos.readModels(text);
    expect([models.length, models[0]!.problem.includes(why)], why).toEqual([1, true]);
  }
  // A browser gives the solver a small stack. The deepest that is allowed must fit, and what is deeper must be refused.
  const tower = (levels: number) => Array.from({ length: levels }, (_, i) => `.subckt L${i} a b\n${i === 0 ? "R1 a b 1k" : `X1 a b L${i - 1}`}\n.ends\n`).join("");
  for (const [levels, status] of [[16, "solved"], [3000, "failed"]] as const) {
    const top = komvos.readModels(tower(levels)).models.at(-1)!;
    expect(top.problem === "").toBe(status === "solved");
    for (const inside of [tower(levels), top.netlist || tower(levels)]) expect(komvos.solveDc(`V1 n 0 5\nX1 n 0 L${levels - 1}\n${inside}.end\n`).status).toBe(status);
  }
  const all = readdirSync(folder).map((file) => readFileSync(new URL(file, folder), "utf8"));
  let s = 77;
  const dice = (below: number) => (s = (Math.imul(s, 1103515245) + 12345) >>> 0, (s >>> 8) % below);
  for (let round = 0; round < 500; ++round) {
    let text = all[dice(all.length)]!;
    for (let n = 1 + dice(6); n > 0; --n) {
      const at = dice(text.length), to = at + dice(40);
      text = dice(2) === 0 ? text.slice(0, at) + text.slice(to) : text.slice(0, to) + text.slice(at);
    }
    for (const m of komvos.readModels(text).models) expect((m.problem === "") !== (m.netlist === ""), m.name).toBe(true);
  }
});

describe("a file as it comes", () => {
  const text = "* 10 µA\n.model A D(IS=1f)\n";
  test("in the encodings that simulators write", () => {
    const utf16 = Uint8Array.from([...text].flatMap((c) => [c.charCodeAt(0) & 255, c.charCodeAt(0) >> 8]));
    expect(decode(new TextEncoder().encode(text))).toBe(text);
    expect(decode(new Uint8Array([0xff, 0xfe, ...utf16]))).toBe(text);
    expect(decode(utf16)).toBe(text);
    expect(decode(Uint8Array.from([...text].map((c) => c.charCodeAt(0))))).toBe(text);
    expect(decode(new Uint8Array())).toBe("");
  });
  test("with the notes about its pins", () => {
    const file = readFileSync(new URL("bipolar-opamp.sub", folder), "utf8");
    expect(commentsAt(file, "KOP741").join("\n")).toContain("non-inverting input");
    expect(commentsAt(file, "KOP741").join("\n")).toContain("| | | | output");
    expect(commentsAt("* one\n.SUBCKT a 1 2\n+ 3\n* two\nR1 1 2 3\n* three", "A")).toEqual(["* one", "* two"]);
    expect(commentsAt(file, "NOTHING")).toEqual([]);
  });
});

test("every symbol has a name for each pin", () => {
  for (const [name, look] of Object.entries(LOOKS)) if (name !== "BOX") expect(new Set(look.pins).size, name).toBe(look.pins.length);
});
