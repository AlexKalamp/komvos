// The steps on paper: what is copied says the same as the screen, every line is true, and the end is the solver's answer.
import { readFileSync } from "node:fs";
import { beforeAll, describe, expect, test } from "vitest";
import { normalise } from "../src/circuit/drawing";
import { EXAMPLES } from "../src/circuit/examples";
import { sweepEnds } from "../src/circuit/file";
import { toNetlist } from "../src/circuit/netlist";
import { parseValue } from "../src/circuit/value";
import type { Mode } from "../src/equations";
import { type Line, latexText, lineToTree, linesToLatex, toLatex } from "../src/maths/notation";
import { type Step, makeSteps, stepsToLatex } from "../src/maths/steps";
import type { Equations } from "../src/protocol";
import createKomvos, { type MainModule } from "../src/wasm/komvos.mjs";
import { type Atom, type Complex, type Value, evaluate, readLatex, readTree } from "./read-maths";

let komvos: MainModule;
beforeAll(async () => { komvos = await createKomvos({ wasmBinary: readFileSync(new URL("../src/wasm/komvos.wasm", import.meta.url)) }); });

function work(netlist: string, mode: Mode = "dc", at = 0, stop = 0, steady = false): { e: Equations; steps: Step[]; mode: Mode; at: number; netlist: string } {
  const e = mode === "dc" ? komvos.explainDc(netlist, 0, 0) : mode === "ac" ? komvos.explainAc(netlist, at, 0) : komvos.explainTransient(netlist, stop, steady, at, 0);
  expect(e.status, e.diagnostics.map((d) => d.message).join()).not.toBe("failed");
  return { e, steps: makeSteps(e, mode, netlist, at), mode, at, netlist };
}
const titles = (steps: readonly Step[]) => steps.map((s) => s.title);
const latex = (steps: readonly Step[], title: string) => steps.find((s) => s.title.startsWith(title))!.lines.map((l) => l.sides.map(toLatex).join(" = "));

/** Checks every line, and returns how many of them had numbers to compare. */
function check({ e, steps, at, netlist, mode }: ReturnType<typeof work>, floor = 1e-15): number {
  const n = e.names.length, letters = new Map<string, Complex>([["j", [0, 1]], ["e", [Math.E, 0]], ["ω", [2 * Math.PI * at, 0]]]);
  const set = (name: string, v: number | undefined) => { if (v !== undefined) letters.set(name, [v, 0]); };
  e.names.forEach((name, i) => letters.set(`${e.isVoltage[i] === 1 ? "V" : "I"}_${name.replace(/_/g, e.isVoltage[i] === 1 ? "_" : ",")}`, [e.solution[2 * i]!, e.solution[2 * i + 1]!]));
  for (const line of netlist.split("\n")) {
    const [name = "", , , value = "", ...more] = line.split(" ");
    if (/^[RCL]/.test(name)) set(`${name[0]}_${name.slice(1).replace(/_/g, ",")}`, parseValue(value));
    for (const word of more) if (word.startsWith("RS=")) set(`R_${name.replace(/_/g, ",")}`, parseValue(word.slice(3)));
    const i = e.names.indexOf(name);
    if (name[0] === "S") set(`R_${name}`, -e.entryValues[2 * e.entryParts.findIndex((p, k) => p === name && e.entryRows[k] === i && e.entryColumns[k] === i)]!);
    if (/^[VI]/.test(name)) { // whatever the solver took it for
      const k = e.entryParts.findIndex((p, i) => p === name && e.entryColumns[i] === n);
      const sign = name[0] === "V" || k < 0 || e.names[e.entryRows[k]!] === line.split(" ")[2] ? 1 : -1;
      letters.set(`${name[0]}_${name.slice(1)}`, k < 0 ? [0, 0] : [sign * e.entryValues[2 * k]!, sign * e.entryValues[2 * k + 1]!]);
    }
  }
  // What the solver's lines say a part takes out of a node.
  const taken = (part: string, node: string): Complex => e.entryParts.reduce<Complex>((sum, p, k) => {
    if (p !== part || e.names[e.entryRows[k]!] !== node) return sum;
    const c = e.entryColumns[k]!, [a, b] = [e.entryValues[2 * k]!, e.entryValues[2 * k + 1]!], [x, y] = c === n ? [-1, 0] : [e.solution[2 * c]!, e.solution[2 * c + 1]!];
    return [sum[0] + a * x - b * y, sum[1] + a * y + b * x];
  }, [0, 0]);
  for (const line of netlist.split("\n")) {
    const [name = "", ...nodes] = line.split(" "), ends = name[0] === "M" ? "DGS" : "CBE";
    if (/^[QM]/.test(name) && nodes.includes("0")) {
      const all = [...new Set(nodes.slice(0, 3))].filter((x) => x !== "0").map((x) => taken(name, x));
      letters.set(`I_${[...ends].filter((_, i) => nodes[i] === "0").join("+")},${name}`, [-all.reduce((t, v) => t + v[0], 0), -all.reduce((t, v) => t + v[1], 0)]);
    }
    if (name[0] === "K") set(`M_${name}`, parseValue(nodes[2]!)! * Math.sqrt(letters.get(`L_${nodes[0]!.slice(1).replace("_", ",")}`)![0] * letters.get(`L_${nodes[1]!.slice(1).replace("_", ",")}`)![0]));
    if (/^[QM]/.test(name)) for (const node of new Set(nodes.slice(0, 3).filter((x) => x !== "0")))
      letters.set(`I_${[...ends].filter((_, i) => nodes[i] === node).join("+")},${name}`, taken(name, node));
    if (name[0] === "D") letters.set(`I_${name}`, nodes[0] !== "0" ? taken(name, nodes[0]!) : taken(name, e.names.includes(`${name}.rs`) ? `${name}.rs` : nodes[1]!).map((v) => -v) as Complex);
  }
  e.names.forEach((name, i) => {
    const rout = name[0] === "X" && new RegExp(`^\\.model ${netlist.split("\n").find((l) => l.startsWith(`${name.slice(0, -3)} `))?.split(" ").at(-1)} .*ROUT=([^ )]+)`, "m").exec(netlist);
    if (rout) set(`R_${name.slice(0, -3)}`, parseValue(rout[1]!));
    else if (name.endsWith(".rs")) set(`R_${name.slice(0, -3).replace("_", ",")}`, 1 / e.entryValues[2 * e.entryParts.findIndex((p, k) => p === name && e.entryRows[k] === i && e.entryColumns[k] === i)]!);
  });
  const device = (name: string) => netlist.split("\n").find((l) => l.startsWith(`${name} `))!.split(" ").slice(1, 4).map((node): Complex => letters.get(`V_${node}`) ?? [0, 0]);
  let compared = 0;
  for (const step of steps) for (const line of ordered(step)) {
    if (/^X/.test(line.label ?? "")) device(line.label!).forEach((v, i) => letters.set(`V_${["+", "−", "out"][i]},${line.label}`, v));
    const sides = line.sides.map((side): Atom[] => {
      const copied = readLatex(toLatex(side));
      expect(copied, "the copy and the screen").toEqual(readTree(lineToTree({ sides: [side] })));
      return copied;
    });
    const words = `${step.title}: ${line.label ?? ""} ${line.sides.map(toLatex).join(" = ")}`;
    if (sides.length === 1) continue; // the list of unknowns
    const cells = (a: Atom | undefined) => (a?.[0] === "matrix" ? a[1].map((r) => r.map((c) => evaluate(c, letters)!)) : undefined);
    if (words.startsWith("Collect the terms in a matrix") && sides[1]!.length === 1 && (cells(sides[1]![0]) || words.endsWith("A x = b"))) {
      const [m, x, b] = step.lines.slice(-3).map((l) => cells(readLatex(toLatex(l.sides[1]!))[0])!);
      for (const [i, r] of m!.entries()) {
        const [re, im, size] = r.reduce(([re, im, size], { v: [p, q], size: s }, k) => {
          const [y, z] = x![k]![0]!.v;
          return [re + p * y - q * z, im + p * z + q * y, size + s * Math.hypot(y, z)] as const;
        }, [0, 0, 0] as readonly [number, number, number]);
        expect(Math.hypot(re - b![i]![0]!.v[0], im - b![i]![0]!.v[1]), words).toBeLessThanOrEqual(2e-4 * size + floor);
      }
      ++compared;
      continue;
    }
    // A lone letter that stands for nothing yet gets its value here. Curves share the letters of their models.
    const [left] = sides, own = left!.length === 1 && left![0]![0] === "symbol" ? `${left![0]![1]}${left![0]![2] && `_${left![0]![2]}`}` : undefined;
    const values = sides.map((s) => evaluate(s, letters));
    const model = own !== undefined && /^(I_S|I_BV|I_KF|q_B|I_max|V_BV|N|β_.|K_P|V_TO|λ|V_[A-Z]{2})$/.test(own);
    if (own !== undefined && (model || !letters.has(own))) {
      const value = values.slice(1).findLast((v) => v !== undefined);
      if (value) letters.set(own, value.v);
      if (model) continue;
      values[0] = value;
    }
    const known = values.filter((v): v is Value => v !== undefined);
    for (const v of known.slice(1)) {
      // Five digits of every number were shown.
      const error = Math.hypot(v.v[0] - known[0]!.v[0], v.v[1] - known[0]!.v[1]);
      // A curve leaves out the leak of 1 pS that the solver adds, and in a transient what charges the part.
      const curve = step.title.startsWith("Replace each curve") && line.label !== "the line";
      if (curve && mode === "transient") continue;
      expect(error, words).toBeLessThanOrEqual(2e-4 * (v.size + known[0]!.size) + (curve ? 1e-10 : line.about ? 10 * floor : floor));
      ++compared;
    }
    if (known.length < 2 && !line.sides.some((s) => toLatex(s).includes("old")) && line.sides.length > 1) skipped.push(words);
  }
  return compared;
}
const skipped: string[] = [];
/** The numbers of a model come after the curve that they belong to. Put them first. */
function ordered(step: Step): Line[] {
  if (!step.title.startsWith("Replace each curve by a straight")) return [...step.lines];
  const out: Line[] = [], waiting: Line[] = [];
  for (const line of step.lines) {
    const left = toLatex(line.sides[0]!);
    if (left.startsWith("q_")) waiting.unshift(line);
    else if (/^(- )?I_\{\\mathrm\{.*\d\}\}$/.test(left) && line.label !== "the line") waiting.push(line);
    else if (line.label === "the line") out.push(...waiting.splice(0), line);
    else out.push(line);
  }
  // The same for the slope and start of a line.
  const lines = [...out, ...waiting], late = (l: Line) => l.label === "the line" && toLatex(l.sides[1]!).startsWith("g_");
  return [...lines.filter((l) => !late(l)), ...lines.filter(late)];
}

const DIVIDER = "V1 n1 0 10\nR1 n1 n2 1k\nR2 n2 0 3k\n.end\n";

describe("on paper", () => {
  test("a voltage divider, from its equations to its formula", () => {
    const w = work(DIVIDER);
    expect(titles(w.steps)).toEqual(["Name the unknowns", "Write one equation for each node, and one for each source", "Put in the numbers", "Collect the terms", "Solve it",
      "All answers", "Check", "The general formula"]);
    expect(latex(w.steps, "Write")[1]).toBe("\\frac{V_{\\mathrm{n2}} - V_{\\mathrm{n1}}}{R_{1}} + \\frac{V_{\\mathrm{n2}}}{R_{2}} = 0");
    expect(latex(w.steps, "Put")[2]).toBe("\\frac{V_{\\mathrm{n2}} - 10\\,\\mathrm{V}}{1\\,\\mathrm{k\\Omega}} + \\frac{V_{\\mathrm{n2}}}{3\\,\\mathrm{k\\Omega}} = 0");
    expect(latex(w.steps, "Collect")).toEqual(["1.3333\\,\\mathrm{mS} \\cdot V_{\\mathrm{n2}} = 10\\,\\mathrm{mA}"]);
    expect(latex(w.steps, "Solve")[0]).toContain("= 7.5\\,\\mathrm{V}");
    expect(latex(w.steps, "The general")).toEqual(["\\frac{V_{\\mathrm{n2}}}{V_{1}} = \\frac{R_{2}}{R_{1} + R_{2}}"]);
    expect(check(w)).toBeGreaterThan(8);
  });
  test.each([
    ["low-pass", "V1 n1 0 0 AC 1\nR1 n1 n2 1k\nC1 n2 0 100n\n", "\\frac{1}{1 + \\mathrm{j} \\omega R_{1} C_{1}}"],
    ["high-pass", "V1 n1 0 0 AC 1\nC1 n1 n2 100n\nR1 n2 0 1k\n", "\\frac{\\mathrm{j} \\omega R_{1} C_{1}}{1 + \\mathrm{j} \\omega R_{1} C_{1}}"],
    ["resonance", "V1 n1 0 0 AC 1\nR1 n1 n2 100\nL1 n2 n3 10m\nC1 n3 0 1u\n", "\\frac{1}{1 + \\mathrm{j} \\omega R_{1} C_{1} - \\omega^{2} L_{1} C_{1}}"],
  ])("the formula of a %s filter", (_, netlist, formula) => {
    const w = work(netlist, "ac", 1234);
    expect(latex(w.steps, "The general").at(-1)!.split(" = ")[1]).toBe(formula);
    check(w);
  });
  test("formulas cancel what has nothing to do with the voltage", () => {
    // Two dividers side by side, and a part that goes nowhere.
    const w = work("V1 n1 0 10\nR1 n1 n2 1k\nR2 n2 0 3k\nR3 n1 n3 1k\nR4 n3 0 2k\nR5 n3 n4 1k\n");
    expect(latex(w.steps, "The general").map((l) => l.split(" = ")[1])).toEqual(["\\frac{R_{2}}{R_{1} + R_{2}}", "\\frac{R_{4}}{R_{3} + R_{4}}", "\\frac{R_{4}}{R_{3} + R_{4}}"]);
    check(w);
  });
  test("two sources, one of them a current source", () => {
    const w = work("V1 n1 0 10\nR1 n1 n2 1k\nR2 n2 0 3k\nI1 0 n2 2m\n");
    expect(latex(w.steps, "The general")).toEqual(["V_{\\mathrm{n2}} = \\frac{R_{1} R_{2} I_{1} + R_{2} V_{1}}{R_{1} + R_{2}}"]);
    check(w);
  });
  test("a source between two nodes: their equations are added", () => {
    const w = work("I1 0 n1 1m\nR1 n1 0 1k\nV1 n1 n2 5\nR2 n2 0 2k\n");
    expect(w.steps.find((s) => s.title === "Collect the terms")!.text).toContain("adding their equations removes it");
    expect(titles(w.steps)).toContain("The general formula");
    check(w);
  });
  test("every kind of part in every analysis", () => {
    const model = ".model DX D(IS=10f N=1.5)\n.model DZ D(IS=10f N=1 BV=5.1 IBV=5m RS=5)\n.model QN NPN(IS=10f BF=100 BR=2)\n.model QP PNP(IS=10f BF=80 BR=1)\n.model QE NPN(IS=10f BF=100 BR=2 VAF=60)\n.model QK NPN(IS=10f BF=100 BR=2 IKF=5m)\n.model QB PNP(IS=10f BF=80 BR=1 VAF=30 IKF=20m)\n.model MN NMOS(VTO=2 KP=0.1 LAMBDA=0.01)\n.model MP PMOS(VTO=-2 KP=0.1 LAMBDA=0)\n.model AMP OPAMP(GAIN=100k LOW=-12 HIGH=15)\n.model REAL OPAMP(GAIN=100k LOW=-12 HIGH=15 GBW=1meg SR=500k ROUT=75 IMAX=25m VOS=2m)\n.model WEAK OPAMP(GAIN=100k LOW=-12 HIGH=15 ROUT=75)\n";
    const circuits: [string, string][] = [
      ["diode", "V1 n1 0 5 AC 1\nR1 n1 n2 1k\nD1 n2 0 DX\n"], ["diode upside down", "V1 n1 0 5 AC 1\nD1 n1 n2 DX\nR1 n2 0 1k\n"],
      ["zener", "V1 n1 0 12 AC 1\nR1 n1 n2 1k\nD1 0 n2 DZ\n"],
      ["npn", "V1 n1 0 12\nV2 n5 0 0 AC 1\nC1 n5 n2 1u\nR1 n1 n2 100k\nR2 n2 0 20k\nR3 n1 n3 1k\nR4 n4 0 1k\nQ1 n3 n2 n4 QN\n"],
      ["pnp", "V1 n1 0 12 AC 1\nR1 n2 0 200k\nR3 n3 0 1k\nQ1 n3 n2 n1 QP\n"], ["Early effect", "V1 n1 0 12 AC 1\nR1 n1 n2 470k\nR3 n1 n3 1k\nQ1 n3 n2 0 QE\n"], ["gain that falls", "V1 n1 0 12 AC 1\nR1 n1 n2 47k\nR3 n1 n3 1k\nQ1 n3 n2 0 QK\n"],
      ["both, in a PNP", "V1 n1 0 12 AC 1\nR1 n2 0 100k\nR3 n3 0 220\nQ1 n3 n2 n1 QB\n"], ["transistor as a diode", "V1 n1 0 5 AC 1\nR1 n1 n2 1k\nQ1 n2 n2 0 QN\n"],
      ["nmos", "V1 n1 0 12\nV2 n2 0 3 AC 1\nR1 n1 n3 1k\nM1 n3 n2 0 0 MN\n"], ["nmos, linear", "V1 n1 0 12\nV2 n2 0 5 AC 1\nR1 n1 n3 1k\nM1 n3 n2 0 0 MN\n"],
      ["nmos, turned round", "V1 n1 0 12\nV2 n2 0 5 AC 1\nR1 n1 n3 1k\nM1 0 n2 n3 n3 MN\n"], ["nmos, off", "V1 n1 0 12\nV2 n2 0 1 AC 1\nR1 n1 n3 1k\nM1 n3 n2 0 0 MN\n"],
      ["pmos", "V1 n1 0 12\nV2 n2 0 9 AC 1\nR1 n3 0 100\nM1 n3 n2 n1 n1 MP\n"],
      ["inverting op-amp", "V1 n1 0 1 AC 1\nR1 n1 n2 1k\nR2 n2 n3 10k\nX1 0 n2 n3 AMP\n"], ["follower", "V1 n1 0 1 AC 1\nR1 n1 n2 1k\nX1 n2 n3 n3 AMP\nR2 n3 0 1k\n"],
      ["real op-amp", "V1 n1 0 1 AC 1\nR1 n1 n2 1k\nR2 n2 n3 10k\nX1 0 n2 n3 REAL\nR3 n3 0 2k\n"], ["real follower", "V1 n1 0 1 AC 1\nX1 n1 n3 n3 REAL\nR3 n3 0 2k\n"],
      ["real op-amp at its largest current", "V1 n1 0 1 AC 1\nX1 n1 0 n2 REAL\nR1 n2 0 100\n"], ["op-amp with only an output resistance", "V1 n1 0 1 AC 1\nX1 n1 n3 n3 WEAK\nR1 n3 0 1k\n"],
      ["op-amp at its limit", "V1 n1 0 1 AC 1\nX1 n1 0 n2 AMP\nR1 n2 0 1k\n"],
      ["coil and capacitor", "V1 n1 0 5 AC 1\nR1 n1 n2 10\nL1 n2 n3 1m RS=2\nC1 n3 0 1u\nR2 n3 0 50\n"],
      ["transformer", "V1 n1 0 SIN(0 5 1k) AC 1\nR1 n1 n2 10\nLT1_1 n2 0 10m\nLT1_2 n3 0 1m\nKT1 LT1_1 LT1_2 0.99\nR2 n3 0 8\n"],
      ["switches", "V1 n1 0 5 AC 1\nS1 n1 n2 CLOSED\nR1 n2 n3 1k\nS2 n3 0 OPEN\nR2 n3 0 1k\n"],
      ["ammeter", "V1 n1 0 5 AC 1\nVAM1 n1 n2 0\nR1 n2 n3 1k\nVAM2 n3 0 0\n"],
    ];
    for (const [name, lines] of circuits) for (const mode of ["dc", "ac", "transient"] as const) {
      const w = work(lines + model + ".end\n", mode, mode === "ac" ? 1000 : 2.3e-4, 1e-3);
      expect(check(w), `${name}, ${mode}`).toBeGreaterThan(5);
      expect(titles(w.steps), `${name}, ${mode}`).toContain("All answers");
      expect(w.steps.some((s) => s.note?.includes("rounding would spoil")), `${name}, ${mode}: ${titles(w.steps)}`).toBe(false);
    }
  });
  test("what a capacitor and a coil remember", () => {
    for (const steady of [false, true]) check(work("V1 n1 0 PULSE(0 5 0 1u 1u 1m 2m)\nR1 n1 n2 1k\nC1 n2 n3 1u IC=1\nR2 n3 0 1k\nL1 n3 0 1m\n", "transient", 3e-4, 1e-3, steady));
    // At the first step a capacitor of 1 uF at 1 V.
    const { e, steps } = work("V1 n1 0 5\nR1 n1 n2 1k\nC1 n2 0 1u IC=1\n", "transient", 0, 1e-3);
    expect(e.time).toBe(0);
    expect(titles(steps)).toContain("All answers");
  });
  test("more than four equations: a matrix", () => {
    const w = work(`V1 n0 0 10\n${Array.from({ length: 6 }, (_, i) => `R${i + 1} n${i} n${i + 1} 1k`).join("\n")}\nR9 n6 0 1k\n`);
    expect(titles(w.steps)).toContain("Collect the terms in a matrix");
    expect(titles(w.steps).some((t) => t.startsWith("Eliminate"))).toBe(false);
    expect(titles(w.steps)).not.toContain("The general formula");
    check(w);
  });
  test("four equations by hand", () => {
    const w = work(`V1 n0 0 10\n${Array.from({ length: 4 }, (_, i) => `R${i + 1} n${i} n${i + 1} ${i + 1}k`).join("\n")}\nR9 n4 0 1k\nR8 n1 n3 2k\n`);
    expect(titles(w.steps).filter((t) => t.startsWith("Eliminate"))).toHaveLength(3);
    check(w);
  });
  test("random circuits: true steps, and a right formula for every node", () => {
    let seed = 7, formulas = 0, worked = 0, spoilt = 0;
    const random = () => (seed = (seed * 48271) % 2147483647) / 2147483647, pick = <T,>(all: readonly T[]) => all[Math.floor(random() * all.length)]!;
    const value = (scale: string[]) => `${(1 + 8 * random()).toFixed(1)}${pick(scale)}`;
    for (let round = 0; round < 600; ++round) {
      const nodes = ["0", ...Array.from({ length: 2 + Math.floor(random() * 4) }, (_, i) => `n${i + 1}`)], lines = [`V1 n1 0 ${value([""])} AC 1`];
      const count: Record<string, number> = { V: 1 };
      const place = (letter: string, a: string, b: string, text: string) => lines.push(`${letter}${count[letter] = (count[letter] ?? 0) + 1} ${a} ${b} ${text}`);
      const curved = random() < 0.3;
      nodes.forEach((node, i) => { if (i > 1) place("R", nodes[Math.floor(random() * i)]!, node, value(["", "k"])); });
      for (let i = 0; i < 1 + random() * 5; ++i) {
        const a = pick(nodes), b = pick(nodes.filter((x) => x !== a)), kind = pick(["R", "R", "C", "L", "I", "V", "S", ...(curved ? ["D", "X", "Q", "M"] : [])]);
        if (kind === "R") place("R", a, b, value(["", "k"]));
        if (kind === "C") place("C", a, b, value(["n", "u"]));
        if (kind === "L") { place("R", a, `m${i}`, value([""])); place("L", `m${i}`, b, value(["u", "m"])); }
        if (kind === "I") place("I", a, b, `${value(["u", "m"])} AC 1m`);
        if (kind === "V") { place("V", a, `m${i}`, `${value([""])} AC 1 90`); place("R", `m${i}`, b, value(["k"])); }
        if (kind === "S") place("S", a, b, pick(["OPEN", "CLOSED"]));
        if (kind === "D") place("D", a, b, "DX");
        if (kind === "X") place("X", a, b, `${pick(nodes.slice(2))} AMP`);
        if (kind === "Q") place("Q", a, b, `${pick(nodes)} QN`);
        if (kind === "M") { const s = pick(nodes); place("M", a, b, `${s} ${s} MN`); }
      }
      const netlist = `${lines.join("\n")}\n.model DX D(IS=10f N=1)\n.model QN NPN(IS=10f BF=100 BR=1)\n.model MN NMOS(VTO=2 KP=0.1 LAMBDA=0)\n.model AMP OPAMP(GAIN=100k LOW=-15 HIGH=15)\n`;
      for (const mode of ["dc", "ac", "transient"] as const) {
        const e = mode === "dc" ? komvos.explainDc(netlist, 0, 0) : mode === "ac" ? komvos.explainAc(netlist, 5000, 0) : komvos.explainTransient(netlist, 1e-3, false, 4e-4, 0);
        if (e.status !== "solved" || !e.readable) continue;
        const steps = makeSteps(e, mode, netlist, 5000);
        try { check({ e, steps, mode, at: 5000, netlist }, 2e-13); } catch (error) { throw new Error(`${mode} of\n${netlist}\n${(error as Error).message}`); }
        ++worked;
        if (steps.some((s) => s.note?.includes("rounding would spoil"))) ++spoilt;
        const collected = steps.find((s) => s.title === "Collect the terms"), general = steps.find((s) => s.title === "The general formula");
        if (mode === "transient" || !collected || /^[DQMX]/m.test(netlist.replace(/^\.model.*$/gm, ""))) continue;
        const free = e.names.filter((_, i) => e.isVoltage[i] === 1).length - steps.find((s) => s.title === "Put in the numbers")!.lines.filter((l) => l.sides[0]!.kind === "symbol" && l.sides[0]!.base === "V").length;
        const long = /of (.*) (?:is|are) too long/.exec(general?.note ?? "")?.[1]!.match(/V\(/g)?.length ?? 0;
        if (general) expect(general.lines.length + long, `${mode} of\n${netlist}`).toBe(free);
        formulas += general?.lines.length ?? 0;
      }
    }
    if (process.env.STATS) process.stderr.write(`${worked} worked out, ${spoilt} left out for rounding, ${formulas} formulas\n`);
    expect(worked).toBeGreaterThan(1000);
    expect(spoilt).toBeLessThan(worked / 20);
    expect(formulas).toBeGreaterThan(300);
  }, 60_000); // 1,700 analyses take about 3 s, and longer on a busy computer
  test("too many equations: no steps", () => {
    expect(work(`V1 n0 0 1\n${Array.from({ length: 20 }, (_, i) => `R${i} n${i} n${i + 1} 1k`).join("\n")}\nRL n20 0 1k\n`).steps).toEqual([]);
  });
  test.each(EXAMPLES.filter((e) => !e.source.startsWith("errors/") && e.drawing.analysis.sweep?.on !== true))("$source", ({ drawing }) => {
    const { type, stop, from, to, start } = drawing.analysis, netlist = toNetlist(normalise(drawing));
    for (const share of type === "transient" ? [0, 0.31, 1] : [0.5]) {
      const w = work(netlist, type, type === "ac" ? Math.sqrt(sweepEnds(from, to).reduce((a, b) => a * b)) : share * (parseValue(stop) ?? 0), parseValue(stop) ?? 0, start === "steady");
      if (w.steps.length === 0) return void expect(w.e.names.length).toBeGreaterThan(12);
      expect(check(w)).toBeGreaterThan(3);
      const spoilt = w.steps.find((s) => s.note?.includes("rounding would spoil"));
      if (spoilt) refused.push(`${drawing.title} at ${share}: ${w.steps.find((s) => s.title === "All answers")!.lines.map((l) => l.sides.map(toLatex).join(" = "))}`);
    }
  });
  const refused: string[] = [];
  test("nearly every example can be worked out by hand", () => { expect(refused).toEqual([]); });
  test("lines that could not be checked", () => { expect([...new Set(skipped)]).toEqual([]); });
});

describe("LaTeX", () => {
  test("words are made harmless", () => {
    expect(latexText("50% of R_1 & {5 µF} \\ #1 at -45°")).toBe("50\\% of R\\_1 \\& \\{5 $\\mu$F\\} \\textbackslash{} \\#1 at -45$^\\circ$");
  });
  test("lines are aligned at their first equals sign", () => {
    const w = work(DIVIDER), lines: readonly Line[] = w.steps.find((s) => s.title === "Collect the terms")!.lines;
    expect(linesToLatex(lines)).toBe("\\[\n\\begin{aligned}\n1.3333\\,\\mathrm{mS} \\cdot V_{\\mathrm{n2}} &= 10\\,\\mathrm{mA}\n\\end{aligned}\n\\]");
  });
  test("the whole solution has only plain characters, and closes what it opens", () => {
    for (const { drawing } of EXAMPLES.filter((e) => e.drawing.analysis.type === "dc" && !e.source.startsWith("errors/"))) {
      const text = stepsToLatex(work(toNetlist(normalise(drawing))).steps, drawing.title);
      expect(text).toMatch(/^[\x20-\x7e\n]*$/);
      expect(text.match(/\\begin/g)?.length).toBe(text.match(/\\end/g)?.length);
      expect(text.replace(/\\[{}]/g, "").match(/\{/g)?.length).toBe(text.replace(/\\[{}]/g, "").match(/\}/g)?.length);
    }
  });
});
