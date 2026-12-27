// Reads formulas back, from the copied LaTeX and from what the browser draws, to check that both say the same and
// that it is true. Written apart from the code that makes them.
import type { Tree } from "../src/maths/notation";

export type Atom = ["number", string] | ["unit", string] | ["symbol", string, string] | ["sign", string]
  | ["fraction", Atom[], Atom[]] | ["brackets", Atom[]] | ["power", Atom, Atom[]] | ["matrix", Atom[][][]];

export function readTree(t: Tree): Atom[] {
  const inside = () => (t.children ?? []).flatMap(readTree);
  const kids = t.children ?? [];
  switch (t.tag) {
    case "mrow": {
      const all = inside(), open = all[0], close = all.at(-1);
      if (open?.[0] === "sign" && open[1] === "(" && close?.[1] === ")") return [["brackets", all.slice(1, -1)]];
      if (open?.[0] === "sign" && open[1] === "[") return all.slice(1, -1);
      return all;
    }
    case "mi": return t.text === "tanh" ? [["sign", "tanh"]] : [["symbol", t.text!, ""]];
    case "mo": return [["sign", t.text!]];
    case "mn": return t.text!.startsWith("−") ? [["sign", "−"], ["number", t.text!.slice(1)]] : [["number", t.text!]];
    case "mtext": return [["unit", t.text!]];
    case "mspace": return [];
    case "msub": return [["symbol", kids[0]!.text!, kids[1]!.text!]];
    case "msup": return [["power", readTree(kids[0]!)[0]!, readTree(kids[1]!)]];
    case "mfrac": return [["fraction", readTree(kids[0]!), readTree(kids[1]!)]];
    case "mtable": return [["matrix", kids.map((r) => r.children!.map((c) => readTree(c.children![0]!)))]];
    default: throw new Error(`unknown element ${t.tag}`);
  }
}

const LETTERS: Record<string, string> = { "\\omega": "ω", "\\beta": "β", "\\lambda": "λ" };
const SIGNS: Record<string, string> = { "\\cdot": "·", "\\approx": "≈", "\\angle": "∠", "\\times": "×", "\\tanh": "tanh", "-": "−", "+": "+", "=": "=", ",": "," };

export function readLatex(text: string): Atom[] {
  const words = text.match(/\\(?:left\(|right\)|begin\{bmatrix\}|end\{bmatrix\}|\\|[a-zA-Z]+|.)|[\d.]+|[^\s]/g) ?? [];
  let at = 0;
  /** What stands between braces, as it is written. */
  const raw = (): string => {
    if (words[at++] !== "{") throw new Error(`expected { in ${text}`);
    let out = "";
    for (let deep = 1; ; ++at) {
      const w = words[at]!;
      if (w === undefined) throw new Error(`open brace in ${text}`);
      deep += w === "{" ? 1 : w === "}" ? -1 : 0;
      if (deep === 0) { ++at; return out.replace("^2", "²").replace("-", "−"); }
      out += w === "\\_" ? "_" : w === "\\mu" ? "µ" : w === "\\Omega" ? "Ω" : w === "\\mathrm" || w === "{" || w === "}" ? "" : w;
    }
  };
  const group = (): Atom[] => {
    if (words[at++] !== "{") throw new Error(`expected { in ${text}`);
    const out = many("}");
    ++at;
    return out;
  };
  const one = (): Atom | undefined => {
    const w = words[at++]!;
    if (/^[\d.]+$/.test(w)) return ["number", w];
    if (w === "\\,") return undefined;
    if (w === "\\frac") return ["fraction", group(), group()];
    if (w === "\\left(") { const inner = many("\\right)"); ++at; return ["brackets", inner]; }
    if (w === "\\begin{bmatrix}") {
      const rows: Atom[][][] = [[]];
      for (;;) {
        rows.at(-1)!.push(many("&", "\\\\", "\\end{bmatrix}"));
        const end = words[at++];
        if (end === "\\end{bmatrix}") return ["matrix", rows];
        if (end === "\\\\") rows.push([]);
      }
    }
    if (w === "\\mathrm") { const name = raw(); return name === "j" ? ["symbol", "j", ""] : ["unit", name]; }
    if (SIGNS[w]) return ["sign", SIGNS[w]];
    if (/^[A-Za-z]$/.test(w) || LETTERS[w]) {
      if (words[at] !== "_") return ["symbol", LETTERS[w] ?? w, ""];
      ++at;
      return ["symbol", LETTERS[w] ?? w, raw()];
    }
    throw new Error(`cannot read ${w} in ${text}`);
  };
  function many(...ends: string[]): Atom[] {
    const out: Atom[] = [];
    while (at < words.length && !ends.includes(words[at]!)) {
      if (words[at] === "^") {
        ++at;
        if (words[at + 1] === "\\circ") { raw(); out.push(["unit", "°"]); continue; }
        out.push(["power", out.pop()!, group()]);
        continue;
      }
      const w = words[at], atom = one();
      if (atom) out.push(atom);
      else if (w !== "\\,") throw new Error(`nothing at ${w}`);
    }
    return out;
  }
  const out = many();
  if (at < words.length) throw new Error(`left over: ${words.slice(at).join(" ")}`);
  return out;
}

export type Complex = [number, number];
/** size: how large its terms were, to judge rounding by. */
export interface Value { v: Complex; size: number }
const PREFIX: Record<string, number> = { f: -15, p: -12, n: -9, µ: -6, m: -3, k: 3, M: 6, G: 9, T: 12 };
const mul = ([a, b]: Complex, [c, d]: Complex): Complex => [a * c - b * d, a * d + b * c];
const div = ([a, b]: Complex, [c, d]: Complex): Complex => [(a * c + b * d) / (c * c + d * d), (b * c - a * d) / (c * c + d * d)];
const abs = ([a, b]: Complex) => Math.hypot(a, b);

/** The value of one side, or undefined if it has a letter without a value. */
export function evaluate(atoms: Atom[], letters: ReadonlyMap<string, Complex>): Value | undefined {
  const angle = atoms.findIndex((a) => a[0] === "sign" && a[1] === "∠");
  if (angle >= 0) {
    const r = evaluate(atoms.slice(0, angle), letters)!, d = Number(atoms.slice(angle + 1).filter((a) => a[0] !== "unit").map((a) => (a[1] === "−" ? "-" : a[1])).join(""));
    return { v: mul(r.v, [Math.cos((d * Math.PI) / 180), Math.sin((d * Math.PI) / 180)]), size: abs(r.v) };
  }
  let total: Complex = [0, 0], size = 0;
  let product: Value | undefined, down = 1, missing = false, tanh = false;
  const close = () => {
    if (!product) return;
    total = [total[0] + down * product.v[0], total[1] + down * product.v[1]];
    size += product.size;
    product = undefined;
    down = 1;
  };
  const times = (x: Value | undefined) => {
    if (!x) return void (missing = true);
    if (tanh) { x = { v: [Math.tanh(x.v[0]), 0], size: 1 }; tanh = false; }
    product = product ? { v: mul(product.v, x.v), size: product.size * x.size } : x;
  };
  const value = (a: Atom): Value | undefined => {
    if (a[0] === "number") return { v: [Number(a[1]), 0], size: Math.abs(Number(a[1])) };
    if (a[0] === "symbol") { const v = letters.get(a[2] === "" ? a[1] : `${a[1]}_${a[2]}`); return v && { v, size: abs(v) }; }
    if (a[0] === "brackets") return evaluate(a[1], letters);
    if (a[0] === "fraction") {
      const x = evaluate(a[1], letters), y = evaluate(a[2], letters);
      return x && y && { v: div(x.v, y.v), size: (x.size * y.size) / abs(y.v) ** 2 };
    }
    if (a[0] === "power") {
      const x = value(a[1]), n = evaluate(a[2], letters);
      if (!x || !n) return undefined;
      const v = x.v[1] === 0 ? [x.v[0] ** n.v[0], 0] as Complex : Array.from({ length: n.v[0] }).reduce<Complex>((t) => mul(t, x.v), [1, 0]);
      return { v, size: Math.max(abs(v) * (1 + n.size), x.size ** n.v[0]) };
    }
    throw new Error(`no value for ${JSON.stringify(a)}`);
  };
  for (const a of atoms) {
    if (a[0] === "sign") {
      if (a[1] === "+" || a[1] === "−") { close(); down = a[1] === "−" ? -1 : 1; }
      else if (a[1] === "tanh") tanh = true;
      else if (a[1] === "×" || a[1] === "·") continue;
      else throw new Error(`unexpected ${a[1]}`);
    } else if (a[0] === "unit") {
      // A unit belongs to the number before it. Only its prefix matters here.
      const u = a[1], prefix = u.length > 1 && /^[fpnµmkMGT][VAΩSFHs]/.test(u) ? PREFIX[u[0]!]! : 0;
      times({ v: [10 ** prefix, 0], size: 10 ** prefix });
    } else times(value(a));
  }
  close();
  return missing ? undefined : { v: total, size };
}
