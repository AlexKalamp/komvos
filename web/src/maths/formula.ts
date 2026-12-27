// The general formula of a voltage, in letters: V(n2) = R2 / (R1 + R2) V1.
//
// The node equations are solved with Cramer's rule, where every number is a sum of products of letters. A resistor
// enters as 1/R, a capacitor as jωC and a coil as 1/(jωL). Then what numerator and denominator share is cancelled.
// The caller must check the result against numbers before showing it.
import { type Complex, type Maths, type Term, J, OMEGA, amount, brackets, fraction, power, row, sum } from "./notation";

/** Products of letters: how often each occurs, by its place in the list of letters, and how often jω does. */
type Product = readonly number[];
/** A sum of products, each with a whole number in front. */
export type Polynomial = ReadonlyMap<string, { readonly times: number; readonly of: Product }>;

const make = (items: Iterable<{ times: number; of: Product }>): Polynomial => {
  const out = new Map<string, { times: number; of: Product }>();
  for (const { times, of } of items) {
    const key = of.join(), before = out.get(key)?.times ?? 0;
    if (before + times === 0) out.delete(key);
    else out.set(key, { times: before + times, of });
  }
  return out;
};
const add = (a: Polynomial, b: Polynomial, times = 1): Polynomial => make([...a.values(), ...[...b.values()].map((t) => ({ ...t, times: t.times * times }))]);
function* products(a: Polynomial, b: Polynomial) {
  for (const x of a.values()) for (const y of b.values()) yield { times: x.times * y.times, of: x.of.map((n, i) => n + y.of[i]!) };
}
const multiply = (a: Polynomial, b: Polynomial): Polynomial => make(products(a, b));
const same = (a: Polynomial, b: Polynomial): boolean => add(a, b, -1).size === 0;

function determinant(m: readonly (readonly Polynomial[])[], one: Polynomial): Polynomial {
  if (m.length === 0) return one;
  return m[0]!.reduce<Polynomial>((total, cell, c) => cell.size === 0 ? total
    : add(total, multiply(cell, determinant(m.slice(1).map((r) => r.filter((_, i) => i !== c)), one)), c % 2 === 0 ? 1 : -1), new Map());
}

/** The largest in dictionary order. */
const leading = (p: Polynomial) => [...p.values()].reduce((a, b) => {
  const i = a.of.findIndex((n, k) => n !== b.of[k]);
  return a.of[i]! > b.of[i]! ? a : b;
});

/** a / b, if it leaves nothing over. */
function divide(a: Polynomial, b: Polynomial): Polynomial | undefined {
  const head = leading(b), out: { times: number; of: Product }[] = [];
  while (a.size > 0) {
    const top = leading(a), of = top.of.map((n, i) => n - head.of[i]!), times = top.times / head.times;
    if (of.some((n) => n < 0) || !Number.isInteger(times)) return undefined;
    out.push({ times, of });
    a = add(a, multiply(b, make([{ times, of }])), -1);
  }
  return make(out);
}

/** The factors of a sum in which no letter is squared. Two factors then have no letter in common, so
 *  it is enough to find which letters hang together. */
function factors(p: Polynomial): Polynomial[] {
  const all = [...p.values()], used = all[0]!.of.flatMap((_, i) => (all.some((t) => t.of[i]! > 0) ? [i] : []));
  if (all.some((t) => t.of.some((n) => n > 1))) return [];
  const group = new Map(used.map((i) => [i, i]));
  const part = (x: number, y: number, a: number, b: number) =>
    make(all.filter((t) => t.of[x] === a && t.of[y] === b).map((t) => ({ times: t.times, of: t.of.map((n, i) => (i === x || i === y ? 0 : n)) })));
  for (const x of used) for (const y of used) {
    if (x >= y || group.get(x) === group.get(y)) continue;
    if (same(multiply(part(x, y, 1, 1), part(x, y, 0, 0)), multiply(part(x, y, 1, 0), part(x, y, 0, 1)))) continue;
    const [from, to] = [group.get(y), group.get(x)!];
    for (const [k, g] of group) if (g === from) group.set(k, to);
  }
  const first = all[0]!.of;
  return [...new Set(group.values())].map((g) => {
    const inside = (i: number) => group.get(i) === g;
    return make(all.filter((t) => t.of.every((n, i) => inside(i) || n === first[i])).map((t) => ({ times: t.times, of: t.of.map((n, i) => (inside(i) ? n : 0)) })));
  });
}

/** A part between two nodes that follows Ohm's law, perhaps with jω. */
export interface Branch {
  readonly name: string;
  readonly type: "R" | "L" | "C";
  readonly letter: Maths;
  readonly a: string;
  readonly b: string;
  /** Ohms, henries or farads. */
  readonly value: number;
}
/** "V" holds V(a) - V(b), and "I" drives a current out of a, through itself, into b. value undefined: a plain connection. */
export interface Source {
  readonly type: "V" | "I";
  readonly a: string;
  readonly b: string;
  readonly drive?: { readonly name: string; readonly letter: Maths; readonly value: Complex };
}

export interface Formula {
  readonly node: string;
  /** Of the voltage, or of the voltage divided by the only source. */
  readonly over: Maths;
  /** Undefined for 1. */
  readonly under: Maths | undefined;
  /** The only source, if there is just one. */
  readonly source: Source["drive"];
  /** How many products there are above and below the line. */
  readonly length: number;
  /** Its value, from the numbers of the parts, in volts. */
  readonly value: Complex;
}

/** The most unknowns, and the longest formula that is still of use. */
const MOST_UNKNOWNS = 4, LONGEST = 12;

const times = ([a, b]: Complex, [c, d]: Complex): Complex => [a * c - b * d, a * d + b * c];
const over = ([a, b]: Complex, [c, d]: Complex): Complex => [(a * c + b * d) / (c * c + d * d), (b * c - a * d) / (c * c + d * d)];

/** Formulas for every node whose voltage is not simply that of a source. "0" is ground.
 *  omega: radians per second, or 0 for DC. */
export function formulas(nodes: readonly string[], branches: readonly Branch[], sources: readonly Source[], omega: number): Formula[] | undefined {
  const drives = sources.flatMap((s) => (s.drive ? [s.drive] : []));
  // The letters: each branch, then each source, then jω.
  const letters = branches.length + drives.length, one: Product = Array<number>(letters + 1).fill(0);
  const letter = (i: number, n = 1): Polynomial => make([{ times: 1, of: one.map((_, k) => (k === i ? n : 0)) }]);
  const none: Polynomial = new Map(), unit = make([{ times: 1, of: one }]);

  // Each node is some base node plus voltages of sources.
  const place = new Map<string, { base: string; rise: Polynomial }>(["0", ...nodes].map((n) => [n, { base: n, rise: none }]));
  const driven = (s: Source): Polynomial => (s.drive ? letter(branches.length + drives.indexOf(s.drive)) : none);
  for (const s of sources) {
    if (s.type !== "V") continue;
    let from = place.get(s.a)!, to = place.get(s.b)!, rise = driven(s); // V(a) = V(b) + rise
    if (from.base === to.base) return undefined;
    if (from.base === "0") { [from, to] = [to, from]; rise = add(none, rise, -1); }
    // base(from) = base(to) + rise(to) + rise - rise(from)
    const shift = add(add(to.rise, rise), from.rise, -1), old = from.base;
    for (const [n, p] of place) if (p.base === old) place.set(n, { base: to.base, rise: add(p.rise, shift) });
  }
  const bases = [...new Set([...place.values()].map((p) => p.base))].filter((b) => b !== "0");
  if (bases.length === 0 || bases.length > MOST_UNKNOWNS) return undefined;

  const matrix = bases.map(() => bases.map(() => none)), known = bases.map(() => none);
  const leaves = (node: string, column: string, value: Polynomial, sign: number) => {
    const r = bases.indexOf(node), c = bases.indexOf(column);
    if (r >= 0 && c >= 0) matrix[r]![c] = add(matrix[r]![c]!, value, sign);
  };
  branches.forEach((branch, i) => {
    const a = place.get(branch.a)!, b = place.get(branch.b)!, y = letter(i);
    if (a.base === b.base) return; // its current stays inside, and is fixed by the sources
    for (const [here, there] of [[a, b], [b, a]] as const) {
      leaves(here.base, here.base, y, 1);
      leaves(here.base, there.base, y, -1);
      const r = bases.indexOf(here.base);
      if (r >= 0) known[r] = add(known[r]!, multiply(y, add(here.rise, there.rise, -1)), -1);
    }
  });
  for (const s of sources) {
    if (s.type !== "I") continue;
    for (const [node, sign] of [[s.a, -1], [s.b, 1]] as const) {
      const r = bases.indexOf(place.get(node)!.base);
      if (r >= 0) known[r] = add(known[r]!, driven(s), sign);
    }
  }
  const below = determinant(matrix, unit);
  if (below.size === 0 || below.size > 400) return undefined;
  const shared = factors(below);

  // Numbers for the letters as they are in the equations: conductances, and jω times farads.
  const jw: Complex = [0, omega];
  const conductance = (b: Branch): Complex => (b.type === "R" ? [1 / b.value, 0] : b.type === "C" ? times(jw, [b.value, 0]) : over([1, 0], times(jw, [b.value, 0])));
  const numbers = [...branches.map(conductance), ...drives.map((d) => d.value)];
  const evaluate = (p: Polynomial): Complex => [...p.values()].reduce<Complex>((total, t) => {
    let v: Complex = [t.times, 0];
    numbers.forEach((n, i) => { for (let k = 0; k < t.of[i]!; ++k) v = times(v, n); });
    return [total[0] + v[0], total[1] + v[1]];
  }, [0, 0]);

  return nodes.filter((n) => place.get(n)!.base !== "0").map((node) => {
    const { base, rise } = place.get(node)!, column = bases.indexOf(base);
    let top = determinant(matrix.map((r, i) => r.map((cell, c) => (c === column ? known[i]! : cell))), unit), bottom = below;
    top = add(top, multiply(rise, below));
    for (const f of shared) {
      const smaller = divide(top, f);
      if (!smaller) continue;
      top = smaller;
      bottom = divide(bottom, f)!;
    }
    const value = over(evaluate(top), evaluate(bottom));
    // From conductances to R, L and C.
    const natural = (p: Polynomial): Polynomial => make([...p.values()].map((t) => {
      const of = [...t.of];
      branches.forEach((b, i) => {
        if (b.type !== "C") of[i] = -t.of[i]!;
        if (b.type !== "R") of[letters]! += b.type === "C" ? t.of[i]! : -t.of[i]!;
      });
      return { times: t.times, of };
    }));
    let [upper, lower] = [natural(top), natural(bottom)];
    const lone = drives.length === 1 ? drives[0] : undefined;
    if (upper.size > 0) {
      const all = [...upper.values(), ...lower.values()];
      const least = one.map((_, i) => (lone && i === branches.length ? 0 : Math.min(...all.map((t) => t.of[i]!))));
      if (lone) least[branches.length] = 0;
      const strip = (p: Polynomial, also: number) => make([...p.values()].map((t) => ({ times: t.times, of: t.of.map((n, i) => n - least[i]! - (i === branches.length ? also : 0)) })));
      [upper, lower] = [strip(upper, lone ? 1 : 0), strip(lower, 0)];
    }
    const names = [...branches.map((b) => b.letter), ...drives.map((d) => d.letter)];
    // Letters in the order R, L, C, then the sources.
    const order = names.map((_, i) => i).sort((i, k) => rank(i) - rank(k) || i - k);
    function rank(i: number): number { return i >= branches.length ? 3 : "RLC".indexOf(branches[i]!.type); }
    const lowerIsOne = lower.size === 1 && [...lower.values()].every((t) => t.times === 1 && t.of.every((n) => n === 0));
    return { node, over: write(upper, names, order), under: lowerIsOne ? undefined : write(lower, names, order), source: lone, length: upper.size + lower.size, value };
  });
}
export const tooLong = (f: Formula): boolean => f.length > LONGEST;

/** Sorted by powers of jω: 1 + jω(R1 C1 + R2 C1) - ω² L1 C1. */
function write(p: Polynomial, names: readonly Maths[], order: readonly number[]): Maths {
  const last = names.length, groups = new Map<number, Term[]>();
  const sorted = [...p.values()].sort((a, b) => a.of[last]! - b.of[last]! || order.map((i) => b.of[i]! - a.of[i]!).find((d) => d !== 0) || 0);
  for (const t of sorted) {
    const letters = order.flatMap((i) => (t.of[i] === 0 ? [] : [t.of[i] === 1 ? names[i]! : power(names[i]!, amount(t.of[i]!))]));
    const count = Math.abs(t.times);
    const term = { minus: t.times < 0, value: row(...(count !== 1 || letters.length === 0 ? [amount(count)] : []), ...letters) };
    groups.set(t.of[last]!, [...(groups.get(t.of[last]!) ?? []), term]);
  }
  return sum([...groups].flatMap(([n, terms]) => {
    if (n === 0) return terms;
    // j squared is -1.
    const down = n % 4 >= 2, front = [...(n % 2 === 1 ? [J] : []), n === 1 ? OMEGA : power(OMEGA, amount(n))];
    const lone = terms.length === 1 ? terms[0]! : undefined;
    const plainOne = lone && lone.value.kind === "number";
    return [{ minus: down !== (lone?.minus ?? false), value: row(...front, ...(plainOne ? [] : [lone ? lone.value : brackets(sum(terms))])) }];
  }));
}

export function asEquation(f: Formula, voltage: Maths): { left: Maths; right: Maths } {
  const ratio = f.under ? fraction(f.over, f.under) : f.over;
  if (!f.source) return { left: voltage, right: ratio };
  return { left: fraction(voltage, f.source.letter), right: ratio };
}
