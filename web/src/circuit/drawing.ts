// The drawing: parts and wires on a grid. Everything here is plain data and
// pure functions, so it can be tested without a browser.
//
// Coordinates are whole grid steps, with y pointing down. Things connect only
// where wire ends or pins share a point. normalise() splits wires wherever
// another wire or a pin touches them, so wires that merely cross stay separate.

import type { Instruments } from "../live/instruments";
import { CHIPS, CHIP_KINDS, isChip } from "./chips";
import { type Model, OPAMP5_PINS, boxPins, readPlaced, twin } from "./imported";
import type { SpectrumSettings } from "./spectrum";
import type { SweepSettings } from "./sweep";

/** D is a diode, Z a Zener diode, E an LED, Q an NPN transistor, B a PNP, M an NMOS,
 *  P a PMOS, X an op-amp, S a switch, K a potentiometer and T a transformer. O is an
 *  oscilloscope, U a voltmeter, A an ammeter and N the label of a net. The logic chips have longer codes: see chips.ts.
 *  SUB is a part from a manufacturer's model file, with whatever symbol suits it: see imported.ts. */
export const KINDS = ["R", "C", "L", "V", "I", "D", "Z", "E", "Q", "B", "M", "P", "X", "S", "K", "T", "O", "U", "A", "G", "N", "SUB", ...CHIP_KINDS] as const;
export type Kind = (typeof KINDS)[number];

/** How a part's name begins. As in SPICE, D is any diode, Q any transistor and M any
 *  MOSFET, and U any chip. A potentiometer becomes two resistors in the netlist, so it is an RP. An imported part is an X, like an op-amp. */
export const letterOf = (kind: Kind): string => isChip(kind) ? "U" : ({ P: "M", Z: "D", E: "D", B: "Q", K: "RP", O: "SC", U: "VM", A: "AM", N: "NL", SUB: "X" } as Partial<Record<Kind, string>>)[kind] ?? kind;

export const isMosfet = (kind: Kind): boolean => kind === "M" || kind === "P";
export const isBipolar = (kind: Kind): boolean => kind === "Q" || kind === "B";
export const isDiode = (kind: Kind): boolean => kind === "D" || kind === "Z" || kind === "E";
export type Point = readonly [x: number, y: number];
/** A straight horizontal or vertical stretch. */
export type Wire = readonly [x1: number, y1: number, x2: number, y2: number];

export interface Part {
  readonly kind: Kind;
  /** Unique, as in "R1". It is also the name in the netlist. */
  readonly name: string;
  /** Centre of the part, or the pin of a ground symbol or label. */
  readonly x: number;
  readonly y: number;
  /** Quarter turns clockwise. */
  readonly rot: number;
  /** As in the netlist: "4.7k", "1u IC=2", "5 AC 1" or "SIN(0 1 1k)", or the
   *  model of a diode, transistor or op-amp: "IS=10f N=1". A switch has "OPEN AT=1m",
   *  a potentiometer "R=10k POS=50" and a transformer "RATIO=10 L=1 K=0.99".
   *  A chip has "VDD=5 ROUT=50 TD=10n", and a label the name it gives. An imported part says which model it uses. Empty for ground and instruments. */
  readonly value: string;
}

/** What Run works out. */
export interface Analysis {
  readonly type: "dc" | "transient" | "ac";
  /** Length of a transient in seconds, as typed. Empty lets the solver choose. */
  readonly stop: string;
  /** "zero" starts each capacitor and inductor at its starting value, which is
   *  zero unless given. "steady" starts from the DC answer. */
  readonly start: "zero" | "steady";
  /** Ends of an AC sweep in hertz, as typed. Empty means 1 Hz and 1 MHz. */
  readonly from: string;
  readonly to: string;
  /** Kept while switched off, so that switching it on again brings it back. */
  readonly sweep?: SweepSettings;
  /** Likewise. Only for a transient. */
  readonly spectrum?: SpectrumSettings;
}

export interface Drawing {
  readonly title: string;
  readonly parts: readonly Part[];
  readonly wires: readonly Wire[];
  readonly analysis: Analysis;
  /** The clip-on probes and the settings of the oscilloscope. */
  readonly instruments?: Instruments;
  /** What came from model files. */
  readonly models?: readonly Model[];
}

export const DC: Analysis = { type: "dc", stop: "", start: "zero", from: "", to: "" };
export const EMPTY: Drawing = { title: "Untitled circuit", parts: [], wires: [], analysis: DC };

/** Distance from a part's centre to each pin. */
const REACH = 2;

export const key = (p: Point): string => `${p[0]},${p[1]}`;
export const same = (a: Point, b: Point): boolean => a[0] === b[0] && a[1] === b[1];
export const ends = (w: Wire): [Point, Point] => [[w[0], w[1]], [w[2], w[3]]];

/**
 * In netlist order. The first pin is the "+" of a voltage source, the tail of a
 * current source's arrow and the anode of a diode. A transistor has collector,
 * base and emitter, a MOSFET drain, gate and source. An op-amp has its + input,
 * - input and output. A potentiometer has one end, its slider and the other end. A
 * transformer has two pins for each coil, first the one with the dot. An oscilloscope has
 * four inputs, a chip its pins as in chips.ts, an imported part those of its symbol, a voltmeter its red and black lead. Current counts into the first pin of an ammeter.
 */
export function pins(part: Part): Point[] {
  if (part.kind === "G" || part.kind === "N") return [[part.x, part.y]];
  const own = twin(part);
  if (own) return pins(own);
  const [dx, dy] = [[1, 0], [0, 1], [-1, 0], [0, -1]][part.rot % 4] as [number, number];
  if (isBipolar(part.kind) || isMosfet(part.kind)) {
    // A PMOS is drawn with its source at the top, and a PNP with its emitter, where the higher voltage usually is.
    const side = part.kind === "P" || part.kind === "B" ? -REACH : REACH;
    return [[part.x + side * dy, part.y - side * dx], [part.x - REACH * dx, part.y - REACH * dy], [part.x - side * dy, part.y + side * dx]];
  }
  const turned = (x: number, y: number): Point => [part.x + x * dx - y * dy, part.y + x * dy + y * dx];
  if (isChip(part.kind)) return CHIPS[part.kind].pins.map(({ at }) => turned(...at));
  if (part.kind === "SUB") {
    const placed = readPlaced(part.value);
    return (placed?.look === "OPAMP5" ? OPAMP5_PINS : boxPins(placed?.pins.length ?? 0)).map(([x, y]) => turned(x, y));
  }
  // Drawn pointing right, with the - input above the + input.
  if (part.kind === "X") return [turned(-REACH, 1), turned(-REACH, -1), turned(REACH, 0)];
  if (part.kind === "O") return [turned(-REACH, -2), turned(-REACH, -1), turned(-REACH, 1), turned(-REACH, 2)];
  if (part.kind === "K") return [turned(-REACH, 0), turned(0, -REACH), turned(REACH, 0)];
  if (part.kind === "T") return [turned(-REACH, -REACH), turned(-REACH, REACH), turned(REACH, -REACH), turned(REACH, REACH)];
  return [[part.x - REACH * dx, part.y - REACH * dy], [part.x + REACH * dx, part.y + REACH * dy]];
}

export function onWire([x, y]: Point, [x1, y1, x2, y2]: Wire): boolean {
  return x1 === x2
    ? x === x1 && y >= Math.min(y1, y2) && y <= Math.max(y1, y2)
    : y === y1 && x >= Math.min(x1, x2) && x <= Math.max(x1, x2);
}

/** True if a wire ending at this point would connect to something. */
export function connects(d: Drawing, p: Point): boolean {
  return d.parts.some((part) => pins(part).some((q) => same(p, q))) || d.wires.some((w) => onWire(p, w));
}

/** How many wire ends and pins meet at each point. */
export function meetings(d: Drawing): Map<string, { wires: number; pins: number }> {
  const out = new Map<string, { wires: number; pins: number }>();
  const at = (p: Point) => {
    const found = out.get(key(p)) ?? { wires: 0, pins: 0 };
    out.set(key(p), found);
    return found;
  };
  for (const w of d.wires) for (const p of ends(w)) at(p).wires++;
  for (const part of d.parts) for (const p of pins(part)) at(p).pins++;
  return out;
}

/**
 * Rewrites the wires in a standard form with the same connections: split at
 * every connection, with no overlaps, and otherwise as long as possible.
 */
export function normalise(d: Drawing): Drawing {
  const pinKeys = new Set(d.parts.flatMap(pins).map(key));
  // Cut points sorted by line, so each wire only looks at its own row or column.
  const rows = new Map<number, Set<number>>(), columns = new Map<number, Set<number>>();
  const addTo = (map: Map<number, Set<number>>, line: number, at: number) =>
    map.set(line, (map.get(line) ?? new Set()).add(at));
  for (const [x, y] of [...d.wires.flatMap(ends), ...d.parts.flatMap(pins)]) {
    addTo(rows, y, x);
    addTo(columns, x, y);
  }

  const pieces = new Map<string, Wire>();
  for (const [x1, y1, x2, y2] of d.wires) {
    const horizontal = y1 === y2;
    const [from, to] = horizontal ? [Math.min(x1, x2), Math.max(x1, x2)] : [Math.min(y1, y2), Math.max(y1, y2)];
    const cuts = [...(horizontal ? rows.get(y1)! : columns.get(x1)!)].filter((c) => c >= from && c <= to);
    cuts.sort((a, b) => a - b);
    for (let i = 1; i < cuts.length; ++i) {
      const piece: Wire = horizontal ? [cuts[i - 1]!, y1, cuts[i]!, y1] : [x1, cuts[i - 1]!, x1, cuts[i]!];
      pieces.set(piece.join(), piece);
    }
  }

  const count = new Map<string, number>();
  for (const w of pieces.values()) for (const p of ends(w)) count.set(key(p), (count.get(key(p)) ?? 0) + 1);
  const isHorizontal = (w: Wire) => w[1] === w[3];
  const sorted = [...pieces.values()].sort((a, b) =>
    Number(isHorizontal(a)) - Number(isHorizontal(b)) ||
    (isHorizontal(a) ? a[1] - b[1] || a[0] - b[0] : a[0] - b[0] || a[1] - b[1]));
  const wires: Wire[] = [];
  for (const w of sorted) {
    const last = wires.at(-1);
    const joint: Point = [w[0], w[1]];
    if (last && isHorizontal(last) === isHorizontal(w) && same([last[2], last[3]], joint) &&
        count.get(key(joint)) === 2 && !pinKeys.has(key(joint)))
      wires[wires.length - 1] = [last[0], last[1], w[2], w[3]];
    else wires.push(w);
  }
  return { ...d, wires };
}
