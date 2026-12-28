import { describe, expect, test } from "vitest";
import { type Drawing, type Part, type Point, type Wire, EMPTY, ends, key, normalise, onWire, pins, same } from "../src/circuit/drawing";
import { addPart, nextNet, replacePart, setValue } from "../src/circuit/edit";
import { EXAMPLES } from "../src/circuit/examples";
import { BadFile, parseFile, serialise } from "../src/circuit/file";
import { type Group, copyGroup, groupOf, groupWithin, moveGroup, pasteText, removeGroup, spanOf, toggled, turnGroup, wiresOf } from "../src/circuit/group";
import { findNets, labelNote, toNetlist } from "../src/circuit/netlist";
import { nameProblem, valueProblem } from "../src/circuit/value";
import { timingRows } from "../src/ui/timing";

const R = (name: string, x: number, y: number, rot = 0): Part => ({ kind: "R", name, x, y, rot, value: "1k" });
const label = (name: string, value: string, x: number, y: number): Part => ({ kind: "N", name, x, y, rot: 3, value });
const ground = (name: string, x: number, y: number): Part => ({ kind: "G", name, x, y, rot: 0, value: "" });
const drawing = (parts: Part[], wires: Wire[] = []): Drawing => normalise({ ...EMPTY, parts, wires });
const net = (d: Drawing, x: number, y: number) => findNets(d).at.get(`${x},${y}`);

/** Which pins are joined, as sets of "part.pin", whatever the nets are called. */
function joined(d: Drawing, names: (part: string) => string | undefined = (n) => n): string[] {
  const nets = findNets(d).at, sets = new Map<string, string[]>();
  for (const part of d.parts) {
    const name = names(part.name);
    if (name !== undefined) pins(part).forEach((p, i) => {
      const at = nets.get(key(p))!;
      sets.set(at, [...(sets.get(at) ?? []), `${name}.${i}`]);
    });
  }
  return [...sets.values()].map((s) => s.sort().join(" ")).sort();
}

/** Random numbers that are the same every time. */
function dice(seed: number): (below: number) => number {
  let s = seed;
  return (below) => {
    s = (Math.imul(s, 1103515245) + 12345) >>> 0;
    return (s >>> 8) % below;
  };
}

describe("net labels", () => {
  const two = drawing([R("R1", 2, 0), R("R2", 12, 0), label("NL1", "OUT", 4, 0), label("NL2", "out", 10, 0), ground("G1", 14, 0)]);
  test("the same name joins, whatever the size of its letters", () => {
    expect(toNetlist(two)).toBe("R1 n1 OUT 1k\nR2 OUT 0 1k\n.end\n");
  });
  test("different names do not", () => {
    expect(toNetlist(setValue(two, "NL2", "IN"))).toBe("R1 n1 OUT 1k\nR2 IN 0 1k\n.end\n");
  });
  test("a label does not rename the other nets", () => {
    const plain = drawing([R("R1", 2, 0), R("R2", 6, 0), R("R3", 10, 0)]);
    expect(toNetlist(plain)).toBe("R1 n1 n2 1k\nR2 n2 n3 1k\nR3 n3 n4 1k\n.end\n");
    expect(toNetlist(addPart(plain, label("NL1", "MID", 4, 0)))).toBe("R1 n1 MID 1k\nR2 MID n3 1k\nR3 n3 n4 1k\n.end\n");
  });
  test("a name like the ones that Komvos gives joins nothing by accident", () => {
    const d = drawing([R("R1", 2, 0), R("R2", 6, 0), label("NL1", "n1", 4, 0)]);
    expect(new Set([net(d, 0, 0), net(d, 4, 0), net(d, 8, 0)]).size).toBe(3);
  });
  test("GND and 0 are ground, and ground wins over a name", () => {
    expect(net(drawing([R("R1", 2, 0), label("NL1", "GND", 4, 0)]), 4, 0)).toBe("0");
    expect(net(drawing([R("R1", 2, 0), label("NL1", "0", 4, 0)]), 4, 0)).toBe("0");
    expect(net(drawing([R("R1", 2, 0), label("NL1", "LOW", 4, 0), ground("G1", 4, 0)]), 4, 0)).toBe("0");
  });
  test("two names on one net: the first counts, and both join", () => {
    const d = drawing([R("R1", 2, 0), R("R2", 12, 0), label("NL1", "A", 4, 0), label("NL2", "B", 4, 0), label("NL3", "B", 10, 0)]);
    expect([net(d, 4, 0), net(d, 10, 0)]).toEqual(["A", "A"]);
    expect(labelNote(d, findNets(d), d.parts[3]!)).toBe("Joined to the other label with this name. The same net is also called A. Results call it A.");
  });
  test("names that would mean something in a netlist are refused", () => {
    for (const good of ["OUT", "V+", "+5V", "a_1", "0", "CLK-2"]) expect(nameProblem(good)).toBeUndefined();
    for (const bad of ["", "A B", "A;B", "A=B", "(A)", "A,B", "*A", ".end", "Ω", "x".repeat(13), "A\n.end"]) expect(valueProblem("N", bad), bad).toBeDefined();
  });
  test("a file keeps labels, and one with a bad name is refused", () => {
    expect(parseFile(serialise(two))).toEqual(two);
    expect(() => parseFile(serialise(setValue(two, "NL1", "A B")))).toThrow(BadFile);
  });
  test("new labels have a name of their own", () => {
    expect(nextNet(EMPTY)).toBe("NET1");
    expect(nextNet(drawing([label("NL1", "net1", 0, 0), label("NL2", "NET3", 5, 5)]))).toBe("NET2");
  });
  test("a label slides along its wire, and leaves it straight", () => {
    const d = drawing([R("R1", 0, 0), R("R2", 20, 0), label("NL1", "A", 8, 0)], [[2, 0, 18, 0]]);
    const slid = replacePart(d, { ...d.parts[2]!, x: 12 });
    expect(slid.wires).toEqual([[2, 0, 12, 0], [12, 0, 18, 0]]);
    // Off the wire it gets one of its own, and the old one stays whole.
    const off = replacePart(d, { ...d.parts[2]!, y: -4 });
    expect(off.wires).toHaveLength(3);
    expect(joined(off)).toEqual(joined(d));
  });
  test("the timing diagram calls a signal by its label", () => {
    const d = EXAMPLES.find((e) => e.source === "transient/70-shift-register")!.drawing, before = timingRows(d, findNets(d)).map((r) => r.label);
    const clock = d.parts.find((p) => p.name === "V1")!, named = addPart(d, label("NL1", "CLK", ...pins(clock)[0]!));
    expect(timingRows(named, findNets(named)).map((r) => r.label)).toEqual(before.map((l) => (l === "V1" ? "CLK" : l)));
  });
  test.each(EXAMPLES.map((e) => [e.drawing.title, e.drawing] as const))("%s: with labels in place of every wire", (_, d) => {
    const nets = findNets(d), labels: Part[] = [];
    for (const part of d.parts) if (part.kind !== "N") for (const p of pins(part)) labels.push(label(`NL${labels.length + 1}`, `zz_${nets.at.get(key(p))}`, ...p));
    const bare = normalise({ ...d, wires: [], parts: [...d.parts.filter((p) => p.kind !== "N"), ...labels] });
    const without = (text: string) => text.replaceAll("zz_", "");
    const isPart = (name: string) => (name.startsWith("NL") ? undefined : name);
    expect(joined(bare, isPart)).toEqual(joined(d, isPart));
    expect(without(toNetlist(bare))).toBe(toNetlist(d));
  });
});

test.each(EXAMPLES.map((e, i) => [e.drawing.title, normalise(e.drawing), i] as const))("%s: with labels on random nets and wires on the others", (_, d, seed) => {
  const random = dice(seed + 100), nets = findNets(d), isPart = (name: string) => (name.startsWith("NL") ? undefined : name);
  for (let k = 0; k < 6; ++k) {
    const chosen = new Set([...nets.points.keys()].filter((name) => name !== "0" && !nets.named.has(name) && random(2) === 0));
    let n = 100;
    const labels = d.parts.filter((p) => p.kind !== "N").flatMap(pins).filter((p) => chosen.has(nets.at.get(key(p))!)).map((p) => label(`NL${n++}`, `zz_${nets.at.get(key(p))}`, ...p));
    const mixed = normalise({ ...d, parts: [...d.parts, ...labels], wires: d.wires.filter((w) => !chosen.has(nets.at.get(key(ends(w)[0]))!)) });
    expect(joined(mixed, isPart)).toEqual(joined(d, isPart));
    expect(toNetlist(mixed).replaceAll("zz_", "")).toBe(toNetlist(d));
  }
});

const everyName = (d: Drawing): string[] => d.parts.map((p) => p.name);

describe("choosing several", () => {
  const d = drawing([R("R1", 2, 0), R("R2", 10, 0), R("R3", 18, 0)], [[4, 0, 8, 0], [12, 0, 16, 0], [14, 0, 14, 4]]);
  test("the wires between the parts belong to them, those to others do not", () => {
    expect(groupOf(d, ["R1", "R2"]).wires).toEqual([[4, 0, 8, 0]]);
    expect(groupOf(d, ["R2", "R3"]).wires).toHaveLength(3); // with the loose end
    expect(groupOf(d, ["R1", "R3"]).wires).toEqual([]);
    // Straight from one to the other, though the net goes on to R3.
    const further = drawing([R("R1", 2, 0), R("R2", 10, 0), R("R3", 10, 3)], [[4, 0, 8, 0], [8, 0, 8, 3]]);
    expect(groupOf(further, ["R1", "R2"]).wires).toEqual([[4, 0, 8, 0]]);
  });
  test("a box takes what lies inside", () => {
    expect(groupWithin(d, [11, 5], [-1, -1]).parts).toEqual(["R1", "R2"]);
    expect(groupWithin(d, [13, -1], [15, 5])).toEqual({ parts: [], wires: [[14, 0, 14, 4]] });
  });
  test("a second click takes a part away again, with its wires", () => {
    const all = groupOf(d, everyName(d));
    expect(all.wires).toHaveLength(4);
    expect(toggled(d, all, { part: "R3" })).toEqual({ parts: ["R1", "R2"], wires: d.wires.filter((w) => w[2] !== 16) });
    expect(toggled(d, groupOf(d, ["R1"]), { part: "R2" })).toEqual(groupOf(d, ["R1", "R2"]));
  });
});

describe("moving several", () => {
  test("they keep their shape, and stay connected to the rest", () => {
    const d = drawing([R("R1", 2, 0), R("R2", 10, 0), R("R3", 18, 0)], [[4, 0, 8, 0], [12, 0, 16, 0]]);
    const { drawing: next, group } = moveGroup(d, groupOf(d, ["R1", "R2"]), [0, 5])!;
    expect(next.parts.map((p) => [p.x, p.y])).toEqual([[2, 5], [10, 5], [18, 0]]);
    expect(group.wires).toEqual([[4, 5, 8, 5]]);
    expect(joined(next)).toEqual(joined(d));
  });
  test("no stub of wire is left behind, but a loose end that was there stays", () => {
    // The wire comes from below, and R4 keeps it from going any other way.
    const d = drawing([R("R1", 7, 0), R("R2", 7, 4), R("R3", 0, 12), R("R4", 7, 1)], [[2, 0, 5, 0], [2, 0, 2, 12], [0, 6, 2, 6]]);
    const { drawing: next } = moveGroup(d, groupOf(d, ["R1", "R2"]), [0, 3])!;
    expect(joined(next)).toEqual(joined(d));
    expect(next.wires).toEqual([[2, 3, 2, 6], [2, 6, 2, 12], [2, 3, 5, 3], [0, 6, 2, 6]]);
  });
  test("not onto another part", () => {
    const d = drawing([R("R1", 2, 0), R("R2", 2, 5), R("R3", 2, 10)]);
    expect(moveGroup(d, groupOf(d, ["R1", "R2"]), [0, 5])).toBeUndefined();
  });

  /** Whether the moved parts and wires, as rigid things, would touch what stays. Then joining is right. */
  function touches(d: Drawing, group: Group, to: (p: Point) => Point): boolean {
    const mine = d.parts.filter((p) => group.parts.includes(p.name)), rest = d.parts.filter((p) => !group.parts.includes(p.name)), chosen = new Set(wiresOf(d, group));
    const kept = d.wires.filter((_, i) => !chosen.has(i)), wires = d.wires.filter((_, i) => chosen.has(i)).map((w): Wire => [...to([w[0], w[1]]), ...to([w[2], w[3]])]);
    const points = [...mine.flatMap(pins).map(to), ...wires.flatMap(ends)], others = [...rest.flatMap(pins), ...kept.flatMap(ends)];
    return points.some((p) => kept.some((w) => onWire(p, w)) || others.some((q) => same(p, q))) || others.some((p) => wires.some((w) => onWire(p, w)));
  }

  // 12 random groups of each example, each moved and turned.
  test.each(EXAMPLES.map((e, i) => [e.drawing.title, normalise(e.drawing), i] as const))("%s: random groups stay connected as they were", (_, d, seed) => {
    const random = dice(seed + 1), before = joined(d);
    let tried = 0;
    for (let k = 0; k < 12; ++k) {
      const names = everyName(d).filter(() => random(2) === 0);
      if (names.length === 0) continue;
      const group = groupOf(d, names, d.wires.flatMap((_, i) => (random(8) === 0 ? [i] : [])));
      const by: Point = [random(61) - 30, random(61) - 30], moved = moveGroup(d, group, by);
      if (moved && !touches(d, group, ([x, y]) => [x + by[0], y + by[1]])) {
        ++tried;
        expect(joined(moved.drawing), `${names} by ${by}`).toEqual(before);
        expect(moved.drawing.parts.filter((p) => names.includes(p.name)).map((p) => [p.x - by[0], p.y - by[1]])).toEqual(d.parts.filter((p) => names.includes(p.name)).map((p) => [p.x, p.y]));
      }
    }
    expect(tried).toBeGreaterThan(0);
  }, 30_000);

  test.each(EXAMPLES.map((e) => [e.drawing.title, normalise(e.drawing)] as const))("%s: four quarter turns of everything change nothing", (_, d) => {
    let now = { drawing: d, group: groupOf(d, everyName(d), d.wires.map((_, i) => i)) };
    for (let i = 0; i < 4; ++i) {
      now = turnGroup(now.drawing, now.group)!;
      // A ground sign stays upright, and its only pin is its place.
      expect(joined(now.drawing)).toEqual(joined(d));
    }
    expect(now.drawing).toEqual(d);
  });
});

describe("removing and copying", () => {
  test("removing a group leaves the rest as it was", () => {
    const d = drawing([R("R1", 2, 0), R("R2", 10, 0), R("R3", 18, 0)], [[4, 0, 8, 0], [12, 0, 16, 0]]);
    expect(removeGroup(d, groupOf(d, ["R1", "R2"]))).toEqual(drawing([R("R3", 18, 0)], [[12, 0, 16, 0]]));
  });
  test.each(EXAMPLES.map((e) => [e.drawing.title, normalise(e.drawing)] as const))("%s: a copy is connected like the original, and to nothing else", (_, d) => {
    const { drawing: twice, group, joined: byLabel } = pasteText(d, copyGroup(d, groupOf(d, everyName(d), d.wires.map((_, i) => i))));
    const names = everyName(d), original = new Set(names), renamed = new Map(group.parts.map((name, i) => [name, names[i]!]));
    expect(new Set(everyName(twice)).size).toBe(2 * names.length);
    expect(joined(twice, (n) => (original.has(n) ? n : undefined))).toEqual(joined(d));
    expect(joined(twice, (n) => renamed.get(n))).toEqual(joined(d));
    expect(twice.parts.slice(names.length).map((p) => [p.kind, p.rot, p.value])).toEqual(d.parts.map((p) => [p.kind, p.rot, p.value]));
    // Ground and labels join by name. Without them the two have no net in common.
    if (!byLabel) for (const set of joined(twice)) {
      const sides = new Set(set.split(" ").map((pin) => original.has(pin.split(".")[0]!)));
      if (!/\bG\d+\./.test(set)) expect(sides.size, set).toBe(1);
    }
    expect(wiresOf(twice, group)).toHaveLength(d.wires.length);
    expect(parseFile(serialise(twice))).toEqual(twice);
  });
  test("a copy goes where it is wanted, if there is room", () => {
    const d = drawing([R("R1", 2, 0)]), text = copyGroup(d, groupOf(d, ["R1"]));
    expect(pasteText(d, text, [20, 10]).drawing.parts[1]).toEqual({ ...R("R2", 20, 10) });
    expect(pasteText(d, text, [2, 0]).drawing.parts[1]).not.toMatchObject({ x: 2, y: 0 });
  });
  test("labels keep their names, and say that they join", () => {
    const d = drawing([R("R1", 2, 0), label("NL1", "CLK", 4, 0)]), text = copyGroup(d, groupOf(d, everyName(d)));
    const { drawing: twice, joined: byLabel } = pasteText(d, text);
    expect(byLabel).toBe(true);
    expect(toNetlist(twice)).toBe("R1 n1 CLK 1k\nR2 n3 CLK 1k\n.end\n");
    expect(pasteText(EMPTY, text).joined).toBe(false);
  });
  test("other text is refused", () => {
    for (const text of ["hello", "", "{}", serialise(EMPTY)]) expect(() => pasteText(EMPTY, text)).toThrow(BadFile);
  });
  test("a crowded drawing still has room somewhere", () => {
    const parts = Array.from({ length: 900 }, (_, i) => R(`R${i + 1}`, 5 * (i % 30), 2 * Math.floor(i / 30)));
    const d = drawing(parts), { drawing: next } = pasteText(d, copyGroup(d, groupOf(d, ["R1"])), [70, 30]), [last] = next.parts.slice(-1);
    expect(spanOf([last!], [])).toBeDefined();
    expect(joined(next).filter((s) => s.includes("R901"))).toEqual(["R901.0", "R901.1"]);
    expect(() => pasteText(d, copyGroup(d, groupOf(d, parts.slice(0, 101).map((p) => p.name))))).toThrow("too many");
  });
});
