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

const example = (source: string, title: string, parts: Part[], wires: Wire[], stop?: string, start: "zero" | "steady" = "zero"): Example =>
  ({ source, drawing: { title, parts, wires, analysis: stop === undefined ? DC : { ...DC, type: "transient", stop, start } } });

/** The same drawing as an AC sweep between two frequencies. */
const sweep = ({ source, drawing }: Example, from: string, to: string): Example =>
  ({ source, drawing: { ...drawing, analysis: { ...DC, type: "ac", from, to } } });

const DIODE = "IS=10f N=1", NPN = "IS=10f BF=100 BR=1", OPAMP = "GAIN=1meg LOW=-15 HIGH=15";

/** A source feeding a resistor and a capacitor in series. */
const rc = (source: string, title: string, v: string, c: string, stop: string): Example =>
  example(source, title,
    [part("V1", 0, 4, 1, v), part("R1", 5, 0, 0, "1k"), part("C1", 10, 4, 1, c), part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8],
      [5, 8, 5, 9]], stop);

const commonEmitter = (source: string, title: string, input: string): Example =>
  example(source, title,
    [part("V1", 26, 8, 1, "12"), part("V2", -2, 11, 1, input), part("R1", 9, 4, 1, "47k"),
      part("R2", 9, 13, 1, "10k"), part("R3", 14, 4, 1, "4.7k"), part("R4", 14, 14, 1, "1k"), part("C1", 3, 9, 0, "10u"),
      part("C2", 20, 14, 1, "100u"), part("Q1", 14, 9, 0, NPN), part("G1", 9, 18)],
    [[-2, 9, 1, 9], [5, 9, 12, 9], [9, 6, 9, 9], [9, 9, 9, 11], [14, 6, 14, 7], [14, 11, 14, 12], [14, 11, 20, 11], [20, 11, 20, 12],
      [9, 0, 9, 2], [14, 0, 14, 2], [9, 0, 26, 0], [26, 0, 26, 6], [26, 10, 26, 17], [-2, 13, -2, 17], [9, 15, 9, 17], [9, 17, 9, 18],
      [14, 16, 14, 17], [20, 16, 20, 17], [-2, 17, 26, 17]], "5m", "steady");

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
  example("transient/12-half-wave-rectifier", "Half-wave rectifier",
    [part("V1", 0, 4, 1, "SIN(0 10 50)"), part("D1", 5, 0, 0, DIODE), part("R1", 10, 4, 1, "1k"), part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8],
      [5, 8, 5, 9]], "60m"),
  example("transient/14-bridge-rectifier", "Bridge rectifier",
    [part("V1", 9, 6, 0, "SIN(0 10 50)"), part("D1", 4, 3, 3, DIODE), part("D2", 14, 3, 3, DIODE),
      part("D3", 4, 9, 3, DIODE), part("D4", 14, 9, 3, DIODE), part("R1", 20, 6, 1, "1k"), part("C1", 26, 6, 1, "47u"),
      part("G1", 14, 13)],
    [[4, 1, 4, 0], [14, 1, 14, 0], [4, 0, 26, 0], [4, 5, 4, 7], [14, 5, 14, 7], [4, 6, 7, 6], [11, 6, 14, 6],
      [4, 11, 4, 12], [14, 11, 14, 12], [14, 12, 14, 13], [4, 12, 26, 12], [20, 0, 20, 4], [20, 8, 20, 12], [26, 0, 26, 4],
      [26, 8, 26, 12]], "100m"),
  example("transient/15-diode-clipper", "Diode clipper",
    [part("V1", 0, 4, 1, "SIN(0 5 1k)"), part("R1", 5, 0, 0, "1k"), part("D1", 10, 4, 1, DIODE),
      part("D2", 15, 4, 3, DIODE), part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 15, 0], [10, 0, 10, 2], [15, 0, 15, 2], [0, 6, 0, 8], [0, 8, 15, 8],
      [10, 6, 10, 8], [15, 6, 15, 8], [5, 8, 5, 9]], "3m"),
  example("transient/16-npn-switch", "Transistor switch",
    [part("V1", 21, 6, 1, "5"), part("V2", -2, 12, 1, "PULSE(0 5 100u 1u 1u 400u 1m)"), part("R1", 10, 3, 1, "1k"),
      part("R2", 3, 9, 0, "10k"), part("Q1", 10, 9, 0, NPN), part("C1", 16, 10, 1, "10n"), part("G1", 10, 15)],
    [[-2, 9, -2, 10], [-2, 9, 1, 9], [5, 9, 8, 9], [10, 5, 10, 7], [10, 0, 10, 1], [10, 0, 21, 0], [21, 0, 21, 4], [21, 8, 21, 14],
      [10, 6, 16, 6], [16, 6, 16, 8], [16, 12, 16, 14], [10, 11, 10, 14], [10, 14, 10, 15], [-2, 14, 21, 14]], "3m"),
  commonEmitter("transient/17-common-emitter", "Common-emitter amplifier", "SIN(0 10m 1k)"),
  example("transient/18-relay-driver", "Coil driver with a protective diode",
    [part("V1", 24, 9, 1, "12"), part("V2", -2, 15, 1, "PULSE(0 5 100u 1u 1u 2m 4m)"), part("R1", 3, 13, 0, "1k"),
      part("R2", 10, 3, 1, "100"), part("L1", 10, 8, 1, "50m"), part("D1", 17, 5, 3, DIODE), part("Q1", 10, 13, 0, NPN),
      part("G1", 10, 19)],
    [[-2, 13, 1, 13], [5, 13, 8, 13], [10, 10, 10, 11], [10, 5, 10, 6], [10, 0, 10, 1], [10, 0, 24, 0], [17, 0, 17, 3],
      [17, 7, 17, 10], [10, 10, 17, 10], [24, 0, 24, 7], [24, 11, 24, 18], [-2, 17, -2, 18], [10, 15, 10, 18], [10, 18, 10, 19],
      [-2, 18, 24, 18]], "8m"),
  example("transient/23-opamp-clipping", "Inverting amplifier that clips",
    [part("V1", 0, 5, 1, "SIN(0 2 1k)"), part("R1", 5, 3, 0, "1k"), part("R2", 12, -1, 0, "10k"), part("X1", 12, 4, 0, OPAMP),
      part("G1", 5, 9)],
    [[0, 3, 3, 3], [7, 3, 10, 3], [10, -1, 10, 3], [14, -1, 14, 4], [14, 4, 17, 4], [10, 5, 10, 8], [0, 7, 0, 8], [0, 8, 10, 8],
      [5, 8, 5, 9]], "3m"),
  example("transient/24-schmitt-trigger", "Schmitt trigger",
    [part("V1", 0, 4, 1, "PULSE(-8 8 0 500u 500u 10u 1.01m)"), part("X1", 8, 3, 0, OPAMP), part("R1", 6, 12, 1, "10k"),
      part("R2", 8, 9, 0, "20k"), part("G1", 3, 16)],
    [[0, 2, 6, 2], [6, 4, 6, 10], [10, 3, 10, 9], [10, 3, 13, 3], [0, 6, 0, 15], [0, 15, 6, 15], [6, 14, 6, 15], [3, 15, 3, 16]], "3m"),
  example("transient/25-relaxation-oscillator", "Oscillator with an op-amp",
    [part("X1", 8, 4, 0, OPAMP), part("C1", 2, 7, 1, "100n IC=8"), part("R1", 8, -1, 0, "10k"), part("R2", 8, 10, 0, "10k"),
      part("R3", 6, 13, 1, "10k"), part("G1", 4, 17)],
    [[2, 3, 6, 3], [2, 3, 2, 5], [6, -1, 6, 3], [10, -1, 10, 10], [10, 4, 13, 4], [6, 5, 6, 11], [2, 9, 2, 16], [2, 16, 6, 16], [6, 15, 6, 16],
      [4, 16, 4, 17]], "10m"),
  example("transient/26-precision-rectifier", "Precision rectifier",
    [part("V1", 0, 9, 1, "SIN(0 1 1k)"), part("R1", 4, 5, 0, "10k"), part("R2", 12, -1, 0, "10k"), part("D1", 14, 6, 2, "IS=1e-14 N=1"),
      part("D2", 10, 2, 2, "IS=1e-14 N=1"), part("X1", 10, 6, 0, OPAMP), part("R3", 19, 6, 0, "5k"), part("R4", 12, -4, 0, "10k"),
      part("R5", 25, 2, 0, "10k"), part("X2", 25, 7, 0, OPAMP), part("G1", 12, 13)],
    [[0, 5, 0, 7], [0, 5, 2, 5], [6, 5, 8, 5], [8, -1, 8, 5], [8, -1, 10, -1], [12, 2, 12, 6], [14, -1, 16, -1], [16, -1, 16, 6], [16, 6, 17, 6],
      [21, 6, 23, 6], [0, -4, 0, 5], [0, -4, 10, -4], [14, -4, 22, -4], [22, -4, 22, 6], [23, 2, 23, 6], [27, 2, 27, 7], [27, 7, 30, 7],
      [8, 7, 8, 12], [23, 8, 23, 12], [0, 11, 0, 12], [0, 12, 23, 12], [12, 12, 12, 13]], "2m", "steady"),
  sweep(rc("ac/01-rc-low-pass", "Low-pass filter", "0 AC 1", "100n", ""), "1", "1meg"),
  sweep(example("ac/02-rc-high-pass", "High-pass filter",
    [part("V1", 0, 4, 1, "0 AC 1"), part("C1", 5, 0, 0, "100n"), part("R1", 10, 4, 1, "1k"), part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8],
      [5, 8, 5, 9]]), "1", "1meg"),
  sweep(example("ac/03-rlc-resonance", "Resonance",
    [part("V1", 0, 4, 1, "0 AC 1"), part("R1", 5, 0, 0, "10"), part("L1", 11, 0, 0, "1m"), part("C1", 16, 4, 1, "1u"),
      part("G1", 8, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 9, 0], [13, 0, 16, 0], [16, 0, 16, 2], [0, 6, 0, 8], [0, 8, 16, 8],
      [16, 6, 16, 8], [8, 8, 8, 9]]), "100", "1meg"),
  sweep(example("ac/06-twin-t-notch", "Twin-T notch filter",
    [part("V1", 0, 7, 1, "0 AC 1"), part("R1", 7, 0, 0, "10k"), part("R2", 15, 0, 0, "10k"), part("C3", 11, 3, 1, "20n"),
      part("C1", 7, 8, 0, "10n"), part("C2", 15, 8, 0, "10n"), part("R3", 11, 11, 1, "5k"), part("G1", 11, 15), part("G2", 11, 6)],
    [[0, 5, 0, 4], [0, 4, 4, 4], [4, 0, 4, 8], [4, 0, 5, 0], [4, 8, 5, 8], [9, 0, 13, 0], [11, 0, 11, 1], [11, 5, 11, 6],
      [9, 8, 13, 8], [11, 8, 11, 9], [17, 0, 19, 0], [17, 8, 19, 8], [19, 0, 19, 8], [11, 13, 11, 15], [0, 9, 0, 14], [0, 14, 11, 14]]), "10", "1meg"),
  sweep(example("ac/08-butterworth-ladder", "Fifth-order radio filter",
    [part("V1", 0, 4, 1, "0 AC 2"), part("R1", 4, 0, 0, "50"), part("C1", 8, 4, 1, "1.967n"), part("L1", 12, 0, 0, "12.88u"),
      part("C2", 16, 4, 1, "6.366n"), part("L2", 20, 0, 0, "12.88u"), part("C3", 24, 4, 1, "1.967n"), part("R2", 30, 4, 1, "50"), part("G1", 16, 9)],
    [[0, 2, 0, 0], [0, 0, 2, 0], [6, 0, 10, 0], [8, 0, 8, 2], [14, 0, 18, 0], [16, 0, 16, 2], [22, 0, 30, 0], [24, 0, 24, 2],
      [30, 0, 30, 2], [0, 6, 0, 8], [8, 6, 8, 8], [16, 6, 16, 8], [24, 6, 24, 8], [30, 6, 30, 8], [0, 8, 30, 8], [16, 8, 16, 9]]), "10k", "100meg"),
  sweep(example("ac/19-sallen-key", "Filter with an op-amp (Sallen-Key)",
    [part("V1", 0, 9, 1, "0 AC 1"), part("R1", 5, 6, 0, "10k"), part("R2", 11, 6, 0, "10k"), part("C1", 14, 0, 0, "22n"),
      part("C2", 16, 9, 1, "11n"), part("X1", 20, 5, 0, OPAMP), part("G1", 7, 13)],
    [[0, 6, 0, 7], [0, 6, 3, 6], [7, 6, 9, 6], [13, 6, 18, 6], [16, 6, 16, 7], [8, 0, 8, 6], [8, 0, 12, 0], [16, 0, 22, 0], [22, 0, 22, 5],
      [18, 2, 18, 4], [18, 2, 22, 2], [22, 5, 25, 5], [0, 11, 0, 12], [0, 12, 16, 12], [16, 11, 16, 12], [7, 12, 7, 13]]), "10", "100k"),
  sweep(commonEmitter("ac/13-common-emitter", "Amplifier: gain against frequency", "0 AC 1"), "100m", "1meg"),
  example("errors/parallel-sources", "Mistake: sources in parallel",
    [part("V1", 0, 4, 1, "5"), part("V2", 6, 4, 1, "5"), part("R1", 12, 4, 1, "1k"), part("G1", 6, 9)],
    [[0, 2, 0, 0], [0, 0, 12, 0], [6, 0, 6, 2], [12, 0, 12, 2], [0, 6, 0, 8], [0, 8, 12, 8], [6, 6, 6, 8], [6, 8, 6, 9],
      [12, 6, 12, 8]]),
];
