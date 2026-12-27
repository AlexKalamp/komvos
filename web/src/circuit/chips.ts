// The logic chips: their pins on the drawing, and what those say.
type Point = readonly [x: number, y: number];

/** Named as in the netlist. */
export const CHIP_KINDS = ["NOT", "SCHMITT", "AND", "OR", "NAND", "NOR", "XOR", "DFF", "JKFF", "COUNTER", "TIMER"] as const;
export type ChipKind = (typeof CHIP_KINDS)[number];
export const isChip = (kind: string): kind is ChipKind => (CHIP_KINDS as readonly string[]).includes(kind);

export interface ChipPin {
  /** As in the solver's answer: "U1.clk". */
  readonly name: string;
  /** On the drawing. */
  readonly label: string;
  /** From the centre, in grid steps, before the part is turned. */
  readonly at: Point;
  /** Whether it is read or driven as 0 or 1. The other pins of a timer are analogue. */
  readonly logic?: "in" | "out";
  /** What it is joined to if nothing is wired to it. */
  readonly idle?: "ground" | "vcc";
}

export interface Chip {
  readonly title: string;
  /** In the order of the netlist. */
  readonly pins: readonly ChipPin[];
  /** Half its width and height on the drawing, in drawing units. */
  readonly body: Point;
  /** Drawn as a box with the names of its pins, rather than as the symbol of a gate. */
  readonly box: boolean;
}

const pin = (name: string, x: number, y: number, logic?: "in" | "out", more: Partial<ChipPin> = {}): ChipPin =>
  ({ name, label: name.toUpperCase(), at: [x, y], ...(logic && { logic }), ...more });
const gate = (title: string, ...inputs: readonly Point[]): Chip =>
  ({ title, box: false, body: [30, inputs.length > 1 ? 30 : 18], pins: [...inputs.map(([x, y], i) => pin("ab"[i]!, x, y, "in")), pin("q", 2, 0, "out")] });
const two = (title: string) => gate(title, [-2, -1], [-2, 1]);
const RESET = (x: number, y: number) => pin("r", x, y, "in", { idle: "ground" });

export const CHIPS: Record<ChipKind, Chip> = {
  NOT: gate("Inverter", [-2, 0]), SCHMITT: gate("Schmitt inverter", [-2, 0]),
  AND: two("AND gate"), OR: two("OR gate"), NAND: two("NAND gate"), NOR: two("NOR gate"), XOR: two("XOR gate"),
  DFF: { title: "D flip-flop", box: true, body: [42, 40], pins: [pin("d", -3, -1, "in"), pin("clk", -3, 1, "in"), RESET(0, 3), pin("q", 3, -1, "out"), pin("nq", 3, 1, "out")] },
  JKFF: { title: "JK flip-flop", box: true, body: [42, 40],
    pins: [pin("j", -3, -1, "in"), pin("k", -3, 1, "in"), pin("clk", -3, 0, "in"), RESET(0, 3), pin("q", 3, -1, "out"), pin("nq", 3, 1, "out")] },
  COUNTER: { title: "4-bit counter", box: true, body: [42, 80],
    pins: [pin("clk", -3, -1, "in"), RESET(-3, 1), ...[0, 1, 2, 3].map((bit) => pin(`q${bit}`, 3, 2 * bit - 3, "out"))] },
  TIMER: { title: "555 timer", box: true, body: [58, 58],
    pins: [pin("gnd", 0, 4), pin("trig", -4, 2, "in"), pin("out", 4, 0, "out"), pin("reset", 1, -4, "in", { label: "RST", idle: "vcc" }), pin("ctrl", 4, 2), pin("thr", -4, 0, "in"),
      pin("dis", -4, -2), pin("vcc", -1, -4)] },
};

/** What a chip does with 0 and 1, in words for the panel. level: of a pin, by its name. */
export function chipRows(kind: ChipKind, level: (pin: string) => boolean | undefined): [string, string][] {
  const digit = (name: string) => ({ true: "1", false: "0" })[String(level(name))] ?? "?";
  if (kind === "TIMER") return [["Output", level("out") ? "high" : "low"], ["Discharge pin", level("out") ? "off" : "joined to ground"]];
  const { pins } = CHIPS[kind], read = pins.filter((p) => p.logic === "in").map((p) => `${p.label} = ${digit(p.name)}`).join(", ");
  if (kind === "COUNTER") return [["Count", `${countOf(level)}, or ${[3, 2, 1, 0].map((bit) => digit(`q${bit}`)).join("")} in binary`], ["Inputs", read]];
  return [[pins.filter((p) => p.logic === "in").length > 1 ? "Inputs" : "Input", read], [kind === "DFF" || kind === "JKFF" ? "Holds" : "Output", digit("q")]];
}

export const countOf = (level: (pin: string) => boolean | undefined): number =>
  [0, 1, 2, 3].reduce((sum, bit) => sum + (level(`q${bit}`) ? 2 ** bit : 0), 0);
