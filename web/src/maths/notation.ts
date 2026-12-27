// Mathematics as data. The page (MathML, which browsers draw themselves) and the copied LaTeX are both
// written from the same data, so they cannot say different things.
import { engineering, plain } from "../format";

export type Maths =
  /** A letter with an index: V with n2, or R with 1. */
  | { readonly kind: "symbol"; readonly base: string; readonly index: string }
  /** 2.5 mA, or 1.2 times ten to the power -20 A. */
  | { readonly kind: "number"; readonly digits: string; readonly power: number; readonly unit: string }
  | { readonly kind: "sign"; readonly text: Sign }
  | { readonly kind: "row"; readonly items: readonly Maths[] }
  | { readonly kind: "fraction"; readonly over: Maths; readonly under: Maths }
  | { readonly kind: "brackets"; readonly inner: Maths }
  | { readonly kind: "power"; readonly base: Maths; readonly to: Maths }
  | { readonly kind: "matrix"; readonly rows: readonly (readonly Maths[])[] };

const SIGNS = { "+": "+", "−": "-", "=": "=", "≈": "\\approx", "·": "\\cdot", "∠": "\\angle", ",": ",", tanh: "\\tanh" } as const;
export type Sign = keyof typeof SIGNS;

export const symbol = (base: string, index = ""): Maths => ({ kind: "symbol", base, index });
export const sign = (text: Sign): Maths => ({ kind: "sign", text });
export const row = (...items: Maths[]): Maths => (items.length === 1 ? items[0]! : { kind: "row", items });
export const fraction = (over: Maths, under: Maths): Maths => ({ kind: "fraction", over, under });
export const brackets = (inner: Maths): Maths => ({ kind: "brackets", inner });
export const power = (base: Maths, to: Maths): Maths => ({ kind: "power", base, to });

/** Significant digits on show. The work behind them keeps all sixteen. */
const DIGITS = 5;

/** A real number with its unit. */
export function amount(value: number, unit = "", digits = DIGITS): Maths {
  const [number, own = ""] = (unit === "°" ? plain(value, "", digits).trim() + " °" : unit === "" ? String(Number(value.toPrecision(digits))) : engineering(value, unit, digits)).split(" ") as [string, string?];
  const [mantissa, exponent = "0"] = number.split("e") as [string, string?];
  return { kind: "number", digits: mantissa, power: Number(exponent), unit: own };
}

/** A term of a sum. The minus sign stands apart, so that a sum can use it. */
export interface Term { readonly minus: boolean; readonly value: Maths }
export const plus = (value: Maths): Term => ({ minus: false, value });
export const minus = (value: Maths): Term => ({ minus: true, value });
export const flip = (t: Term): Term => ({ ...t, minus: !t.minus });

export function sum(terms: readonly Term[], empty: Maths = amount(0)): Maths {
  if (terms.length === 0) return empty;
  return row(...terms.flatMap(({ minus: down, value }, i) => [...(down ? [sign("−")] : i > 0 ? [sign("+")] : []), value]));
}
/** The same, as a factor of something else. */
export const factor = (terms: readonly Term[]): Maths => (terms.length === 1 && !terms[0]!.minus ? terms[0]!.value : brackets(sum(terms)));

export const J = symbol("j"), OMEGA = symbol("ω");

/** Complex numbers, as [real, imaginary]. */
export type Complex = readonly [number, number];
export const size = ([a, b]: Complex): number => Math.hypot(a, b);

/** A quantity that may be complex: 2.5 mA, j628 µS or (1 + j0.6) mS. */
export function quantity([re, im]: Complex, unit = ""): Term {
  // The smaller half is left out once it is too small for the digits on show.
  const least = 1e-6 * Math.max(Math.abs(re), Math.abs(im));
  if (Math.abs(im) <= least) return { minus: re < 0, value: amount(Math.abs(re), unit) };
  if (Math.abs(re) <= least) return { minus: im < 0, value: row(J, amount(Math.abs(im), unit)) };
  // Both halves share one prefix.
  const largest = Math.max(Math.abs(re), Math.abs(im)), whole = amount(largest, unit) as Maths & { kind: "number" };
  const scale = largest / (Number(whole.digits) * 10 ** whole.power), digits = (v: number) => amount(Math.abs(v) / scale);
  const inner = brackets(row(...(re < 0 ? [sign("−")] : []), digits(re), sign(im < 0 ? "−" : "+"), J, digits(im)));
  // The unit alone, behind the brackets.
  return plus(whole.unit === "" ? inner : row(inner, { kind: "number", digits: "", power: 0, unit: whole.unit }));
}

/** Size and angle: 0.7071 V at -45°. */
export const polar = (value: Complex, unit = ""): Maths =>
  row(amount(size(value), unit), sign("∠"), amount(Number(((Math.atan2(value[1], value[0]) * 180) / Math.PI).toFixed(3)), "°"));

/** A line of a derivation: things that equal each other. */
export interface Line {
  /** What it is about, in a word or two. */
  readonly label?: string;
  readonly sides: readonly Maths[];
  /** The last side is rounded. */
  readonly about?: boolean;
}
const joint = (line: Line, i: number): Sign => (line.about && i === line.sides.length - 1 ? "≈" : "=");

// ---- LaTeX

const SPECIAL: Record<string, string> = { "\\": "\\textbackslash{}", "~": "\\textasciitilde{}", "^": "\\textasciicircum{}",
  "−": "$-$", "Ω": "$\\Omega$", "µ": "$\\mu$", "°": "$^\\circ$", "ω": "$\\omega$", "·": "$\\cdot$" };
/** Words, with everything that LaTeX would take for a command made harmless. */
export const latexText = (text: string): string => text.replace(/[\\~^−Ωµ°ω·&%$#_{}]/g, (c) => SPECIAL[c] ?? `\\${c}`);
const latexUnit = (unit: string): string => (unit === "°" ? "^{\\circ}" : `\\mathrm{${unit.replace("µ", "\\mu ").replace("Ω", "\\Omega").replace("²", "^{2}")}}`);

export function toLatex(m: Maths): string {
  switch (m.kind) {
    case "symbol": {
      const base = ({ ω: "\\omega", j: "\\mathrm{j}", β: "\\beta", λ: "\\lambda" } as Record<string, string>)[m.base] ?? m.base;
      const index = m.index.replace(/[\\{}$&#%^~]/g, "").replace(/_/g, "\\_").replace("−", "-");
      return m.index === "" ? base : `${base}_{${/^\d+$/.test(index) ? index : `\\mathrm{${index}}`}}`;
    }
    case "number": {
      const number = m.digits + (m.power === 0 ? "" : ` \\times 10^{${m.power}}`);
      return m.unit === "" ? number : `${number}${m.unit === "°" ? "" : "\\,"}${latexUnit(m.unit)}`;
    }
    case "sign": return SIGNS[m.text];
    case "row": return m.items.map(toLatex).join(" ");
    case "fraction": return `\\frac{${toLatex(m.over)}}{${toLatex(m.under)}}`;
    case "brackets": return `\\left(${toLatex(m.inner)}\\right)`;
    case "power": return `${toLatex(m.base)}^{${toLatex(m.to)}}`;
    case "matrix": return `\\begin{bmatrix} ${m.rows.map((r) => r.map(toLatex).join(" & ")).join(" \\\\ ")} \\end{bmatrix}`;
  }
}

/** Lines below each other, with their equals signs aligned. Needs the package amsmath, as nearly every document has. */
export function linesToLatex(lines: readonly Line[]): string {
  const one = (line: Line) => line.sides.map((side, i) => (i === 0 ? toLatex(side) : `${line.sides.length > 1 && i === 1 ? "&" : ""}${SIGNS[joint(line, i)]} ${toLatex(side)}`)).join(" ")
    + (line.label ? ` && \\text{${latexText(line.label)}}` : "");
  return `\\[\n\\begin{aligned}\n${lines.map(one).join(" \\\\\n")}\n\\end{aligned}\n\\]`;
}

// ---- MathML

/** An element of the page, still as data, so that it can be tested without a browser. */
export interface Tree { readonly tag: string; readonly text?: string; readonly children?: readonly Tree[]; readonly attributes?: Readonly<Record<string, string>> }
const leaf = (tag: string, text: string, attributes?: Tree["attributes"]): Tree => ({ tag, text, ...(attributes && { attributes }) });
const node = (tag: string, ...children: Tree[]): Tree => ({ tag, children });
const THIN = { tag: "mspace", attributes: { width: "0.17em" } } as const;

export function toTree(m: Maths): Tree {
  switch (m.kind) {
    case "symbol": {
      const base = leaf("mi", m.base, m.base === "j" ? { mathvariant: "normal" } : undefined);
      return m.index === "" ? base : node("msub", base, leaf("mtext", m.index));
    }
    case "number": {
      const number = [...(m.digits === "" ? [] : [leaf("mn", m.digits.replace("-", "−"))]),
        ...(m.power === 0 ? [] : [leaf("mo", "×"), node("msup", leaf("mn", "10"), leaf("mn", String(m.power).replace("-", "−")))]),
        ...(m.unit === "" ? [] : [...(m.unit === "°" ? [] : [THIN]), leaf("mtext", m.unit)])];
      return node("mrow", ...number);
    }
    case "sign": return leaf(m.text === "tanh" ? "mi" : "mo", m.text);
    case "row": return node("mrow", ...m.items.map(toTree));
    case "fraction": return node("mfrac", toTree(m.over), toTree(m.under));
    case "brackets": return node("mrow", leaf("mo", "("), toTree(m.inner), leaf("mo", ")"));
    case "power": return node("msup", toTree(m.base), toTree(m.to));
    case "matrix": return node("mrow", leaf("mo", "["), node("mtable", ...m.rows.map((r) => node("mtr", ...r.map((c) => node("mtd", toTree(c)))))), leaf("mo", "]"));
  }
}
export const lineToTree = (line: Line): Tree =>
  node("mrow", ...line.sides.flatMap((side, i) => (i === 0 ? [toTree(side)] : [leaf("mo", joint(line, i)), toTree(side)])));
