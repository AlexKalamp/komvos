// Takes the solver's equations and works them out the way one would on paper. Every number starts from what the solver
// used, and the result is compared with its answer. If rounding spoils the work on paper, it is not shown.
//
// Currents count as positive when they leave a node, as in the solver's own equations.
import type { Mode } from "../equations";
import type { Equations } from "../protocol";
import { parseValue } from "../circuit/value";
import { type Branch, type Source, asEquation, formulas, tooLong } from "./formula";
import { type Complex, type Line, type Maths, type Term, J, OMEGA, amount, brackets, factor, flip, fraction, latexText, linesToLatex, minus, plus, polar, power,
  quantity, row, sign, size, sum, symbol } from "./notation";

export interface Step {
  readonly title: string;
  readonly text: string;
  readonly lines: readonly Line[];
  /** Below the lines. */
  readonly note?: string;
}

/** Solve by hand up to this many equations. */
const MOST_BY_HAND = 4;
/** What matters less than this to an equation is left out of the picture, but not of the work. */
const UNSEEN = 1e-7;

// ---- Complex numbers

const add = (a: Complex, b: Complex): Complex => {
  const c: Complex = [a[0] + b[0], a[1] + b[1]];
  // What is left when two equal numbers cancel is only rounding.
  return size(c) <= 1e-14 * (size(a) + size(b)) ? [0, 0] : c;
};
const times = ([a, b]: Complex, [c, d]: Complex): Complex => [a * c - b * d, a * d + b * c];
const over = (a: Complex, [c, d]: Complex): Complex => times(a, [c / (c * c + d * d), -d / (c * c + d * d)]);
const negative = ([a, b]: Complex): Complex => [-a || 0, -b || 0];
const ZERO: Complex = [0, 0], ONE: Complex = [1, 0];

/** Numbers times unknowns, plus a constant. */
interface Linear { readonly of: ReadonlyMap<number, Complex>; readonly constant: Complex }
const plusLinear = (a: Linear, b: Linear, by: Complex): Linear => {
  const of = new Map(a.of);
  for (const [k, v] of b.of) {
    const c = add(of.get(k) ?? ZERO, times(by, v));
    if (size(c) === 0) of.delete(k); else of.set(k, c);
  }
  return { of, constant: add(a.constant, times(by, b.constant)) };
};
/** Puts an expression in the place of an unknown. */
const replace = (a: Linear, k: number, by: Linear): Linear => {
  const c = a.of.get(k);
  if (!c) return a;
  const of = new Map(a.of);
  of.delete(k);
  return plusLinear({ of, constant: a.constant }, by, c);
};

// ---- Names

/** The resistance of a switch is called R with S1, or it would look like that of R1. "U1.q" is the output of a chip, and
 *  "U1.top" a resistor inside a timer.
 *  "RP1_1" is one half of a potentiometer, "LT1_1" a coil of a transformer, "D1.rs" the resistance inside D1. That
 *  of an op-amp lies at its output. */
function letter(part: string): Maths {
  const inside = part.endsWith(".rs");
  if ((part[0] === "S" || part[0] === "U") && !inside) return symbol("R", part);
  return symbol(inside ? "R" : part[0]!, (inside ? part.slice(0, -3) : part.slice(1)).replace(/_/g, ","));
}
const list = (names: readonly string[]): string => (names.length < 2 ? names.join("") : `${names.slice(0, -1).join(", ")} and ${names.at(-1)}`);

/** Words and numbers of the netlist: the nodes of each part, and the numbers of its model. */
interface Device { readonly nodes: readonly string[]; readonly type: string; readonly numbers: Readonly<Record<string, number>> }
function readDevices(netlist: string, names: readonly string[]): Map<string, Device> {
  const lines = netlist.split("\n").map((l) => l.trim().split(/\s+/)), out = new Map<string, Device>();
  const models = new Map(lines.filter(([w]) => w?.toLowerCase() === ".model").map(([, name, ...rest]) => {
    const [, type = "", inside = ""] = /^(\w+)\s*\(([^)]*)\)/.exec(rest.join(" ")) ?? [];
    return [name!, { type: type.toUpperCase(), numbers: Object.fromEntries(inside.split(/\s+/).map((p) => p.split("=")).map(([k, v]) => [k!.toUpperCase(), parseValue(v ?? "") ?? NaN])) }];
  }));
  for (const [name = "", ...words] of lines) {
    const count = { D: 2, C: 2, L: 2, Q: 3, M: 3, X: 3 }[name[0] ?? ""];
    if (!count) continue;
    const nodes = words.slice(0, count);
    const model = models.get(words.at(-1)!) ?? { type: "", numbers: {} }, inside = `${name}.rs`;
    if (names.includes(inside)) {
      if (name[0] === "X") out.set(inside, { nodes: [inside, nodes[2]!], ...model });
      nodes[name[0] === "X" ? 2 : 1] = inside;
    }
    out.set(name, { nodes, ...model });
  }
  return out;
}

// ---- The work

export function makeSteps(e: Equations, wanted: Mode, netlist: string, frequency = 0): Step[] {
  if (!e.readable) return [];
  // The start of a transient can be the DC answer.
  const mode: Mode = wanted === "transient" && e.step === 0 ? "dc" : wanted;
  const n = e.names.length, omega = 2 * Math.PI * frequency, devices = readDevices(netlist, e.names);
  const isNode = (i: number) => e.isVoltage[i] === 1;
  const solution = e.names.map((_, i): Complex => [e.solution[2 * i]!, e.solution[2 * i + 1]!]);
  // Below a microvolt a circuit without any voltage would be judged by its rounding.
  const highest = Math.max(...solution.filter((_, i) => isNode(i)).map(size), 1e-6);
  const unknown = (i: number): Maths => isNode(i) ? symbol("V", e.names[i]!) : symbol("I", e.names[i]!.replace(/_/g, ","));
  const plainName = (i: number) => `${isNode(i) ? "V" : "I"}(${e.names[i]})`;
  const nodes = e.names.flatMap((_, i) => (isNode(i) ? [i] : [])), currents = e.names.flatMap((_, i) => (isNode(i) ? [] : [i]));

  // Entries by part, row and column.
  const entries = new Map<string, Map<string, Complex>>();
  e.entryParts.forEach((part, k) => {
    const of = entries.get(part) ?? new Map<string, Complex>(), at = `${e.entryRows[k]},${e.entryColumns[k]}`;
    of.set(at, add(of.get(at) ?? ZERO, [e.entryValues[2 * k]!, e.entryValues[2 * k + 1]!]));
    entries.set(part, of);
  });
  const entry = (part: string, r: number, c: number): Complex => entries.get(part)?.get(`${r},${c}`) ?? ZERO;
  const parts = [...entries.keys()];
  /** The output of an op-amp whose current has a limit follows a curve, like a diode. Without one it is a resistor. */
  const limited = (part: string) => part[0] === "X" && part.endsWith(".rs") && (devices.get(part)?.numbers.IMAX ?? 0) > 0;
  /** What a curve between two ends is called in its symbols. */
  const curveName = (part: string) => part.replace(/\.rs$/, "");
  const rowOf = (part: string): number | undefined => currents.find((i) => e.names[i] === part);
  /** Whole rows as "sum of numbers times unknowns, less the known side, is zero". */
  const rows = e.names.map((_, r): Linear => {
    let all: Linear = { of: new Map(), constant: ZERO };
    for (const of of entries.values()) for (const [at, v] of of) {
      const [i, c] = at.split(",").map(Number) as [number, number];
      if (i === r) all = plusLinear(all, c === n ? { of: new Map(), constant: negative(v) } : { of: new Map([[c, v]]), constant: ZERO }, ONE);
    }
    return all;
  });
  /** The nodes that a part with an equation of its own lies between: V(a) - V(b). Undefined for ground. */
  const between = (i: number): [number | undefined, number | undefined] => [1, -1].map((s) => nodes.find((k) => entry(e.names[i]!, k, i)[0] === s)) as [number | undefined, number | undefined];
  const known = (i: number) => entry(e.names[i]!, i, n);
  const coupled = new Set(parts.filter((p) => p[0] === "K").flatMap((p) => [...entries.get(p)!.keys()].map((at) => Number(at.split(",")[0]))));
  /** Coils over time, switches and the like: their current is a voltage over a resistance, so it needs no unknown. */
  const direct = (i: number) => e.names[i]![0] !== "X" && !coupled.has(i) && size(entry(e.names[i]!, i, i)) > 0;

  // Voltages that a source fixes against ground, one after the other.
  const fixed = new Map<number, { value: Complex; from: number }>();
  for (let more = true; more;) {
    more = false;
    for (const i of currents) {
      if (direct(i) || e.names[i]![0] === "X" || coupled.has(i)) continue;
      const [a, b] = between(i), open = [a, b].filter((k) => k !== undefined && !fixed.has(k));
      if (open.length !== 1) continue;
      const volts = (k: number | undefined) => (k === undefined ? ZERO : fixed.get(k)?.value ?? ZERO);
      fixed.set(open[0]!, { from: i, value: open[0] === a ? add(volts(b), known(i)) : add(volts(a), negative(known(i))) });
      more = true;
    }
  }

  // ---- Pieces of equations, in letters or in numbers

  type Style = "letters" | "numbers";
  const twice = e.trapezoidal ? [amount(2)] : [], h = symbol("h");
  const volt = (k: number | undefined, style: Style): Term[] => {
    if (k === undefined) return [];
    const value = style === "numbers" ? fixed.get(k)?.value : undefined;
    return value === undefined ? [plus(unknown(k))] : size(value) === 0 ? [] : [quantity(value, "V")];
  };
  const difference = (a: number | undefined, b: number | undefined, style: Style): Term[] => {
    const terms = [...volt(a, style), ...volt(b, style).map(flip)];
    return terms;
  };
  const voltage = (terms: readonly Term[]) => sum(terms, amount(0, "V"));
  /** What voltage is divided by to give this part's current. */
  const opposes = (part: string, value: Complex, style: Style): Maths => {
    if (style === "numbers") { const q = quantity(value, "Ω"); return q.minus ? row(sign("−"), q.value) : q.value; }
    if (mode === "ac" && part[0] === "L" && !part.endsWith(".rs")) return row(J, OMEGA, letter(part));
    if (mode === "ac" && part[0] === "C") return fraction(amount(1), row(J, OMEGA, letter(part)));
    return letter(part);
  };
  /** How the letter of a part's remembered or constant share is called. */
  const constant = (part: string) => symbol(rowOf(part) === undefined ? "J" : "E", curveName(part));
  const product = (coefficient: Complex, unit: string, of: Maths): Term => {
    const q = quantity(coefficient, unit);
    return unit === "" && size(add(q.minus ? negative(coefficient) : coefficient, [-1, 0])) < 1e-12 ? { ...q, value: of } : { ...q, value: row(q.value, sign("·"), of) };
  };
  const unit = (r: number, c: number) => isNode(r) === isNode(c) ? (isNode(r) ? "S" : "Ω") : "";

  const terminals = (part: string): string[] => {
    const { nodes: at = [] } = devices.get(part) ?? {};
    return part[0] === "M" ? ["D", "G", "S"].map((t, i) => `${t} ${at[i]}`) : ["C", "B", "E"].map((t, i) => `${t} ${at[i]}`);
  };
  /** The current of a transistor out of a node, by the names of the terminals there: I_C,Q1. */
  const terminalCurrent = (part: string, node: number): Maths =>
    symbol("I", `${terminals(part).filter((t) => t.slice(2) === e.names[node]).map((t) => t[0]).join("+")},${part}`);

  /** What leaves a node through each part. */
  const leaving = (node: number, style: Style): Term[] => parts.flatMap((part): Term[] => {
    const branch = rowOf(part), at = entry(part, node, n), kind = limited(part) ? "D" : part.endsWith(".rs") ? "R" : part[0];
    if (branch !== undefined) {
      const s = entry(part, node, branch)[0];
      if (s === 0) return [];
      if (!direct(branch)) return [{ minus: s < 0, value: unknown(branch) }];
      const [a, b] = between(branch), z = negative(entry(part, branch, branch)), E = known(branch);
      const extra: Term[] = size(E) === 0 ? [] : style === "letters" ? [minus(constant(part))] : [flip(quantity(E, "V"))];
      const top = s > 0 ? [...difference(a, b, style), ...extra] : [...difference(b, a, style), ...extra.map(flip)];
      if (style === "letters" && mode === "transient" && !part.endsWith(".rs") && part[0] !== "S" && part[0] !== "U") {
        const own = row(...twice, letter(part));
        return [plus(row(part[0] === "C" ? fraction(own, h) : fraction(h, own), brackets(voltage(top))))];
      }
      return [plus(fraction(voltage(top), opposes(part, z, style)))];
    }
    if (kind === "Q" || kind === "M") return entries.get(part)!.size > 0 && terminals(part).some((t) => t.slice(2) === e.names[node]) ? [plus(terminalCurrent(part, node))] : [];
    const own = entry(part, node, node), other = nodes.find((k) => k !== node && size(entry(part, node, k)) > 0);
    const out: Term[] = [];
    if (size(own) > 0) {
      const v = difference(node, other, style);
      if (kind === "R" || kind === "U") out.push(plus(fraction(voltage(v), opposes(part, over(ONE, own), style))));
      else {
        const slope = style === "numbers" ? quantity(own, "S").value
          : kind === "C" ? (mode === "ac" ? row(J, OMEGA, letter(part)) : fraction(row(...twice, letter(part)), h)) : symbol(mode === "ac" ? "Y" : "g", curveName(part));
        out.push(plus(row(slope, ...(style === "numbers" ? [sign("·")] : []), v.length === 0 ? amount(0, "V") : factor(v))));
      }
    }
    if (size(at) > 0) {
      // What stands on the known side enters the node.
      if (style === "numbers") out.push(flip(quantity(at, "A")));
      else if (kind === "I") out.push({ minus: enters(part, node), value: letter(part) });
      else out.push({ minus: !fromFirst(part, node), value: constant(part) });
    }
    return out;
  });
  const fromFirst = (part: string, node: number) => devices.get(part)?.nodes[0] === e.names[node];
  const sourceNodes = (part: string) => netlist.split("\n").find((l) => l.startsWith(`${part} `))?.split(/\s+/).slice(1, 3) ?? [];
  const enters = (part: string, node: number) => sourceNodes(part)[1] === e.names[node];

  /** The equation of a part that has one, such as V(a) - V(b) = V1. */
  const demand = (i: number, style: Style): Line => {
    const part = e.names[i]!, [a, b] = between(i), E = known(i);
    if (part[0] === "X") {
      const [p, q] = (devices.get(part)?.nodes ?? []).map((name) => nodes.find((k) => e.names[k] === name));
      const gain = [p, q].map((k, x) => k === undefined || p === q ? ZERO : x === 0 ? negative(entry(part, i, k)) : entry(part, i, k)).find((g) => size(g) > 0) ?? ZERO;
      // An op-amp that feeds its output straight back has two shares in one place.
      const out = a, fed = [p, q].includes(out);
      const A = fed ? (q === out ? add(entry(part, i, out!), [-1, 0]) : add(ONE, negative(entry(part, i, out!)))) : gain;
      const inside = difference(p, q, style), offset: Term[] = size(E) === 0 ? [] : [style === "letters" ? plus(constant(part)) : quantity(E, "V")];
      const amplified = size(A) === 0 || inside.length === 0 ? [] : [plus(row(style === "letters" ? symbol("A", part) : quantity(A).value, ...(style === "numbers" ? [sign("·")] : []), factor(inside)))];
      return { label: part, sides: [voltage(volt(out, style)), voltage([...amplified, ...offset])] };
    }
    const drops: Term[] = [];
    if (coupled.has(i)) for (const [c, v] of rows[i]!.of) {
      if (isNode(c)) continue;
      if (style === "numbers") drops.push(product(negative(v), "Ω", unknown(c)));
      else {
        const pair = parts.find((p) => p[0] === "K" && size(entry(p, i, c)) > 0);
        const L = pair ? symbol("M", pair) : letter(part);
        drops.push({ minus: false, value: row(mode === "ac" ? row(J, OMEGA, L) : fraction(row(...twice, L), h), unknown(c)) });
      }
    }
    const right: Term[] = size(E) === 0 ? [] : style === "numbers" ? [quantity(E, "V")] : [part[0] === "V" ? plus(letter(part)) : plus(constant(part))];
    return { label: part, sides: [voltage(difference(a, b, style)), voltage([...drops, ...right])] };
  };

  const nodeLine = (k: number, style: Style): Line => ({ label: `at ${e.names[k]}`, sides: [sum(leaving(k, style), amount(0, "A")), amount(0)] });
  const free = nodes.filter((k) => !fixed.has(k));
  const steps: Step[] = [];

  // ---- 1. The unknowns

  const own = currents.filter((i) => !direct(i)), straight = currents.filter(direct);
  steps.push({
    title: "Name the unknowns",
    text: `Ground is 0 V. The unknowns are the voltages of the other nodes${own.length > 0 ? `, and the current through ${list(own.map((i) => e.names[i]!))}, which Ohm's law does not give` : ""}.${
      own.some((i) => e.names[i]![0] === "V" || coupled.has(i)) ? " A current through a source or a coil counts from its first end to its second." : ""}`,
    lines: [{ sides: [row(...[...nodes, ...own].flatMap((i, k) => [...(k > 0 ? [sign(",")] : []), unknown(i)]))] }],
  });

  // ---- 2. What stands in for curves, and what coils and capacitors remember

  const curved = parts.filter((p) => limited(p) || (/^[DQMX]/.test(p) && !p.endsWith(".rs")));
  const slow = curved.filter((p) => mode === "transient" && rowOf(p) !== undefined && (devices.get(p)?.numbers.GBW ?? 0) > 0);
  if (curved.length > 0) steps.push({
    title: mode === "ac" ? "Replace each curve by its slope" : "Replace each curve by a straight line",
    text: mode === "ac" ? "The signal is small, so each curve acts as a straight line, with the slope it has at the DC answer."
      : `${list([...new Set(curved.map(curveName))])} ${new Set(curved.map(curveName)).size === 1 ? "follows a curve" : "follow curves"}. The solver used the straight line that touches the curve, and moved it until the answer stood still. These are the lines of the last round.`,
    lines: curved.flatMap(curveLines),
    ...(mode === "transient" && (slow.length > 0 || curved.some((p) => p[0] !== "X")) && { note: [
      ...(curved.some((p) => p[0] !== "X") ? ["A line also holds the current that charges the part, if it stores charge."] : []),
      ...(slow.length > 0 ? [`${list(slow)} ${slow.length === 1 ? "needs" : "need"} time to follow the input. So A is what the output can gain within this step, and E holds where it was before.`] : [])].join(" ") }),
  });
  const outputs = parts.filter((p) => /^U\w+\.n?q\d?$/.test(p)), timers = [...new Set(parts.filter((p) => p[0] === "U" && !outputs.includes(p)).map((p) => p.split(".")[0]!))];
  if (outputs.length + timers.length > 0) steps.push({
    title: "Replace each logic output by a source",
    text: `${outputs.length > 0 ? "A logic output is a source E behind a resistance R. The source gives the supply voltage for a 1, and nothing for a 0. " : ""}${
      timers.length > 0 ? `Inside ${list(timers)}, three equal resistors divide the supply, and switches join the output to either end of it. An open switch has 1 TΩ. ` : ""}The inputs decide which, and take no current.`,
    lines: [...outputs, ...parts.filter((p) => p[0] === "U" && !outputs.includes(p))].flatMap((p): Line[] => {
      const i = rowOf(p), at = nodes.find((k) => size(entry(p, k, k)) > 0);
      if (i === undefined) return at === undefined ? [] : [{ label: p, sides: [letter(p), sum([quantity(over(ONE, entry(p, at, at)), "Ω")])] }];
      return [...(outputs.includes(p) ? [{ label: p, sides: [constant(p), sum([quantity(known(i), "V")], amount(0, "V"))] }] : []),
        { label: p, sides: [letter(p), sum([quantity(negative(entry(p, i, i)), "Ω")])] }];
    }),
  });
  const remembers = parts.filter((p) => mode === "transient" && (p[0] === "C" || (p[0] === "L" && !p.endsWith(".rs"))));
  if (remembers.length > 0) steps.push({
    title: "Replace the change over time by a step",
    text: `Over a step of h, a capacitor acts as a resistor beside a constant current J, and a coil as a resistor with a constant voltage E. These constants hold what it remembers from the start of the step, marked "old".${
      e.trapezoidal ? " This is the trapezoidal rule, which takes the average of both ends of the step." : " This is the backward Euler method, which takes the values at the end of the step."}`,
    lines: [{ sides: [h, amount(e.step, "s")] }, ...remembers.map((p): Line => {
      const branch = rowOf(p), first = nodes.find((k) => fromFirst(p, k)), second = nodes.find((k) => k !== first && size(entry(p, k, n)) > 0);
      const v = symbol("V", `${p},old`), i = symbol("I", `${p},old`);
      if (branch === undefined) { // J, out of the first end
        const value = first !== undefined ? negative(entry(p, first, n)) : second !== undefined ? entry(p, second, n) : ZERO;
        const q = quantity(value, "A");
        return { label: p, sides: [constant(p), sum([minus(row(fraction(row(...twice, letter(p)), h), v)), ...(e.trapezoidal ? [minus(i)] : [])]), sum([q])] };
      }
      const value = sum([quantity(known(branch), "V")]);
      if (p[0] === "C") return { label: p, sides: [constant(p), sum([plus(v), ...(e.trapezoidal ? [plus(row(fraction(h, row(amount(2), letter(p))), i))] : [])]), value] };
      return { label: p, sides: [constant(p), ...(coupled.has(branch) ? [] : [sum([minus(row(fraction(row(...twice, letter(p)), h), i)), ...(e.trapezoidal ? [minus(v)] : [])])]), value] };
    })],
  });

  // ---- 3 and 4. The equations, in letters and in numbers

  steps.push({
    title: `Write one equation for each node${own.length > 0 ? ", and one for each source" : ""}`,
    text: `At every node the currents that leave add up to zero (Kirchhoff's current law).${own.length > 0 ? ` ${list(own.map((i) => e.names[i]!))} ${own.length === 1 ? "fixes a voltage" : "fix voltages"} instead.` : ""}`,
    lines: [...nodes.map((k) => nodeLine(k, "letters")), ...own.map((i) => demand(i, "letters"))],
  });
  const settled = new Set([...fixed.values()].map((f) => f.from));
  steps.push({
    title: "Put in the numbers",
    text: `${fixed.size > 0 ? `${list([...fixed.keys()].map(plainName))} ${fixed.size === 1 ? "is" : "are"} known at once. ` : ""}${mode === "ac" ? "j marks a quarter turn of phase, and sizes are peaks. " : ""}${
      free.length > 0 ? "The rest follows from the other equations." : "The equations of the nodes then give the currents."}`,
    lines: [...[...fixed].map(([k, f]): Line => ({ label: e.names[f.from]!, sides: [unknown(k), sum([quantity(f.value, "V")])] })),
      ...nodes.map((k) => nodeLine(k, "numbers")), ...own.filter((i) => !settled.has(i)).map((i) => demand(i, "numbers"))],
  });

  // ---- 5. One equation for each voltage that is left

  /** What each unknown that is gone was replaced by, in order. */
  const gone: { k: number; is: Linear }[] = [];
  let left = rows.map((linear, r) => ({ r, linear })).filter(({ r }) => isNode(r) || own.includes(r));
  const use = (k: number, is: Linear) => {
    gone.push({ k, is });
    left = left.map(({ r, linear }) => ({ r, linear: replace(linear, k, is) }));
  };
  const solveFor = (linear: Linear, k: number): Linear => {
    const c = linear.of.get(k)!, of = new Map(linear.of);
    of.delete(k);
    return plusLinear({ of: new Map(), constant: ZERO }, { of, constant: linear.constant }, negative(over(ONE, c)));
  };
  const take = (r: number): Linear => {
    const found = left.find((l) => l.r === r)!.linear;
    left = left.filter((l) => l.r !== r);
    return found;
  };
  for (const i of straight) use(i, solveFor(rows[i]!, i));
  for (const [k, f] of fixed) { take(f.from); use(k, { of: new Map(), constant: f.value }); }
  const tied: Line[] = [], merged: string[] = [];
  let broken = false;
  for (const i of own) {
    if (settled.has(i) || coupled.has(i)) continue;
    const linear = take(i), [a, b] = between(i);
    // The output of an op-amp, or either end of a source.
    const k = [a, b].find((x) => x !== undefined && size(linear.of.get(x) ?? ZERO) > 0) ?? [...linear.of.keys()].find(isNode);
    if (k === undefined) { broken = true; continue; }
    const is = solveFor(linear, k);
    use(k, is);
    tied.push({ sides: [unknown(k), show(is, k)] });
  }
  // The current of a source appears at both its ends. Adding the equations removes it.
  const sourceCurrents: number[] = [];
  for (const i of own) {
    if (coupled.has(i)) continue;
    const having = left.filter((l) => l.linear.of.has(i));
    if (having.length === 0) { broken = true; continue; }
    if (having.length > 1) merged.push(e.names[i]!);
    const pick = having.find((l) => fixed.has(l.r) || gone.some((g) => g.k === l.r)) ?? having[0]!;
    use(i, solveFor(take(pick.r), i));
    sourceCurrents.push(i);
  }
  const start = left.map((l) => l.linear), unknowns = [...new Set(start.flatMap((l) => [...l.of.keys()]))].sort((x, y) => x - y);
  const count = left.length;
  broken ||= unknowns.length !== count;

  /** The parts of a sum that show at this number of digits, with the answers put in. A term also stays if it would show
   *  with the highest voltage of the circuit: it must not vanish because its own happens to be zero. */
  function visible({ of, constant: c }: Linear): { of: [number, Complex][]; constant: boolean } {
    const share = ([, v]: [number, Complex]) => size(v) * highest, now = ([k, v]: [number, Complex]) => size(v) * size(solution[k]!);
    const all = [...of].sort((x, y) => x[0] - y[0]), most = Math.max(size(c), ...all.filter(([k]) => isNode(k)).map(share)), real = Math.max(size(c), ...all.map(now));
    return { of: all.filter((t) => !isNode(t[0]) || share(t) > UNSEEN * most || now(t) > UNSEEN * real), constant: size(c) > UNSEEN * real };
  }
  /** r: the row, whose units it has. */
  function terms(linear: Linear, r: number): { of: Term[]; constant: Term[]; right: Term[] } {
    const { of, constant: c } = visible(linear);
    return { of: of.map(([k, v]) => product(v, unit(r, k), unknown(k))), constant: c ? [quantity(linear.constant, isNode(r) ? "A" : "V")] : [],
      // The same on the other side of the equals sign.
      right: c ? [quantity(negative(linear.constant), isNode(r) ? "A" : "V")] : [] };
  }
  /** An unknown as the others give it: volts from amperes take ohms, and so on. */
  function show(is: Linear, k: number): Maths {
    const { of, constant: c } = visible(is), u = isNode(k) ? "V" : "A";
    return sum([...of.map(([i, v]) => product(v, isNode(i) === isNode(k) ? "" : isNode(k) ? "Ω" : "S", unknown(i))), ...(c ? [quantity(is.constant, u)] : [])], amount(0, u));
  }
  const collected = ({ r, linear }: { r: number; linear: Linear }): Line => {
    const { of, right } = terms(linear, r);
    return { sides: [sum(of), sum(right, amount(0, isNode(r) ? "A" : "V"))] };
  };

  const byHand: Step[] = [];
  if (count > 0 && !broken) {
    const why = [
      ...(tied.length > 0 ? [`${list(own.filter((i) => !settled.has(i) && !coupled.has(i)).map((i) => e.names[i]!))} ${tied.length === 1 ? "ties one voltage" : "tie voltages"} to the others.`] : []),
      ...(merged.length > 0 ? [`The current of ${list(merged)} leaves one node and enters another, so adding their equations removes it.`] : []),
      ...(curved.some((p) => /^[QM]/.test(p)) ? ["The lines of the transistors take the place of their currents."] : []),
      `Collected by unknown, ${count === 1 ? "one equation is" : `${count} equations are`} left.`,
      ...(count > MOST_BY_HAND ? ["Each row of A times the unknowns x gives the number in the same row of b."] : [])];
    const small = count <= MOST_BY_HAND;
    byHand.push({ title: small ? "Collect the terms" : "Collect the terms in a matrix", text: why.join(" "),
      lines: small ? [...tied, ...left.map(collected)] : [...tied, { sides: [row(symbol("A"), symbol("x")), symbol("b")] }, ...matrix()],
      ...(!small && { note: `${count} equations are too many to solve by hand here. The solver eliminates one unknown after the other, as in smaller circuits.` }) });
    if (small) byHand.push(...eliminate());
  }

  function matrix(): Line[] {
    const cell = (r: number, k: number, c: Complex | undefined) => (c === undefined ? amount(0) : sum([quantity(c, unit(r, k))]));
    const lines: [string, Maths][] = [["A", { kind: "matrix", rows: left.map(({ r, linear }) => unknowns.map((k) => cell(r, k, linear.of.get(k)))) }],
      ["x", { kind: "matrix", rows: unknowns.map((k) => [unknown(k)]) }],
      ["b", { kind: "matrix", rows: left.map(({ r, linear }) => [sum(size(linear.constant) === 0 ? [] : [quantity(negative(linear.constant), isNode(r) ? "A" : "V")])]) }]];
    return lines.map(([name, value]) => ({ sides: [symbol(name), value] }));
  }

  function eliminate(): Step[] {
    const out: Step[] = [], back: { k: number; is: Linear; last?: Linear; r: number }[] = [];
    while (left.length > 0) {
      // A short equation with a large number in front of its unknown. Large, or rounding would grow.
      const choices = left.flatMap(({ r, linear }) => {
        const most = Math.max(...[...linear.of.values()].map(size));
        return [...linear.of].filter(([, c]) => size(c) >= 0.1 * most).map(([k, c]) => ({ r, k, length: linear.of.size, share: size(c) / most, own: r === k }));
      }).sort((x, y) => x.length - y.length || Number(y.own) - Number(x.own) || y.share - x.share);
      const pick = choices[0];
      if (!pick) { broken = true; return []; }
      const last = take(pick.r), is = solveFor(last, pick.k);
      back.push({ k: pick.k, is, last, r: pick.r });
      use(pick.k, is);
      if (left.length > 0) out.push({
        title: `Eliminate ${plainName(pick.k)}`,
        text: `Solve one equation for ${plainName(pick.k)}, and put the result into ${left.length === 1 ? "the other" : "the others"}.`,
        lines: [{ sides: [unknown(pick.k), show(is, pick.k)] }, ...left.map(collected)],
      });
    }
    const lines: Line[] = [];
    for (const { k, is, last, r } of back.reverse()) {
      // The solver's number, which these steps are compared with below. Where a voltage is only rounding, theirs would differ.
      const result = sum([quantity(solution[k]!, isNode(k) ? "V" : "A")], amount(0));
      if (visible(is).of.length > 0) { lines.push({ sides: [unknown(k), show(is, k), result] }); continue; }
      const { of, right } = terms(last!, r);
      lines.push({ sides: [unknown(k), ...(last!.of.size === 1 && of.length > 0 && right.length > 0 ? [fraction(sum(right), sum([quantity(last!.of.get(k)!, unit(r, k))]))] : []), result] });
    }
    out.push({ title: lines.length === 1 ? "Solve it" : "Work back", text: lines.length === 1 ? "Divide by the number in front of the unknown." : "The last unknown is now known. It gives the one before, and so on.", lines });
    return out;
  }

  // Does it lead to the solver's answer?
  const found = new Map<number, Complex>();
  if (!broken && count <= MOST_BY_HAND) for (const { k, is } of [...gone].reverse())
    found.set(k, [...is.of].reduce<Complex>((total, [i, c]) => add(total, times(c, found.get(i) ?? [NaN, NaN])), is.constant));
  const agrees = nodes.every((k) => size(add(found.get(k) ?? [NaN, NaN], negative(solution[k]!))) <= 1e-5 * size(solution[k]!) + 1e-9 * highest);
  if (!broken && (agrees || count > MOST_BY_HAND)) steps.push(...byHand);

  // ---- The answers, and a check

  const answer = (i: number): Line => {
    const value = solution[i]!, u = isNode(i) ? "V" : "A", q = quantity(value, u);
    return { sides: [unknown(i), sum([q]), ...(mode === "ac" && size(value) > 0 ? [polar(value, u)] : [])] };
  };
  steps.push({
    title: "All answers",
    text: `${sourceCurrents.length > 0 ? sourceCurrents.length === 1 ? `The current of ${e.names[sourceCurrents[0]!]} follows from the equation of a node at its end. ` : `The currents of ${list(sourceCurrents.map((i) => e.names[i]!))} follow from the equations of the nodes at their ends. ` : ""}These are the solver's own numbers.${
      mode === "ac" ? " The second form gives size and phase." : ""}`,
    lines: [...nodes, ...currents].map(answer),
    ...(!broken && !agrees && count <= MOST_BY_HAND && { note: "The steps between are left out: the numbers in this circuit differ so much in size that rounding would spoil them on paper. The solver has guards against that." }),
  });
  steps.push({
    title: "Check",
    text: "With these answers, the currents that leave each node must add up to zero. Rounded numbers can leave a little over.",
    lines: nodes.map((k): Line => ({ label: `at ${e.names[k]}`, about: true, sides: [sum(flows(k), amount(0, "A")), amount(0)] })),
  });

  /** The current out of a node through each part. */
  function flows(k: number): Term[] {
    const all = parts.flatMap((part): Complex[] => {
      const branch = rowOf(part);
      if (branch !== undefined) { const s = entry(part, k, branch); return size(s) === 0 ? [] : [times(s, solution[branch]!)]; }
      const of = entries.get(part)!;
      let total: Complex = ZERO, some = false, rounding = 0;
      for (const c of [...nodes, n]) {
        const v = of.get(`${k},${c}`);
        if (!v) continue;
        some = true;
        const share = c === n ? negative(v) : times(v, solution[c]!);
        total = add(total, share);
        rounding += 1e-14 * size(share);
      }
      // Two almost equal voltages across a small resistance leave only their rounding.
      return some && size(total) > rounding ? [total] : [];
    });
    const most = Math.max(...all.map(size));
    return all.filter((v) => size(v) > 1e-6 * most).map((v) => quantity(v, "A"));
  }

  const general = generalFormula();
  if (general) steps.push(general);
  return steps;

  // ---- The general formula

  function generalFormula(): Step | undefined {
    if (mode === "transient" || curved.length > 0 || coupled.size > 0 || (mode === "ac" && !(omega > 0))) return undefined;
    const name = (k: number | undefined) => (k === undefined ? "0" : e.names[k]!);
    const branches: Branch[] = [], sources: Source[] = [];
    // A logic output at 1 is a source of its own, but not one with a letter to divide by.
    if (straight.some((i) => size(known(i)) > 0)) return undefined;
    for (const part of parts) {
      const branch = rowOf(part), kind = part.endsWith(".rs") ? "R" : part[0]!;
      if (branch !== undefined) {
        const [a, b] = between(branch).map(name) as [string, string], z = negative(entry(part, branch, branch)), E = known(branch);
        if (direct(branch)) branches.push(kind === "L" ? { name: part, type: "L", letter: letter(part), a, b, value: z[1] / omega } : kind === "C"
          ? { name: part, type: "C", letter: letter(part), a, b, value: -1 / (z[1] * omega) } : { name: part, type: "R", letter: letter(part), a, b, value: z[0] });
        else sources.push({ type: "V", a, b, ...(size(E) > 0 && { drive: { name: part, letter: letter(part), value: E } }) });
      } else if (kind === "I") {
        const to = nodes.find((k) => enters(part, k) && size(entry(part, k, n)) > 0), from = nodes.find((k) => !enters(part, k) && size(entry(part, k, n)) > 0);
        const value = to !== undefined ? entry(part, to, n) : from !== undefined ? negative(entry(part, from, n)) : ZERO;
        sources.push({ type: "I", a: name(from), b: name(to), drive: { name: part, letter: letter(part), value } });
      } else {
        const at = nodes.find((k) => size(entry(part, k, k)) > 0);
        if (at === undefined) continue;
        const y = entry(part, at, at), b = name(nodes.find((k) => k !== at && size(entry(part, at, k)) > 0));
        branches.push({ name: part, type: kind === "C" ? "C" : "R", letter: letter(part), a: e.names[at]!, b, value: kind === "C" ? y[1] / omega : 1 / y[0] });
      }
    }
    const all = formulas(nodes.map(name), branches, sources, mode === "ac" ? omega : 0);
    // Only what gives the solver's answer when the numbers are put in.
    const right = all?.filter((f) => {
      const k = nodes.find((i) => e.names[i] === f.node)!;
      return size(add(f.value, negative(solution[k]!))) <= 1e-6 * size(solution[k]!) + 1e-9 * highest;
    }) ?? [];
    const short = right.filter((f) => !tooLong(f)), long = right.filter(tooLong);
    if (short.length === 0) return undefined;
    const gain = short.some((f) => f.source);
    return {
      title: "The general formula",
      text: `The same in letters, for any values of the parts${mode === "ac" ? " and any frequency, with ω = 2πf" : ""}.${gain ? ` ${short[0]!.source!.name} is the only source, so the voltages are shown divided by it.` : ""} With the numbers put in, ${short.length === 1 ? "it gives" : "they give"} the solver's answer.`,
      lines: short.map((f): Line => {
        const k = nodes.find((i) => e.names[i] === f.node)!, { left: l, right: r } = asEquation(f, unknown(k));
        return { sides: [l, r] };
      }),
      ...(long.length > 0 && { note: `The ${long.length === 1 ? "formula" : "formulas"} of ${list(long.map((f) => `V(${f.node})`))} ${long.length === 1 ? "is" : "are"} too long to be of use.` }),
    };
  }

  // ---- Curves

  function curveLines(part: string): Line[] {
    const device = devices.get(part);
    if (!device) return [];
    const number = (key: string) => device.numbers[key] ?? 0, at = device.nodes.map((name) => nodes.find((k) => e.names[k] === name));
    const volts = (k: number | undefined) => (k === undefined ? 0 : solution[k]![0]), rise = (a: number | undefined, b: number | undefined) => volts(a) - volts(b);
    const lines: Line[] = [], one = amount(1), thermal = symbol("V", "T");
    const exponential = (v: Maths, factors: readonly Maths[] = []) => power(symbol("e"), fraction(v, row(...factors, thermal)));
    const less1 = (m: Maths) => brackets(sum([plus(m), minus(one)]));
    const say = (name: Maths, value: number, u = "") => lines.push({ label: part, sides: [name, sum([quantity([value, 0], u)])] });
    const heat = () => { if (!curved.slice(0, curved.indexOf(part)).some((p) => /^[DQ]/.test(p))) lines.push({ label: "at 27 °C", sides: [thermal, amount(0.0258649, "V")] }); };
    if (limited(part)) {
      // Its output resistance, up to its largest current: I = IMAX tanh(V / (R IMAX)).
      const [a, b] = at, name = curveName(part), first = a ?? b;
      if (first === undefined) return [];
      const g = entry(part, first, first), J = a !== undefined ? negative(entry(part, a, n)) : entry(part, b!, n), v = symbol("V", `R,${name}`), most = symbol("I", "max");
      if (mode === "ac") return [{ label: name, sides: [symbol("Y", name), sum([quantity(g, "S")])] }];
      lines.push({ label: name, sides: [symbol("I", `R,${name}`), row(most, sign("·"), sign("tanh"), brackets(fraction(v, row(symbol("R", name), most))))] });
      lines.push({ label: name, sides: [most, sum([quantity([number("IMAX"), 0], "A")])] }, { label: name, sides: [symbol("R", name), sum([quantity([number("ROUT"), 0], "Ω")])] });
      lines.push({ label: name, sides: [v, sum([quantity([rise(a, b), 0], "V")], amount(0, "V"))] });
      lines.push({ label: "the line", sides: [symbol("I", `R,${name}`), sum([plus(row(symbol("g", name), v)), ...(size(J) > 0 ? [plus(constant(part))] : [])])] });
      lines.push({ label: "its slope", sides: [symbol("g", name), sum([quantity(g, "S")])] });
      if (size(J) > 0) lines.push({ label: "its start", sides: [constant(part), sum([quantity(J, "A")])] });
      return lines;
    }
    if (part[0] === "X") {
      const low = number("LOW"), high = number("HIGH"), i = rowOf(part)!, [p, q, out] = at;
      if (mode !== "ac" && !slow.includes(part)) {
        const middle = (high + low) / 2, half = (high - low) / 2;
        // Behind an output resistance the curve gives the voltage inside.
        const inner = device.nodes[2]!.endsWith(".rs") ? unknown(out!) : symbol("V", `out,${part}`);
        lines.push({ label: part, sides: [inner, sum([...(middle === 0 ? [] : [quantity([middle, 0], "V")]), plus(row(amount(half, "V"), sign("·"), sign("tanh"),
          brackets(fraction(row(amount(number("GAIN")), brackets(sum([plus(symbol("V", `+,${part}`)), minus(symbol("V", `−,${part}`)), ...(number("VOS") === 0 ? [] : [quantity([number("VOS"), 0], "V")])]))), amount(half, "V")))))])] });
      }
      // V(out) - A (V(+) - V(-)) = E, where the output may also be an input.
      const share = (k: number | undefined, sgn: number) => k === undefined ? undefined : times([sgn, 0], add(entry(part, i, k), k === out ? [-1, 0] : ZERO));
      const A = p === q ? ZERO : share(p, -1) ?? share(q, 1) ?? ZERO;
      lines.push({ label: part, sides: [symbol("A", part), sum([quantity(A)])] });
      if (size(known(i)) > 0) lines.push({ label: part, sides: [constant(part), sum([quantity(known(i), "V")])] });
      return lines;
    }
    if (part[0] === "D") {
      const [a, c] = at, v = symbol("V", part), first = a ?? c;
      if (first === undefined) return [];
      const g = entry(part, first, first), J = a !== undefined ? negative(entry(part, a, n)) : entry(part, c!, n);
      if (mode === "ac") { lines.push({ label: part, sides: [symbol("Y", part), sum([quantity(g, "S")])] }); return lines; }
      const N = symbol("N");
      const curve = [plus(row(symbol("I", "S"), less1(exponential(v, [N]))))];
      if (number("BV") > 0) curve.push(minus(row(symbol("I", "BV"), exponential(row(sign("−"), brackets(sum([plus(v), plus(symbol("V", "BV"))]))), [N]))));
      heat();
      lines.push({ label: part, sides: [symbol("I", part), sum(curve)] });
      say(symbol("I", "S"), number("IS"), "A");
      say(N, number("N"));
      if (number("BV") > 0) { say(symbol("V", "BV"), number("BV"), "V"); say(symbol("I", "BV"), number("IBV") || 1e-3, "A"); }
      say(v, rise(a, c), "V");
      lines.push({ label: "the line", sides: [symbol("I", part), sum([plus(row(symbol("g", part), v)), ...(size(J) > 0 ? [plus(constant(part))] : [])])] });
      lines.push({ label: "its slope", sides: [symbol("g", part), sum([quantity(g, "S")])] });
      if (size(J) > 0) lines.push({ label: "its start", sides: [constant(part), sum([quantity(J, "A")])] });
      return lines;
    }
    if (mode !== "ac" && part[0] === "Q") {
      const mirror = device.type === "PNP", [c, b, em] = at, pair = (x: string) => symbol("V", mirror ? `${x}B` : `B${x}`);
      const turn = mirror ? -1 : 1, bf = symbol("β", "F"), br = symbol("β", "R"), IS = symbol("I", "S");
      const [be, bc] = [exponential(pair("E")), exponential(pair("C"))], out = (t: string) => row(...(mirror ? [sign("−")] : []), symbol("I", `${t},${part}`));
      heat();
      // The Early effect and the gain that falls divide the current that crosses the base by its charge.
      const early = number("VAF"), knee = number("IKF"), qB = symbol("q", "B"), VAF = symbol("V", "AF"), IKF = symbol("I", "KF");
      const across = brackets(sum([plus(be), minus(bc)]));
      lines.push({ label: part, sides: [out("C"), sum([plus(early > 0 || knee > 0 ? row(fraction(IS, qB), across) : row(IS, across)), minus(row(fraction(IS, br), less1(bc)))])] });
      lines.push({ label: part, sides: [out("B"), sum([plus(row(fraction(IS, bf), less1(be))), plus(row(fraction(IS, br), less1(bc)))])] });
      if (early > 0 || knee > 0) {
        const tilt = sum([plus(one), minus(fraction(pair("C"), VAF))]);
        const crowd = sum([plus(one), plus(power(brackets(sum([plus(one), plus(row(fraction(row(amount(4), IS), IKF), less1(be)))])), fraction(one, amount(2))))]);
        lines.push({ label: part, sides: [qB, knee === 0 ? fraction(one, tilt) : fraction(crowd, early > 0 ? row(amount(2), brackets(tilt)) : amount(2))] });
        if (early > 0) say(VAF, early, "V");
        if (knee > 0) say(IKF, knee, "A");
      }
      say(IS, number("IS"), "A"); say(bf, number("BF")); say(br, number("BR"));
      say(pair("E"), turn * rise(b, em), "V"); say(pair("C"), turn * rise(b, c), "V");
    }
    if (mode !== "ac" && part[0] === "M") {
      const mirror = device.type === "PMOS", turn = mirror ? -1 : 1;
      let [d, g, s] = at, D = "D", S = "S";
      // Drain and source are alike: the current runs from the higher to the lower, for a PMOS the other way.
      const swapped = turn * rise(d, s) < 0;
      if (swapped) [d, s, D, S] = [s, d, "S", "D"];
      const gate = symbol("V", mirror ? `${S}G` : `G${S}`), across = symbol("V", mirror ? `${S}${D}` : `${D}${S}`), VTO = symbol("V", "TO");
      const threshold = turn * number("VTO"), x = turn * rise(g, s) - threshold, y = turn * rise(d, s), above = sum([plus(gate), mirror ? plus(VTO) : minus(VTO)]);
      const tail = number("LAMBDA") > 0 ? [brackets(sum([plus(one), plus(row(symbol("λ"), across))]))] : [], half = fraction(symbol("K", "P"), amount(2));
      const current = row(...(mirror !== swapped ? [sign("−")] : []), symbol("I", `D,${part}`));
      lines.push({ label: x <= 0 ? `${part} is off` : part, about: x <= 0, sides: [current, x <= 0 ? amount(0)
        : y >= x ? row(half, power(brackets(above), amount(2)), ...tail)
          : row(half, brackets(sum([plus(row(amount(2), brackets(above), across)), minus(power(across, amount(2)))])), ...tail)] });
      say(symbol("K", "P"), number("KP"), "A/V²"); say(VTO, number("VTO"), "V");
      if (tail.length > 0) lines.push({ label: part, sides: [symbol("λ"), { ...amount(number("LAMBDA")), unit: "1/V" } as Maths] });
      say(gate, turn * rise(g, s), "V"); say(across, y, "V");
    }
    // The line of each terminal, in terms of the voltages of the nodes.
    for (const k of new Set(at.filter((x) => x !== undefined))) {
      let linear: Linear = { of: new Map(), constant: negative(entry(part, k, n)) };
      for (const i of nodes) if (size(entry(part, k, i)) > 0) linear = plusLinear(linear, { of: new Map([[i, entry(part, k, i)]]), constant: ZERO }, ONE);
      if (linear.of.size === 0 && size(linear.constant) === 0) { lines.push({ label: "the line", sides: [terminalCurrent(part, k), amount(0)] }); continue; }
      const { of, constant: c } = terms(linear, k);
      lines.push({ label: mode === "ac" ? part : "the line", sides: [terminalCurrent(part, k), sum([...of, ...c], amount(0, "A"))] });
    }
    return lines;
  }
}

/** The whole solution as LaTeX, to paste into a document. */
export function stepsToLatex(steps: readonly Step[], heading: string): string {
  const words = (s: string) => latexText(s);
  return ["% Made by Komvos. Needs \\usepackage{amsmath}", ...(heading ? [words(heading), ""] : []), ...steps.flatMap((s, i) =>
    [`\\paragraph{${i + 1}. ${words(s.title)}.} ${words(s.text)}`, linesToLatex(s.lines), ...(s.note ? [words(s.note)] : []), ""])].join("\n");
}
