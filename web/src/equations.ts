// Turns the solver's equations into a table with plain words. No page elements
// here, so it can be tested without a browser.
import { complex, engineering, plain } from "./format";
import type { Equations } from "./protocol";

export type Mode = "dc" | "transient" | "ac";

/** What one part adds to one number of the table. */
export interface Share { readonly part: string; readonly text: string; readonly why: string }

export interface Cell {
  readonly text: string;
  readonly shares: readonly Share[];
}

export interface Row {
  readonly label: string;
  /** One per unknown, then the known side. Undefined where nothing was added. */
  readonly cells: readonly (Cell | undefined)[];
}

export interface Table {
  readonly unknowns: readonly string[];
  readonly rows: readonly Row[];
  /** In an AC sweep the phase follows, on a line of its own. */
  readonly answers: readonly string[];
}

export function makeTable(e: Equations, mode: Mode): Table {
  const size = e.names.length;
  const voltage = (i: number) => e.isVoltage[i] === 1;
  const unit = (row: number, column: number): string =>
    column === size ? (voltage(row) ? "A" : "V") : voltage(row) === voltage(column) ? (voltage(row) ? "S" : "Ω") : "";
  const found = new Map<string, { re: number; im: number; shares: Share[] }>();
  e.entryParts.forEach((part, k) => {
    const row = e.entryRows[k]!, column = e.entryColumns[k]!, re = e.entryValues[2 * k]!, im = e.entryValues[2 * k + 1]!;
    const cell = found.get(`${row},${column}`) ?? { re: 0, im: 0, shares: [] };
    found.set(`${row},${column}`, cell);
    cell.re += re;
    cell.im += im;
    cell.shares.push({ part, text: complex(re, im, unit(row, column)), why: why(part, row, column, re, im) });
  });

  function why(part: string, row: number, column: number, value: number, imaginary: number): string {
    // "D1.rs" is the resistance inside D1.
    const inside = part.endsWith(".rs"), kind = inside ? "R" : part[0]!, known = column === size;
    const twice = mode === "transient" && e.trapezoidal ? "2" : "";
    if (kind === "D" || kind === "Q" || kind === "M" || (kind === "X" && known))
      return known ? "where its straight line starts" : mode !== "ac" ? "slope of its curve at this voltage"
        : imaginary !== 0 ? "its slope and capacitance at the DC answer" : "its slope at the DC answer";
    if (kind === "U") {
      // The output of a gate is a source behind its resistance. A timer has resistors and switches inside.
      if (known) return "its output is 1, so its source is on";
      if (voltage(row) && voltage(column)) return row === column ? "1/R inside it" : "-1/R inside it";
      if (row === column) return "its resistance";
    }
    if (inside && part[0] === "X") return known ? "where its straight line starts" : `${row === column ? "" : "-"}1/R at its output`;
    if (known) return kind === "V" ? "its voltage" : kind === "I" ? "its current" : "what it remembers from the step before";
    if (voltage(row) && !voltage(column)) return e.entryValues[2 * e.entryParts.findIndex((p, k) =>
      p === part && e.entryRows[k] === row && e.entryColumns[k] === column)]! > 0 ? "its current leaves this node" : "its current enters this node";
    if (kind === "X" && !voltage(row)) {
      return value === 1 ? "its output" : value < 0 ? "its gain here, for the + input" : "its gain here, for the - input";
    }
    if (!voltage(row) && voltage(column)) return "the voltage at one of its ends";
    if (voltage(row)) {
      const text = kind === "R" ? "1/R" : mode === "ac" ? "jωC" : `${twice}C/h`;
      return row === column ? text : `-${text}`;
    }
    if (kind === "S") return "its resistance";
    if (kind === "K") return `the coil it is coupled to: ${mode === "ac" ? "-jωM" : `-${twice}M/h`}`;
    return kind === "L" ? (mode === "ac" ? "-jωL" : `-${twice}L/h`) : mode === "ac" ? "-1/(jωC)" : `-h/${twice}C`;
  }

  const rowLabel = (name: string, i: number) => voltage(i) ? `Current balance at ${name}`
    : name[0] === "L" && mode === "dc" ? `No voltage across ${name}` : name[0] === "X" || /^U\w+\.n?q\d?$/.test(name) ? `Output ${name}`.replace(/^Output X/, "Output of X") : `Voltage across ${name}`;
  return {
    unknowns: e.names.map((name, i) => `${voltage(i) ? "V" : "I"}(${name})`),
    rows: e.names.map((name, row) => ({
      label: rowLabel(name, row),
      cells: Array.from({ length: size + 1 }, (_, column) => {
        const cell = found.get(`${row},${column}`);
        return cell && { text: complex(cell.re, cell.im, unit(row, column)), shares: cell.shares };
      }),
    })),
    answers: e.names.map((_, i) => {
      const re = e.solution[2 * i]!, im = e.solution[2 * i + 1]!, u = voltage(i) ? "V" : "A";
      return mode === "ac" ? `${engineering(Math.hypot(re, im), u, 4)}\nat ${plain((Math.atan2(im, re) * 180) / Math.PI, "°")}` : engineering(re, u, 4);
    }),
  };
}

export interface Round {
  readonly number: number;
  readonly volts: readonly string[];
  readonly change: string;
  readonly error: string;
  readonly limited: boolean;
}

const HELP = {
  "gmin-stepping": "an easier circuit, with an extra resistor from every node to ground",
  "source-stepping": "an easier circuit, with its sources turned down",
  settling: "a circuit left to settle over time",
} as const;

/** Newton's rounds on the real circuit, and a line for each kind of help before them.
 *  currents: whether any currents follow a curve, so that their error means something. */
export function makeRounds(e: Equations): { helped: string[]; rounds: Round[]; currents: boolean } {
  const nodes = e.isVoltage.filter((v) => v === 1).length;
  const counts = new Map<keyof typeof HELP, number>();
  const rounds: Round[] = [];
  e.helps.forEach((help, i) => {
    if (help !== "none") return void counts.set(help, (counts.get(help) ?? 0) + 1);
    const change = e.changes[i]!;
    rounds.push({
      number: i + 1,
      volts: Array.from(e.iterationVolts.subarray(i * nodes, (i + 1) * nodes), (v) => engineering(v, "V", 5)),
      change: Number.isFinite(change) ? engineering(change, "V", 3) : "",
      error: engineering(e.currentErrors[i]!, "A", 3),
      limited: e.limited[i] === 1,
    });
  });
  return { helped: [...counts].map(([help, n]) => `${n} rounds went to ${HELP[help]}.`), rounds, currents: e.entryParts.some((p) => /^[DQM]|^X\w+\.rs/.test(p)) };
}
