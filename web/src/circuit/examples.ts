// Example drawings. Each is one of the circuits in validation/, and a test
// checks that the drawing and the validated netlist give the same currents.
import { DC, type Drawing, type Part, type Wire } from "./drawing";

const part = (name: string, x: number, y: number, rot = 0, value = ""): Part =>
  ({ kind: name[0] as Part["kind"], name, x, y, rot, value });

export interface Example {
  /** File in validation/, without ".cir". */
  readonly source: string;
  readonly drawing: Drawing;
}

const example = (source: string, title: string, parts: Part[], wires: Wire[], stop?: string): Example =>
  ({ source, drawing: { title, parts, wires, analysis: stop === undefined ? DC : { type: "transient", stop, start: "zero" } } });

/** A source feeding a resistor and a capacitor in series. */
const rc = (source: string, title: string, v: string, c: string, stop: string): Example =>
  example(source, title,
    [part("V1", 0, 4, 1, v), part("R1", 5, 0, 0, "1k"), part("C1", 10, 4, 1, c), part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8],
      [5, 8, 5, 9]], stop);

export const EXAMPLES: readonly Example[] = [
  example("circuits/01-divider", "Voltage divider",
    [part("V1", 0, 4, 1, "10"), part("R1", 6, 2, 1, "1k"), part("R2", 6, 6, 1, "3k"), part("G1", 6, 9)],
    [[0, 2, 0, 0], [0, 0, 6, 0], [6, 8, 6, 9], [0, 6, 0, 8], [0, 8, 6, 8]]),
  example("circuits/03-bridge-unbalanced", "Unbalanced bridge",
    [part("V1", 0, 5, 1, "10"), part("R1", 7, 2, 1, "1k"), part("R2", 7, 8, 1, "2k"), part("R3", 17, 2, 1, "3k"),
      part("R4", 17, 8, 1, "4k"), part("R5", 12, 5, 0, "5k"), part("G1", 12, 11)],
    [[0, 3, 0, 0], [0, 0, 17, 0], [0, 7, 0, 10], [0, 10, 17, 10], [7, 4, 7, 6], [17, 4, 17, 6], [7, 5, 10, 5],
      [14, 5, 17, 5], [12, 10, 12, 11]]),
  example("circuits/05-shared-load", "Two sources, one load",
    [part("V1", 0, 5, 1, "12"), part("R1", 5, 0, 0, "100"), part("V2", 20, 5, 1, "9"), part("R2", 15, 0, 2, "47"),
      part("R3", 10, 5, 1, "1k"), part("G1", 10, 10)],
    [[0, 3, 0, 0], [0, 0, 3, 0], [7, 0, 13, 0], [10, 0, 10, 3], [17, 0, 20, 0], [20, 0, 20, 3], [0, 7, 0, 9],
      [0, 9, 20, 9], [20, 7, 20, 9], [10, 7, 10, 9], [10, 9, 10, 10]]),
  example("circuits/02-parallel-resistors", "Current source, three resistors",
    [part("I1", 0, 3, 3, "3m"), part("R1", 6, 3, 1, "1k"), part("R2", 12, 3, 1, "2k"), part("R3", 18, 3, 1, "3k"),
      part("G1", 6, 7)],
    [[0, 1, 0, 0], [0, 0, 18, 0], [6, 0, 6, 1], [12, 0, 12, 1], [18, 0, 18, 1], [0, 5, 0, 6], [0, 6, 18, 6],
      [6, 5, 6, 6], [6, 6, 6, 7], [12, 5, 12, 6], [18, 5, 18, 6]]),
  example("circuits/08-absorbing-source", "Charging a smaller source",
    [part("V1", 0, 4, 1, "12"), part("R1", 5, 0, 0, "100"), part("V2", 10, 4, 1, "5"), part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8],
      [5, 8, 5, 9]]),
  example("circuits/09-r2r-ladder", "4-bit R-2R ladder",
    [part("RT", 0, 3, 1, "20k"), part("G1", 0, 6),
      ...[0, 1, 2, 3].flatMap((bit) => [
        part(`RB${bit}`, 6 + 7 * bit, 3, 3, "20k"),
        part(`VB${bit}`, 6 + 7 * bit, 9, 1, bit === 2 ? "0" : "5"),
        part(`G${bit + 2}`, 6 + 7 * bit, 12),
      ]),
      part("RS0", 9, 0, 0, "10k"), part("RS1", 16, 0, 0, "10k"), part("RS2", 23, 0, 0, "10k")],
    [[0, 0, 0, 1], [0, 5, 0, 6], [0, 0, 7, 0], [11, 0, 14, 0], [18, 0, 21, 0], [25, 0, 27, 0],
      ...[0, 1, 2, 3].flatMap((bit): Wire[] => {
        const x = 6 + 7 * bit;
        return [[x, 0, x, 1], [x, 5, x, 7], [x, 11, x, 12]];
      })]),
  rc("transient/01-rc-charging", "Charging a capacitor", "5", "1u", "5m"),
  example("transient/03-rlc-underdamped", "A circuit that rings",
    [part("V1", 0, 4, 1, "5"), part("R1", 5, 0, 0, "10"), part("L1", 11, 0, 0, "1m"), part("C1", 16, 4, 1, "1u"),
      part("G1", 8, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 9, 0], [13, 0, 16, 0], [16, 0, 16, 2], [0, 6, 0, 8], [0, 8, 16, 8],
      [16, 6, 16, 8], [8, 8, 8, 9]], "1m"),
  rc("transient/06-rc-sine", "RC filter with a sine", "SIN(1 2 1k)", "100n", "5m"),
  rc("transient/09-rc-pulse-train", "RC filter with pulses", "PULSE(0 5 100u 10u 10u 400u 1m)", "100n", "5m"),
  example("errors/parallel-sources", "Mistake: sources in parallel",
    [part("V1", 0, 4, 1, "5"), part("V2", 6, 4, 1, "5"), part("R1", 12, 4, 1, "1k"), part("G1", 6, 9)],
    [[0, 2, 0, 0], [0, 0, 12, 0], [6, 0, 6, 2], [12, 0, 12, 2], [0, 6, 0, 8], [0, 8, 12, 8], [6, 6, 6, 8], [6, 8, 6, 9],
      [12, 6, 12, 8]]),
];
