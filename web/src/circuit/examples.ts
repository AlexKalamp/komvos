// Example drawings. Each is one of the circuits in validation/, and a test
// checks that the drawing and the validated netlist give the same currents.
import type { Model } from "./imported";
import { type Analysis, DC, type Drawing, type Kind, type Part, type Wire } from "./drawing";
import { NO_SPECTRUM } from "./spectrum";
import { NO_SWEEP, type SweepSettings } from "./sweep";

const part = (name: string, x: number, y: number, rot = 0, value = ""): Part =>
  ({ kind: name[0] as Part["kind"], name, x, y, rot, value });

/** For parts whose name starts with another kind's letter. */
const as = (kind: Kind, ...rest: Parameters<typeof part>): Part => ({ ...part(...rest), kind });
const pmos = (...rest: Parameters<typeof part>): Part => as("P", ...rest);

/** As the importer rewrites validation/models/bipolar-opamp.sub, whose numbers are made up. A test compares the two. */
const KOP741: Model = { name: "KOP741", missing: [], notice: "", netlist: `.subckt KOP741 1 2 3 4 5
c1 11 12 8.5e-12
c2 6 7 3e-11
dc 5 53 dx
de 54 5 dx
dlp 90 91 dx
dln 92 90 dx
dp 4 3 dx
egnd 99 egnd_sum 3 0 0.5
egnd_2 egnd_sum 0 4 0 0.5
fb 7 99 vb 10610000
fb_2 7 99 vc -10000000
fb_3 7 99 ve 10000000
fb_4 7 99 vlp 10000000
fb_5 7 99 vln -10000000
ga 6 0 11 12 0.0001885
gcm 0 6 10 99 5.96e-09
iee 10 4 1.516e-05
hlim 90 0 vlim 1000
q1 11 2 13 qx
q2 12 1 14 qx
r2 6 9 100000
rc1 3 11 5305
rc2 3 12 5305
re1 13 10 1836
re2 14 10 1836
ree 10 99 13190000
ro1 8 5 50
ro2 7 99 100
rp 3 4 18160
vb 9 0 0
vc 3 53 1
ve 54 4 1
vlim 7 8 0
vlp 91 0 40
vln 0 92 40
.model dx D(IS=8e-16 N=1 RS=1)
.model qx NPN(IS=8e-16 BF=93.75 BR=1)
.ends
` };

export interface Example {
  /** File in validation/, without ".cir". */
  readonly source: string;
  readonly drawing: Drawing;
  /** Opens running, with something to work by hand. */
  readonly live?: boolean;
}

const example = (source: string, title: string, parts: Part[], wires: Wire[], stop?: string, start: "zero" | "steady" = "zero"): Example =>
  ({ source, drawing: { title, parts, wires, analysis: stop === undefined ? DC : { ...DC, type: "transient", stop, start } } });

/** From validation/models/behavioural.lib, a switch and a varistor. */
const KSW: Model = { name: "KSW", missing: [], notice: "", netlist: `.subckt KSW p n c
BS1 p n I=V(p,n)*exp(-(8.05904782547916+(-17.269388197455342)*limit((V(c)-2)/2,-0.5,0.5)-(-23.025850929940457)*limit((V(c)-2)/2,-0.5,0.5)^3))
RC c 0 1000000
.ends
` };
const KMOV: Model = { name: "KMOV", missing: [], notice: "", netlist: `.subckt KMOV 1 2
BG1 1 2 I=1.953125e-15*pwrs(V(1,2),9)
R1 1 2 100000000
.ends
`, choices: { original: "KMOV", settings: [{ name: "VN", value: 20, text: "" }, { name: "ALPHA", value: 9, text: "" }], source: `.subckt KMOV 1 2  PARAMS:  VN=20 ALPHA=9
.param k={1m/VN**ALPHA}
G1 1 2 VALUE={k*pwrs(V(1,2),ALPHA)}
R1 1 2 100meg
.ends
` } };
const withModels = (models: readonly Model[], { drawing, ...rest }: Example): Example => ({ ...rest, drawing: { ...drawing, models } });

/** The same drawing as an AC sweep between two frequencies. */
const sweep = ({ source, drawing }: Example, from: string, to: string): Example =>
  ({ source, drawing: { ...drawing, analysis: { ...DC, type: "ac", from, to } } });

/** The same drawing, solved for many values. show: the signal on the plot at first. */
const repeated = (source: string, title: string, { drawing }: Example, settings: Partial<SweepSettings>, analysis: Partial<Analysis> = {}): Example =>
  ({ source, drawing: { ...drawing, title, analysis: { ...drawing.analysis, ...analysis, sweep: { ...NO_SWEEP, on: true, ...settings } } } });

/** The same drawing, opened on the harmonics of its waves. */
const spectrum = ({ source, drawing }: Example, decibels = false): Example =>
  ({ source, drawing: { ...drawing, analysis: { ...drawing.analysis, spectrum: { ...NO_SPECTRUM, on: true, decibels } } } });

const DIODE = "IS=10f N=1", NPN = "IS=10f BF=100 BR=1", OPAMP = "GAIN=1meg LOW=-15 HIGH=15";

const GATE = "VDD=5 ROUT=50 TD=10n", MEMORY = "VDD=5 ROUT=50 TD=30n";

const SUPPLY_DIODE = "IS=1n N=1.8 RS=50m CJO=20p", FLYBACK_DIODE = "IS=100n N=1.1 RS=20m CJO=200p VJ=0.5 M=0.4";

/** A source feeding a resistor and a capacitor in series. */
const rc = (source: string, title: string, v: string, c: string, stop: string): Example =>
  example(source, title,
    [part("V1", 0, 4, 1, v), part("R1", 5, 0, 0, "1k"), part("C1", 10, 4, 1, c), part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8],
      [5, 8, 5, 9]], stop);

/** An amplifier with one transistor. The values are those of R1 to R4 and C1. */
const amplifier = (source: string, title: string, input: string, [r1, r2, r3, r4, c1]: readonly [string, string, string, string, string], transistor: string, model: string): Example =>
  example(source, title,
    [part("V1", 26, 8, 1, "12"), part("V2", -2, 11, 1, input), part("R1", 9, 4, 1, r1),
      part("R2", 9, 13, 1, r2), part("R3", 14, 4, 1, r3), part("R4", 14, 14, 1, r4), part("C1", 3, 9, 0, c1),
      part("C2", 20, 14, 1, "100u"), part(transistor, 14, 9, 0, model), part("G1", 9, 18)],
    [[-2, 9, 1, 9], [5, 9, 12, 9], [9, 6, 9, 9], [9, 9, 9, 11], [14, 6, 14, 7], [14, 11, 14, 12], [14, 11, 20, 11], [20, 11, 20, 12],
      [9, 0, 9, 2], [14, 0, 14, 2], [9, 0, 26, 0], [26, 0, 26, 6], [26, 10, 26, 17], [-2, 13, -2, 17], [9, 15, 9, 17], [9, 17, 9, 18],
      [14, 16, 14, 17], [20, 16, 20, 17], [-2, 17, 26, 17]], "5m", "steady");

const commonEmitter = (source: string, title: string, input: string): Example =>
  amplifier(source, title, input, ["47k", "10k", "4.7k", "1k", "10u"], "Q1", NPN);

const commonSource = (source: string, title: string, input: string): Example =>
  amplifier(source, title, input, ["1meg", "500k", "4.7k", "1k", "100n"], "M1", "VTO=1.5 KP=2m LAMBDA=0.02");

/** Two transistors that share a load of 100 ohm. opAmp: it drives them and watches the output, instead of a resistor. */
const pushPull = (source: string, title: string, opAmp?: string): Example =>
  spectrum(example(source, title,
    [part("V1", 24, 4, 1, "12"), part("V2", 24, 12, 3, "-12"), part("V3", 0, 11, 1, "SIN(0 3 1k)"),
      opAmp === undefined ? part("R1", 4, 7, 0, "100") : part("X1", 5, 6, 0, opAmp),
      part("Q1", 12, 4, 0, NPN), as("B", "Q2", 12, 10, 0, NPN), part("R2", 18, 10, 1, "100"), part("G1", 21, 9), part("G2", 18, 13), part("G3", 0, 14),
      part("NL1", 0, 7, 3, "in"), part("NL2", 18, 7, 0, "out")],
    [[0, 7, 0, 9], [12, 0, 12, 2], [12, 0, 24, 0], [24, 0, 24, 2], [24, 6, 24, 10], [21, 8, 24, 8], [21, 8, 21, 9], [12, 12, 12, 16], [12, 16, 24, 16], [24, 14, 24, 16],
      [8, 4, 8, 10], [8, 4, 10, 4], [8, 10, 10, 10], [12, 6, 12, 8], [12, 7, 18, 7], [18, 7, 18, 8], [18, 12, 18, 13], [0, 13, 0, 14],
      ...(opAmp === undefined ? [[0, 7, 2, 7], [6, 7, 8, 7]] as Wire[] : [[0, 7, 3, 7], [7, 6, 8, 6], [3, -2, 3, 5], [3, -2, 18, -2], [18, -2, 18, 7]] as Wire[])], "5m"), opAmp !== undefined);

const SLOW_NPN = "IS=10f BF=100 BR=1 TF=400p TR=50n CJE=5p CJC=4p";

/** A transistor switched by pulses. The values are those of V1, V2, R1 and R2.
 *  speedUp: a capacitor across R1. */
const pulsed = (source: string, title: string, [v1, v2, r1, r2]: readonly [string, string, string, string], transistor: string, model: string, stop: string, speedUp?: string): Example =>
  example(source, title,
    [part("V1", 17, 6, 1, v1), part("V2", -2, 12, 1, v2), part("R1", 3, 9, 0, r1), part("R2", 10, 3, 1, r2), part(transistor, 10, 9, 0, model),
      part("G1", 10, 15), ...(speedUp === undefined ? [] : [part("C1", 3, 5, 0, speedUp)])],
    [[-2, 9, -2, 10], [-2, 9, 1, 9], [5, 9, 8, 9], [10, 5, 10, 7], [10, 0, 10, 1], [10, 0, 17, 0], [17, 0, 17, 4], [17, 8, 17, 14], [10, 11, 10, 14],
      [10, 14, 10, 15], [-2, 14, 17, 14], ...(speedUp === undefined ? [] : [[1, 5, 1, 9], [5, 5, 5, 9]] as Wire[])], stop, "steady");

const RESONANCE = sweep(example("ac/03-rlc-resonance", "Resonance",
  [part("V1", 0, 4, 1, "0 AC 1"), part("R1", 5, 0, 0, "10"), part("L1", 11, 0, 0, "1m"), part("C1", 16, 4, 1, "1u"),
    part("G1", 8, 9)],
  [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 9, 0], [13, 0, 16, 0], [16, 0, 16, 2], [0, 6, 0, 8], [0, 8, 16, 8],
    [16, 6, 16, 8], [8, 8, 8, 9]]), "100", "1meg");

const RADIO_FILTER = sweep(example("ac/08-butterworth-ladder", "Fifth-order radio filter",
  [part("V1", 0, 4, 1, "0 AC 2"), part("R1", 4, 0, 0, "50"), part("C1", 8, 4, 1, "1.967n"), part("L1", 12, 0, 0, "12.88u"),
    part("C2", 16, 4, 1, "6.366n"), part("L2", 20, 0, 0, "12.88u"), part("C3", 24, 4, 1, "1.967n"), part("R2", 30, 4, 1, "50"), part("G1", 16, 9)],
  [[0, 2, 0, 0], [0, 0, 2, 0], [6, 0, 10, 0], [8, 0, 8, 2], [14, 0, 18, 0], [16, 0, 16, 2], [22, 0, 30, 0], [24, 0, 24, 2],
    [30, 0, 30, 2], [0, 6, 0, 8], [8, 6, 8, 8], [16, 6, 16, 8], [24, 6, 24, 8], [30, 6, 30, 8], [0, 8, 30, 8], [16, 8, 16, 9]]), "10k", "100meg");

/** A transistor between a supply V1 and ground, with a source at its input. */
const transistorTest = (input: Part, transistor: string, model: string): Example =>
  example("", "", [part("V1", 14, 7, 1, "5"), input, part(transistor, 8, 8, 0, model), part("G1", 8, 15)],
    [[0, 8, 6, 8], [0, 8, 0, 9], [0, 13, 0, 14], [8, 3, 8, 6], [8, 3, 14, 3], [14, 3, 14, 5], [14, 9, 14, 14], [8, 10, 8, 14], [0, 14, 14, 14], [8, 14, 8, 15]]);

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
  example("circuits/63-led", "Light an LED",
    [part("V1", 0, 4, 1, "5"), part("R1", 5, 0, 0, "150"), as("E", "D1", 10, 4, 1, "IS=1e-18 N=1.8 RS=4"), part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8], [5, 8, 5, 9]]),
  example("circuits/58-zener-regulator", "Steady voltage from a Zener diode",
    [part("V1", 0, 4, 1, "12"), part("R1", 5, 0, 0, "470"), as("Z", "D1", 10, 4, 3, "BV=5.1 IBV=5m IS=10f N=1"), part("R2", 16, 4, 1, "1k"), part("G1", 8, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 16, 0], [10, 0, 10, 2], [16, 0, 16, 2], [0, 6, 0, 8], [0, 8, 16, 8], [10, 6, 10, 8], [16, 6, 16, 8], [8, 8, 8, 9]]),
  rc("transient/01-rc-charging", "Charging a capacitor", "5", "1u", "5m"),
  example("transient/49-switch-charges-capacitor", "A switch closes and charges a capacitor",
    [part("V1", 0, 4, 1, "5"), part("S1", 4, 0, 0, "OPEN AT=1m"), part("R1", 10, 0, 0, "1k"), part("C1", 15, 4, 1, "1u"), part("G1", 7, 9)],
    [[0, 2, 0, 0], [0, 0, 2, 0], [6, 0, 8, 0], [12, 0, 15, 0], [15, 0, 15, 2], [0, 6, 0, 8], [0, 8, 15, 8], [15, 6, 15, 8], [7, 8, 7, 9]], "6m"),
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
  example("transient/64-mains-regulated-supply", "Power supply: from the mains to a steady voltage",
    [part("V1", 0, 4, 1, "SIN(0 325 50)"), part("T1", 6, 4, 0, "RATIO=20 L=10 K=0.999 RS=20"), part("D1", 20, 3, 3, SUPPLY_DIODE), part("D2", 14, 3, 3, SUPPLY_DIODE),
      part("D3", 20, 9, 3, SUPPLY_DIODE), part("D4", 14, 9, 3, SUPPLY_DIODE), part("C1", 25, 6, 1, "1m"), part("R1", 30, 3, 1, "470"),
      as("Z", "D5", 30, 9, 3, "BV=5.1 IBV=5m IS=10f N=1"), part("Q1", 36, 5, 0, NPN), part("R2", 36, 10, 1, "47"), part("G1", 25, 13), part("G2", 2, 7)],
    [[0, 2, 4, 2], [0, 6, 4, 6], [2, 6, 2, 7], [8, 6, 14, 6], [8, -2, 8, 2], [8, -2, 17, -2], [17, -2, 17, 6], [17, 6, 20, 6], [14, 5, 14, 7], [20, 5, 20, 7],
      [14, 0, 14, 1], [20, 0, 20, 1], [14, 0, 36, 0], [25, 0, 25, 4], [30, 0, 30, 1], [36, 0, 36, 3], [36, 7, 36, 8], [30, 5, 30, 7], [30, 5, 34, 5],
      [14, 11, 14, 12], [20, 11, 20, 12], [25, 8, 25, 12], [25, 12, 25, 13], [30, 11, 30, 12], [14, 12, 36, 12]], "100m"),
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
  example("transient/56-push-pull-crossover", "Push-pull output stage, with crossover distortion",
    [part("V1", 22, 5, 1, "12"), part("V2", 22, 12, 3, "-12"), part("V3", 0, 11, 1, "SIN(0 3 1k)"), part("R1", 4, 8, 0, "100"),
      part("Q1", 10, 5, 0, "IS=10f BF=100 BR=1 TF=400p TR=250n CJE=4.5p CJC=3.6p"), as("B", "Q2", 10, 11, 0, "IS=10f BF=100 BR=1 TF=600p TR=250n CJE=8p CJC=4.5p"),
      part("R2", 16, 11, 1, "100"), part("G1", 0, 13), part("G2", 25, 9), part("G3", 16, 13)],
    [[0, 8, 0, 9], [0, 8, 2, 8], [6, 5, 6, 11], [6, 5, 8, 5], [6, 11, 8, 11], [10, 7, 10, 9], [10, 8, 16, 8], [16, 8, 16, 9], [10, 1, 22, 1], [10, 1, 10, 3], [22, 1, 22, 3],
      [22, 7, 22, 10], [22, 8, 25, 8], [25, 8, 25, 9], [10, 13, 10, 16], [10, 16, 22, 16], [22, 14, 22, 16]], "3m", "steady"),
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
  example("circuits/43-current-mirror", "Current mirror",
    [part("V1", 23, 7, 1, "10"), part("R1", 6, 3, 1, "8.2k"), part("R2", 16, 3, 1, "2k"), part("M1", 6, 11, 0, "VTO=1 KP=1m LAMBDA=0.03"),
      part("M2", 16, 11, 0, "VTO=1 KP=1m LAMBDA=0.03"), part("G1", 11, 15)],
    [[6, 0, 23, 0], [6, 0, 6, 1], [16, 0, 16, 1], [23, 0, 23, 5], [6, 5, 6, 9], [16, 5, 16, 9], [4, 8, 4, 11], [4, 8, 6, 8], [6, 8, 12, 8], [12, 8, 12, 11],
      [12, 11, 14, 11], [6, 13, 6, 14], [16, 13, 16, 14], [23, 9, 23, 14], [6, 14, 23, 14], [11, 14, 11, 15]]),
  example("circuits/45-cmos-nand", "NAND gate",
    [part("V1", 29, 10, 1, "5"), part("V2", 0, 14, 1, "5"), part("V3", 16, 16, 1, "0"), pmos("M3", 10, 3, 0, "VTO=-1 KP=100u LAMBDA=0"),
      pmos("M4", 20, 3, 0, "VTO=-1 KP=100u LAMBDA=0"), part("M1", 10, 10, 0, "VTO=1 KP=200u LAMBDA=0"),
      part("M2", 10, 16, 0, "VTO=1 KP=200u LAMBDA=0"), part("R1", 22, 12, 1, "100k"), part("G1", 10, 20)],
    [[10, 0, 29, 0], [10, 0, 10, 1], [20, 0, 20, 1], [29, 0, 29, 8], [10, 5, 10, 8], [20, 5, 20, 6], [10, 6, 22, 6], [22, 6, 22, 10],
      [5, 3, 8, 3], [5, 3, 5, 10], [0, 10, 8, 10], [0, 10, 0, 12], [16, 3, 18, 3], [16, 3, 16, 14], [6, 13, 16, 13], [6, 13, 6, 16], [6, 16, 8, 16],
      [10, 12, 10, 14], [10, 18, 10, 19], [10, 19, 10, 20], [0, 16, 0, 19], [16, 18, 16, 19], [22, 14, 22, 19], [29, 12, 29, 19], [0, 19, 29, 19]]),
  example("transient/29-cmos-inverter", "CMOS inverter",
    [part("V1", 22, 7, 1, "5"), part("V2", 0, 10, 1, "PULSE(0 5 100n 10n 10n 400n 1u)"), pmos("M2", 10, 3, 0, "VTO=-1 KP=200u LAMBDA=0.02"),
      part("M1", 10, 11, 0, "VTO=1 KP=500u LAMBDA=0.02"), part("C1", 16, 10, 1, "10p"), part("G1", 10, 15)],
    [[10, 0, 22, 0], [10, 0, 10, 1], [22, 0, 22, 5], [10, 5, 10, 9], [10, 7, 16, 7], [16, 7, 16, 8], [6, 3, 8, 3], [6, 3, 6, 11], [6, 11, 8, 11],
      [0, 7, 6, 7], [0, 7, 0, 8], [0, 12, 0, 14], [10, 13, 10, 14], [10, 14, 10, 15], [16, 12, 16, 14], [22, 9, 22, 14], [0, 14, 22, 14]], "3u", "steady"),
  example("transient/30-ring-oscillator", "Ring of three inverters",
    [part("V1", 38, 7, 1, "5"), ...[0, 1, 2].flatMap((stage) => {
      const x = 6 + 10 * stage;
      return [part(`M${2 * stage + 1}`, x, 11, 0, "VTO=1 KP=200u LAMBDA=0.01"), pmos(`M${2 * stage + 2}`, x, 3, 0, "VTO=-1 KP=200u LAMBDA=0.01")];
    }), part("C1", 29, 10, 1, "1n IC=5"), part("C2", 9, 10, 1, "1n IC=0"), part("C3", 19, 10, 1, "1n IC=3"), part("G1", 16, 15)],
    [[6, 0, 38, 0], [38, 0, 38, 5], [38, 9, 38, 14], [6, 14, 38, 14], [16, 14, 16, 15], [32, 7, 32, 17], [2, 17, 32, 17], [2, 11, 2, 17],
      ...[6, 16, 26].flatMap((x): Wire[] => [[x, 0, x, 1], [x, 5, x, 9], [x, 13, x, 14], [x, 7, x + 6, 7], [x + 3, 7, x + 3, 8], [x + 3, 12, x + 3, 14],
        [x - 4, 3, x - 2, 3], [x - 4, 3, x - 4, 11], [x - 4, 11, x - 2, 11]])], "60u"),
  example("transient/36-reverse-recovery", "Diode that is slow to turn off",
    [part("V1", 0, 4, 1, "PULSE(10 -10 1u 10n 10n 2u 5u)"), part("R1", 5, 0, 0, "1k"), part("D1", 10, 4, 1, "IS=10f N=1 TT=200n CJO=10p VJ=0.7 M=0.4"),
      part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8], [5, 8, 5, 9]], "8u", "steady"),
  pulsed("transient/39-transistor-storage", "Transistor that is slow to turn off", ["5", "PULSE(0 5 100n 5n 5n 1u 3u)", "4.7k", "1k"], "Q1", SLOW_NPN, "3u"),
  pulsed("transient/40-speed-up-capacitor", "The same, with a speed-up capacitor", ["5", "PULSE(0 5 100n 5n 5n 1u 3u)", "4.7k", "1k"], "Q1", SLOW_NPN, "3u", "47p"),
  pulsed("transient/41-miller-plateau", "Power MOSFET with a slow gate (Miller plateau)", ["24", "PULSE(0 10 500n 20n 20n 5u 12u)", "1k", "24"], "M1",
    "VTO=3 KP=2 LAMBDA=0.01 CGS=800p CGD=150p", "12u"),
  commonSource("transient/31-common-source", "Amplifier with a MOSFET", "SIN(0 100m 1k)"),
  example("transient/32-relay-driver", "Coil switched by a MOSFET",
    [part("V1", 24, 9, 1, "12"), part("V2", 2, 15, 1, "PULSE(0 10 1m 1u 1u 4m 10m)"), part("R1", 10, 3, 1, "60"), part("L1", 10, 8, 1, "50m"),
      part("D1", 17, 5, 3, "IS=1n N=1.8"), part("M1", 10, 13, 0, "VTO=3 KP=500m LAMBDA=0"), part("G1", 10, 19)],
    [[2, 13, 8, 13], [10, 10, 10, 11], [10, 5, 10, 6], [10, 0, 10, 1], [10, 0, 24, 0], [17, 0, 17, 3], [17, 7, 17, 10], [10, 10, 17, 10],
      [24, 0, 24, 7], [24, 11, 24, 18], [2, 17, 2, 18], [10, 15, 10, 18], [10, 18, 10, 19], [2, 18, 24, 18]], "20m"),
  example("transient/33-buck-converter", "Buck converter: 12 V to a lower voltage",
    [part("V1", 0, 6, 1, "12"), part("V2", 8, 6, 1, "PULSE(12 0 0 100n 100n 8u 20u)"), pmos("M1", 8, 0, 3, "VTO=-3 KP=1 LAMBDA=0"),
      part("D1", 13, 5, 3, "IS=1n N=1.5"), part("L1", 17, 0, 0, "100u"), part("C1", 22, 5, 1, "10u"), part("R1", 28, 5, 1, "10"), part("G1", 13, 11)],
    [[0, 0, 6, 0], [0, 0, 0, 4], [0, 8, 0, 10], [8, 2, 8, 4], [8, 8, 8, 10], [10, 0, 15, 0], [13, 0, 13, 3], [13, 7, 13, 10], [13, 10, 13, 11], [19, 0, 28, 0],
      [22, 0, 22, 3], [22, 7, 22, 10], [28, 0, 28, 3], [28, 7, 28, 10], [0, 10, 28, 10]], "400u"),
  example("transient/63-flyback-with-snubbers", "Flyback converter: energy through a transformer",
    [part("V1", 0, 8, 1, "12"), part("V2", 8, 16, 1, "PULSE(0 10 0 50n 50n 4u 10u)"), part("T1", 16, 4, 0, "RATIO=1 L=50u K=0.98 RS=50m"),
      part("M1", 14, 14, 0, "VTO=3 KP=5 LAMBDA=0 CGS=500p CGD=30p"), part("D2", 10, 8, 2, FLYBACK_DIODE), part("C2", 4, 10, 1, "10n"), part("R2", 6, 4, 3, "2.2k"),
      part("D1", 24, 6, 0, FLYBACK_DIODE), part("C1", 35, 10, 1, "10u"), part("R1", 40, 10, 1, "50"), part("R3", 18, 10, 0, "100"), part("C3", 20, 14, 1, "1n"),
      part("R4", 23, 3, 0, "100"), part("C4", 29, 3, 0, "470p"), part("G1", 14, 20), part("G2", 20, 1)],
    [[0, 0, 0, 6], [0, 0, 14, 0], [14, 0, 14, 2], [14, 6, 14, 12], [8, 14, 12, 14], [12, 8, 14, 8], [6, 0, 6, 2], [6, 6, 6, 8], [4, 8, 8, 8], [4, 12, 4, 19],
      [14, 10, 16, 10], [20, 10, 20, 12], [20, 16, 20, 19], [18, 6, 22, 6], [18, 0, 18, 2], [18, 0, 20, 0], [20, 0, 20, 1], [21, 3, 21, 6], [25, 3, 27, 3], [31, 3, 31, 6],
      [26, 6, 40, 6], [35, 6, 35, 8], [35, 12, 35, 19], [40, 6, 40, 8], [40, 12, 40, 19], [0, 10, 0, 19], [8, 18, 8, 19], [14, 16, 14, 19], [14, 19, 14, 20], [0, 19, 40, 19]], "50u"),
  sweep(rc("ac/01-rc-low-pass", "Low-pass filter", "0 AC 1", "100n", ""), "1", "1meg"),
  sweep(example("ac/02-rc-high-pass", "High-pass filter",
    [part("V1", 0, 4, 1, "0 AC 1"), part("C1", 5, 0, 0, "100n"), part("R1", 10, 4, 1, "1k"), part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8],
      [5, 8, 5, 9]]), "1", "1meg"),
  RESONANCE,
  sweep(example("ac/06-twin-t-notch", "Twin-T notch filter",
    [part("V1", 0, 7, 1, "0 AC 1"), part("R1", 7, 0, 0, "10k"), part("R2", 15, 0, 0, "10k"), part("C3", 11, 3, 1, "20n"),
      part("C1", 7, 8, 0, "10n"), part("C2", 15, 8, 0, "10n"), part("R3", 11, 11, 1, "5k"), part("G1", 11, 15), part("G2", 11, 6)],
    [[0, 5, 0, 4], [0, 4, 4, 4], [4, 0, 4, 8], [4, 0, 5, 0], [4, 8, 5, 8], [9, 0, 13, 0], [11, 0, 11, 1], [11, 5, 11, 6],
      [9, 8, 13, 8], [11, 8, 11, 9], [17, 0, 19, 0], [17, 8, 19, 8], [19, 0, 19, 8], [11, 13, 11, 15], [0, 9, 0, 14], [0, 14, 11, 14]]), "10", "1meg"),
  RADIO_FILTER,
  sweep(example("ac/19-sallen-key", "Filter with an op-amp (Sallen-Key)",
    [part("V1", 0, 9, 1, "0 AC 1"), part("R1", 5, 6, 0, "10k"), part("R2", 11, 6, 0, "10k"), part("C1", 14, 0, 0, "22n"),
      part("C2", 16, 9, 1, "11n"), part("X1", 20, 5, 0, OPAMP), part("G1", 7, 13)],
    [[0, 6, 0, 7], [0, 6, 3, 6], [7, 6, 9, 6], [13, 6, 18, 6], [16, 6, 16, 7], [8, 0, 8, 6], [8, 0, 12, 0], [16, 0, 22, 0], [22, 0, 22, 5],
      [18, 2, 18, 4], [18, 2, 22, 2], [22, 5, 25, 5], [0, 11, 0, 12], [0, 12, 16, 12], [16, 11, 16, 12], [7, 12, 7, 13]]), "10", "100k"),
  example("transient/82-opamp-slew-sine", "Real op-amp: a sine too fast for its slew rate",
    [part("V1", 0, 6, 1, "SIN(0 10 20k)"), part("X1", 6, 3, 0, "GAIN=200k LOW=-14 HIGH=14 GBW=1meg SR=500k"), part("RL", 13, 6, 1, "10k"), part("G1", 6, 10)],
    [[0, 4, 4, 4], [4, 0, 4, 2], [4, 0, 9, 0], [9, 0, 9, 3], [8, 3, 13, 3], [13, 3, 13, 4], [0, 8, 0, 9], [0, 9, 13, 9], [13, 8, 13, 9], [6, 9, 6, 10]], "150u"),
  spectrum(rc("fourier/05-filtered-square", "Spectrum: a filter cleans a square wave", "PULSE(-1 1 0 1u 1u 499u 1m)", "159n", "10m")),
  spectrum(example("fourier/10-common-emitter", "Distortion: a transistor without feedback",
    [part("V1", 15, 6, 1, "12"), part("V2", 2, 10, 1, "SIN(0.65 5m 1k)"), part("R1", 8, 3, 1, "4.7k"), part("Q1", 8, 8, 0, "IS=10f BF=200 BR=1"), part("G1", 8, 14),
      part("NL1", 2, 8, 3, "in"), part("NL2", 10, 5, 0, "out")],
    [[8, 5, 10, 5], [2, 8, 6, 8], [8, 5, 8, 6], [8, 0, 8, 1], [8, 0, 15, 0], [15, 0, 15, 4], [15, 8, 15, 13], [2, 12, 2, 13], [2, 13, 15, 13], [8, 10, 8, 13], [8, 13, 8, 14]], "5m")),
  pushPull("fourier/11-push-pull-crossover", "Distortion: a push-pull stage has a gap around zero"),
  pushPull("fourier/12-push-pull-in-the-loop", "Distortion: feedback closes that gap", "GAIN=200k LOW=-11 HIGH=11 GBW=3meg SR=13meg ROUT=125 IMAX=30m"),
  sweep(example("ac/36-transformer", "Transformer: the range it passes",
    [part("V1", 0, 4, 1, "0 AC 1"), part("R1", 5, 0, 0, "50"), part("T1", 12, 4, 0, "RATIO=0.5 L=10m K=0.99"), part("R2", 19, 4, 1, "1k"), part("G1", 5, 9), part("G2", 16, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8], [5, 8, 5, 9], [14, 0, 14, 2], [14, 0, 19, 0], [19, 0, 19, 2],
      [14, 6, 14, 8], [14, 8, 19, 8], [19, 6, 19, 8], [16, 8, 16, 9]]), "1", "100meg"),
  sweep(commonEmitter("ac/13-common-emitter", "Amplifier: gain against frequency", "0 AC 1"), "100m", "1meg"),
  sweep(commonSource("ac/23-common-source", "Gain of the MOSFET amplifier", "0 AC 1"), "100m", "1meg"),
  sweep(example("ac/31-common-emitter-bandwidth", "Amplifier: how high it reaches",
    [part("V1", 26, 8, 1, "12"), part("V2", -9, 11, 1, "0 AC 1"), part("R5", -4, 9, 0, "1k"), part("C1", 3, 9, 0, "10u"), part("R1", 9, 4, 1, "47k"),
      part("R2", 9, 13, 1, "10k"), part("R3", 14, 4, 1, "4.7k"), part("R4", 14, 14, 1, "1k"), part("C2", 20, 14, 1, "100u"), part("Q1", 14, 9, 0, SLOW_NPN),
      part("G1", 9, 18)],
    [[-9, 9, -6, 9], [-2, 9, 1, 9], [5, 9, 12, 9], [9, 6, 9, 9], [9, 9, 9, 11], [14, 6, 14, 7], [14, 11, 14, 12], [14, 11, 20, 11], [20, 11, 20, 12],
      [9, 0, 9, 2], [14, 0, 14, 2], [9, 0, 26, 0], [26, 0, 26, 6], [26, 10, 26, 17], [-9, 13, -9, 17], [9, 15, 9, 17], [9, 17, 9, 18],
      [14, 16, 14, 17], [20, 16, 20, 17], [-9, 17, 26, 17]]), "10", "1g"),
  sweep(example("ac/32-cascode-bandwidth", "Cascode: the same gain, ten times the bandwidth",
    [part("V1", 26, 13, 1, "12"), part("V2", -9, 20, 1, "0 AC 1"), part("V3", 10, 11, 1, "4"), part("R5", -5, 17, 0, "1k"), part("C1", 1, 17, 0, "10u"),
      part("R1", 6, 4, 1, "47k"), part("R2", 6, 21, 1, "10k"), part("R3", 14, 3, 1, "4.7k"), part("R4", 14, 22, 1, "1k"), part("C2", 20, 22, 1, "100u"),
      part("Q1", 14, 17, 0, SLOW_NPN), part("Q2", 14, 8, 0, SLOW_NPN), part("G1", 10, 27), part("G2", 10, 13)],
    [[-9, 17, -9, 18], [-9, 17, -7, 17], [-3, 17, -1, 17], [3, 17, 12, 17], [6, 6, 6, 17], [6, 17, 6, 19], [6, 0, 6, 2], [6, 0, 26, 0], [14, 0, 14, 1],
      [14, 5, 14, 6], [10, 8, 12, 8], [10, 8, 10, 9], [14, 10, 14, 15], [14, 19, 14, 20], [14, 19, 20, 19], [20, 19, 20, 20], [26, 0, 26, 11],
      [26, 15, 26, 26], [-9, 22, -9, 26], [6, 23, 6, 26], [14, 24, 14, 26], [20, 24, 20, 26], [-9, 26, 26, 26], [10, 26, 10, 27]]), "10", "1g"),
  repeated("sweeps/04-npn-curves", "Sweep: the curves of a transistor", transistorTest(part("I1", 0, 11, 3, "10u"), "Q1", NPN),
    { along: "V1", from: "0", to: "10", curves: "values", of: "I1", values: "10u 20u 30u 40u 50u", show: "I(Q1.c)" }),
  repeated("sweeps/05-nmos-curves", "Sweep: the curves of a MOSFET", transistorTest(part("V2", 0, 11, 1, "2"), "M1", "VTO=1.5 KP=1m LAMBDA=0.02"),
    { along: "V1", from: "0", to: "10", curves: "values", of: "V2", values: "1 2.5 3.5 4.5", show: "I(M1.d)" }),
  repeated("sweeps/02-load-power", "Sweep: which load takes the most power", example("", "",
    [part("V1", 0, 4, 1, "12"), part("R1", 5, 0, 0, "50"), part("R2", 10, 4, 1, "50"), part("G1", 5, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 10, 0], [10, 0, 10, 2], [0, 6, 0, 8], [0, 8, 10, 8], [10, 6, 10, 8], [5, 8, 5, 9]]),
    { along: "R2", from: "5", to: "205", show: "P(R2)" }),
  repeated("sweeps/09-cmos-inverter", "Sweep: where an inverter switches", example("", "",
    [part("V1", 18, 7, 1, "5"), part("V2", 0, 10, 1, "0"), pmos("M2", 10, 3, 0, "VTO=-1 KP=200u LAMBDA=0.02"), part("M1", 10, 11, 0, "VTO=1 KP=200u LAMBDA=0.02"), part("G1", 10, 15)],
    [[10, 0, 18, 0], [10, 0, 10, 1], [18, 0, 18, 5], [10, 5, 10, 9], [10, 7, 13, 7], [6, 3, 8, 3], [6, 3, 6, 11], [6, 11, 8, 11], [0, 7, 6, 7], [0, 7, 0, 8],
      [0, 12, 0, 14], [10, 13, 10, 14], [10, 14, 10, 15], [18, 9, 18, 14], [0, 14, 18, 14]]),
    { along: "V2", from: "0", to: "5", show: "V(n3)" }),
  repeated("sweeps/11-schmitt-trigger-up", "Sweep: a circuit with a memory", example("", "",
    [part("V1", 0, 4, 1, "0"), part("X1", 8, 3, 0, OPAMP), part("R1", 6, 12, 1, "10k"), part("R2", 8, 9, 0, "10k"), part("G1", 3, 16)],
    [[0, 2, 6, 2], [6, 4, 6, 10], [10, 3, 10, 9], [10, 3, 13, 3], [0, 6, 0, 15], [0, 15, 6, 15], [6, 14, 6, 15], [3, 15, 3, 16]]),
    { along: "V1", from: "-10", to: "10", show: "V(n3)" }),
  repeated("sweeps/06-rc-charging-capacitors", "Sweep: four capacitors charging", rc("", "", "5", "1u", "5m"),
    { curves: "values", of: "C1", values: "220n 470n 1u 2.2u", show: "V(n2)" }),
  repeated("sweeps/07-rlc-resonance-resistors", "Sweep: resonance with five resistors", RESONANCE,
    { curves: "values", of: "R1", values: "2 5 10 31.6 100", show: "V(n3)" }),
  repeated("sweeps/15-butterworth-tolerance", "Tolerance: a radio filter from real parts", RADIO_FILTER,
    { curves: "tolerance", R: "", C: "5", L: "5", show: "V(n4)" }, { from: "500k", to: "1.5meg" }),
  { live: true, ...example("live/01-switch-on-off-on", "Live: charge and discharge a capacitor by hand",
    [part("V1", 0, 4, 1, "5"), part("S1", 5, 0, 0, "OPEN"), part("R1", 11, 0, 0, "1k"), part("R2", 21, 4, 1, "2k"), part("C1", 16, 4, 1, "1u"), part("G1", 8, 9)],
    [[0, 2, 0, 0], [0, 0, 3, 0], [7, 0, 9, 0], [13, 0, 21, 0], [16, 0, 16, 2], [21, 0, 21, 2], [0, 6, 0, 8], [0, 8, 21, 8], [16, 6, 16, 8], [21, 6, 21, 8],
      [8, 8, 8, 9]], "8m") },
  { live: true, ...example("live/10-button-drives-coil", "Live: a button switches a coil",
    [part("V1", 22, 9, 1, "12"), part("S1", 2, 3, 1, "OPEN"), part("R1", 2, 8, 1, "4.7k"), part("R2", 5, 15, 1, "10k"), part("Q1", 10, 12, 0, NPN), part("L1", 10, 3, 1, "50m"),
      part("R3", 10, 7, 1, "100"), part("D1", 15, 5, 3, "IS=1n N=1.8"), part("G1", 10, 19)],
    [[2, 0, 22, 0], [2, 0, 2, 1], [2, 5, 2, 6], [2, 10, 2, 12], [2, 12, 8, 12], [5, 12, 5, 13], [5, 17, 5, 18], [10, 0, 10, 1], [10, 9, 10, 10], [10, 10, 15, 10],
      [15, 7, 15, 10], [15, 0, 15, 3], [10, 14, 10, 18], [10, 18, 10, 19], [22, 0, 22, 7], [22, 11, 22, 18], [5, 18, 22, 18]], "6m", "steady") },
  { live: true, ...example("live/12-volume-control", "Live: turn up the volume of an amplifier",
    [part("V1", 25, 12, 1, "12"), part("V2", 0, 14, 1, "SIN(0 100m 1k)"), as("K", "RP1", 5, 14, 1, "R=10k POS=10"), part("C1", 10, 14, 0, "10u"), part("R1", 14, 9, 1, "47k"),
      part("R2", 14, 17, 1, "10k"), part("R3", 18, 9, 1, "4.7k"), part("R4", 18, 19, 1, "1k"), part("Q1", 18, 14, 0, NPN), part("G1", 10, 23)],
    [[0, 12, 5, 12], [7, 14, 8, 14], [12, 14, 16, 14], [14, 11, 14, 14], [14, 14, 14, 15], [14, 5, 14, 7], [18, 11, 18, 12], [18, 5, 18, 7], [14, 5, 25, 5], [25, 5, 25, 10],
      [18, 16, 18, 17], [0, 16, 0, 22], [5, 16, 5, 22], [14, 19, 14, 22], [18, 21, 18, 22], [25, 14, 25, 22], [0, 22, 25, 22], [10, 22, 10, 23]], "6m", "steady") },
  example("circuits/69-gate-drives-led", "Logic: a gate lights an LED",
    [part("V1", 0, 5, 1, "0.4"), as("NOT", "U1", 5, 3, 0, GATE), part("R1", 10, 3, 0, "150"), as("E", "D1", 14, 6, 1, "IS=1e-18 N=1.8"), as("NOT", "U2", 19, 3, 0, GATE),
      part("R2", 24, 6, 1, "10k"), part("G1", 12, 10)],
    [[0, 3, 3, 3], [7, 3, 8, 3], [12, 3, 17, 3], [14, 3, 14, 4], [21, 3, 24, 3], [24, 3, 24, 4], [0, 7, 0, 9], [14, 8, 14, 9], [24, 8, 24, 9], [0, 9, 24, 9], [12, 9, 12, 10]]),
  example("circuits/68-full-adder", "Logic: gates that add three bits",
    [part("V1", -2, 2, 1, "5"), part("V2", 4, 4, 1, "5"), part("V3", 10, 7, 1, "5"), as("XOR", "U1", 10, 1, 0, GATE), as("XOR", "U2", 20, 2, 0, GATE), as("AND", "U3", 20, 15, 0, GATE),
      as("AND", "U4", 20, 7, 0, GATE), as("OR", "U5", 28, 11, 0, GATE), part("R1", 34, 4, 1, "1k"), part("R2", 34, 13, 1, "1k"),
      part("G1", -2, 4), part("G2", 4, 6), part("G3", 10, 9), part("G4", 34, 6), part("G5", 34, 15)],
    [[-2, 0, 8, 0], [1, 0, 1, 14], [1, 14, 18, 14], [4, 2, 8, 2], [7, 2, 7, 16], [7, 16, 18, 16], [12, 1, 18, 1], [14, 1, 14, 6], [14, 6, 18, 6], [10, 5, 15, 5], [15, 3, 15, 8], [15, 3, 18, 3],
      [15, 8, 18, 8], [22, 2, 34, 2], [22, 7, 24, 7], [24, 7, 24, 10], [24, 10, 26, 10], [22, 15, 24, 15], [24, 12, 24, 15], [24, 12, 26, 12], [30, 11, 34, 11]]),
  example("transient/66-edge-detector", "Logic: one pulse for each edge",
    [part("V1", 0, 5, 1, "PULSE(0 5 2u 50n 50n 10u 20u)"), part("R1", 6, 6, 0, "1k"), part("C1", 10, 8, 1, "1n"), as("XOR", "U1", 14, 4, 0, "VDD=5 ROUT=100 TD=30n"),
      part("R2", 19, 7, 1, "1k"), part("G1", 8, 12)],
    [[0, 3, 12, 3], [3, 3, 3, 6], [3, 6, 4, 6], [8, 6, 11, 6], [11, 5, 11, 6], [11, 5, 12, 5], [16, 4, 19, 4], [19, 4, 19, 5], [0, 7, 0, 11], [10, 10, 10, 11], [19, 9, 19, 11],
      [0, 11, 19, 11], [8, 11, 8, 12]], "40u", "steady"),
  example("transient/70-shift-register", "Logic: a shift register",
    [part("V1", 4, 14, 1, "PULSE(0 5 1u 20n 20n 1u 2u)"), part("V2", -5, 6, 1, "PULSE(0 5 2u 20n 20n 2u 100u)"),
      ...[0, 1, 2].flatMap((k) => [as("DFF", `U${k + 1}`, 8 + 14 * k, 5, 0, MEMORY), part(`R${k + 1}`, 14 + 14 * k, 7, 1, "10k"), part(`G${k + 1}`, 14 + 14 * k, 9)]),
      part("G4", 4, 16), part("G5", -5, 8)],
    [[-5, 4, 5, 4], [11, 4, 19, 4], [25, 4, 33, 4], [39, 4, 42, 4], [4, 12, 32, 12],
      ...[0, 1, 2].flatMap((k): Wire[] => [[14 + 14 * k, 4, 14 + 14 * k, 5], [4 + 14 * k, 6, 5 + 14 * k, 6], [4 + 14 * k, 6, 4 + 14 * k, 12]])], "14u", "steady"),
  example("transient/70-shift-register", "Named nets: the shift register with labels for wires",
    [part("V1", -7, 9, 1, "PULSE(0 5 1u 20n 20n 1u 2u)"), part("V2", -1, 9, 1, "PULSE(0 5 2u 20n 20n 2u 100u)"),
      ...[0, 1, 2].flatMap((k) => [as("DFF", `U${k + 1}`, 8 + 14 * k, 5, 0, MEMORY), part(`R${k + 1}`, 14 + 14 * k, 7, 1, "10k"), part(`G${k + 1}`, 14 + 14 * k, 9),
        as("N", `NL${3 * k + 1}`, 5 + 14 * k, 6, 2, "CLK"), as("N", `NL${3 * k + 2}`, 14 + 14 * k, 4, 3, `Q${k + 1}`)]),
      part("G4", -7, 11), part("G5", -1, 11), as("N", "NL3", -7, 7, 3, "CLK"), as("N", "NL6", -1, 7, 3, "DATA"), as("N", "NL9", 5, 4, 2, "DATA")],
    [[11, 4, 19, 4], [25, 4, 33, 4], [39, 4, 42, 4], ...[0, 1, 2].map((k): Wire => [14 + 14 * k, 4, 14 + 14 * k, 5])], "14u", "steady"),
  example("transient/72-decade-counter", "Logic: a counter that starts again at ten",
    [part("V1", 1, 9, 1, "PULSE(0 5 1u 20n 20n 1u 2u)"), as("COUNTER", "U1", 10, 6, 0, MEMORY), as("AND", "U2", 10, 13, 2, "VDD=5 ROUT=50 TD=20n"),
      ...[0, 1, 2, 3].map((k) => part(`R${k}`, 24, 4 * k, 0, "10k")), part("G1", 1, 11), part("G2", 26, 13)],
    [[1, 5, 7, 5], [1, 5, 1, 7], [13, 3, 19, 3], [19, 0, 19, 3], [19, 0, 22, 0], [13, 5, 20, 5], [20, 4, 20, 5], [20, 4, 22, 4],
      [13, 7, 20, 7], [20, 7, 20, 8], [20, 8, 22, 8], [13, 9, 19, 9], [19, 9, 19, 12], [19, 12, 22, 12], [26, 0, 26, 13], [17, 5, 17, 14], [12, 14, 17, 14], [15, 9, 15, 12], [12, 12, 15, 12],
      [5, 13, 8, 13], [5, 7, 5, 13], [5, 7, 7, 7]], "44u", "steady"),
  example("transient/78-counter-staircase", "Logic: a counter and a ladder make a staircase",
    [part("V1", 0, 8, 1, "PULSE(0 5 5u 20n 20n 5u 10u)"), as("COUNTER", "U1", 6, 6, 0, "VDD=5 ROUT=50 TD=50n"), part("R1", 16, -3, 0, "20k"), part("R2", 24, -3, 0, "20k"),
      part("R3", 20, -1, 1, "10k"), part("R4", 16, 2, 0, "20k"), part("R5", 20, 4, 1, "10k"), part("R6", 16, 7, 0, "20k"), part("R7", 20, 9, 1, "10k"), part("R8", 16, 12, 0, "20k"),
      part("C1", 24, 14, 1, "50p"), part("G1", 0, 10), part("G2", 26, -3), part("G3", 24, 16)],
    [[0, 5, 3, 5], [0, 5, 0, 6], [9, 3, 10, 3], [10, -3, 10, 3], [10, -3, 14, -3], [18, -3, 22, -3], [9, 5, 12, 5], [12, 2, 12, 5], [12, 2, 14, 2], [18, 2, 20, 2], [20, 1, 20, 2],
      [9, 7, 14, 7], [18, 7, 20, 7], [20, 6, 20, 7], [9, 9, 11, 9], [11, 9, 11, 12], [11, 12, 14, 12], [18, 12, 24, 12], [20, 11, 20, 12]], "200u", "steady"),
  example("transient/74-555-astable", "Logic: an oscillator with a 555",
    [part("V1", 0, 8, 1, "9"), part("R1", 4, 4, 1, "1k"), part("R2", 4, 8, 1, "10k"), part("C1", 4, 12, 1, "10n"), as("TIMER", "U1", 14, 8, 0, "ROUT=10 TD=100n"),
      part("R3", 22, 11, 1, "1k"), part("G1", 14, 16)],
    [[0, 0, 15, 0], [0, 0, 0, 6], [4, 0, 4, 2], [13, 0, 13, 4], [15, 0, 15, 4], [4, 6, 10, 6], [4, 10, 10, 10], [9, 8, 9, 10], [9, 8, 10, 8], [18, 8, 22, 8], [22, 8, 22, 9],
      [0, 10, 0, 15], [4, 14, 4, 15], [14, 12, 14, 15], [14, 15, 14, 16], [22, 13, 22, 15], [0, 15, 22, 15]], "1m"),
  withModels([KOP741], example("transient/97-imported-opamp-slews", "From a model file: an op-amp that cannot keep up",
    [part("V1", -2, 12, 1, "15"), part("V3", 4, 12, 1, "PULSE(-5 5 10u 0.1u 0.1u 60u 200u)"), as("SUB", "X1", 14, 8, 0, "KOP741 OPAMP5 1,2,3,4,5"), part("V2", 14, 13, 1, "-15"),
      part("R1", 20, 12, 1, "2k"), part("C1", 24, 12, 1, "100p"), part("G1", 14, 16)],
    [[-2, 4, -2, 10], [-2, 4, 14, 4], [14, 4, 14, 6], [4, 9, 4, 10], [4, 9, 12, 9], [14, 10, 14, 11], [10, 7, 12, 7], [10, 2, 10, 7], [10, 2, 18, 2], [18, 2, 18, 8], [16, 8, 24, 8], [20, 8, 20, 10],
      [24, 8, 24, 10], [-2, 14, -2, 15], [4, 14, 4, 15], [-2, 15, 24, 15], [20, 14, 20, 15], [24, 14, 24, 15], [14, 15, 14, 16]], "150u", "steady")),
  withModels([KSW, KMOV], example("transient/104-imported-surge", "From a model file: a varistor stops a surge",
    [part("V1", 0, 10, 1, "12"), part("V2", 6, 13, 1, "PULSE(5 0 100u 1u 1u 1m 2m)"), part("L1", 22, 2, 1, "10m"), as("SUB", "X1", 16, 11, 0, "KSW BOX c,n,p"), as("SUB", "X2", 28, 4, 1, "KMOV BOX 2,1"),
      part("C1", 28, 11, 1, "1n"), part("G1", 14, 17)],
    [[0, 0, 28, 0], [0, 0, 0, 8], [22, 4, 22, 10], [20, 10, 22, 10], [22, 8, 28, 8], [28, 8, 28, 9], [6, 10, 12, 10], [6, 10, 6, 11], [6, 15, 6, 17], [12, 12, 12, 17], [0, 12, 0, 17], [0, 17, 28, 17], [28, 13, 28, 17]], "400u", "steady")),
  { live: true, ...example("live/17-two-switches-one-lamp", "Live: two switches for one lamp",
    [part("V1", 0, 9, 1, "5"), part("S1", 4, 0, 0, "OPEN"), part("R1", 8, 2, 1, "10k"), part("S2", 4, 7, 0, "OPEN"), part("R2", 8, 9, 1, "10k"), as("XOR", "U1", 16, 3, 0, GATE),
      part("R3", 22, 3, 0, "220"), as("E", "D1", 26, 6, 1, "IS=1e-18 N=1.8 RS=4"), part("G1", 13, 12), part("G2", 8, 4)],
    [[0, 0, 2, 0], [0, 0, 0, 7], [0, 7, 2, 7], [6, 0, 11, 0], [11, 0, 11, 2], [11, 2, 14, 2], [6, 7, 11, 7], [11, 4, 11, 7], [11, 4, 14, 4], [18, 3, 20, 3], [24, 3, 26, 3], [26, 3, 26, 4],
      [26, 8, 26, 11], [0, 11, 26, 11], [13, 11, 13, 12]], "50u", "steady") },
  { live: true, ...example("live/16-switch-counts", "Live: count the clicks of a switch",
    [part("V1", 0, 6, 1, "5"), part("S1", 5, 7, 1, "OPEN"), part("R1", 5, 2, 1, "10k"), part("C1", 9, 7, 1, "10n"), as("SCHMITT", "U1", 13, 4, 0, "VDD=5 ROUT=50 TD=100n"),
      as("COUNTER", "U2", 21, 5, 0, "VDD=5 ROUT=50 TD=100n"), part("R2", 31, 7, 1, "10k"), part("R3", 27, 7, 1, "10k"), part("G1", 13, 11)],
    [[0, 0, 5, 0], [0, 0, 0, 4], [5, 4, 5, 5], [5, 4, 11, 4], [9, 4, 9, 5], [15, 4, 18, 4], [24, 2, 31, 2], [31, 2, 31, 5], [24, 4, 27, 4], [27, 4, 27, 5], [0, 8, 0, 10], [5, 9, 5, 10],
      [9, 9, 9, 10], [27, 9, 27, 10], [31, 9, 31, 10], [0, 10, 31, 10], [13, 10, 13, 11]], "8m", "steady") },
  example("errors/parallel-sources", "Mistake: sources in parallel",
    [part("V1", 0, 4, 1, "5"), part("V2", 6, 4, 1, "5"), part("R1", 12, 4, 1, "1k"), part("G1", 6, 9)],
    [[0, 2, 0, 0], [0, 0, 12, 0], [6, 0, 6, 2], [12, 0, 12, 2], [0, 6, 0, 8], [0, 8, 12, 8], [6, 6, 6, 8], [6, 8, 6, 9],
      [12, 6, 12, 8]]),
];
