// Turns a drawing into the netlist the solver reads.
import { type Drawing, type Kind, type Part, type Point, ends, isMosfet, key, pins } from "./drawing";
import { coils, halves, hasModel } from "./value";

export interface Nets {
  /** Net name at every pin and wire end. Wires without parts have no entry. */
  readonly at: ReadonlyMap<string, string>;
  /** The points of each net. Ground is called "0". */
  readonly points: ReadonlyMap<string, Point[]>;
}

/**
 * Finds which points are joined by wires. Nets are numbered in the order the
 * parts were added, so moving a part does not rename them.
 */
export function findNets(d: Drawing): Nets {
  const parent = new Map<string, string>();
  const find = (k: string): string => {
    let root = k;
    while (parent.has(root) && parent.get(root) !== root) root = parent.get(root)!;
    parent.set(k, root);
    return root;
  };
  const all = new Map<string, Point>();
  for (const p of [...d.parts.flatMap(pins), ...d.wires.flatMap(ends)]) all.set(key(p), p);
  for (const w of d.wires) {
    const [a, b] = ends(w).map(key) as [string, string];
    parent.set(find(a), find(b));
  }
  const names = new Map<string, string>();
  for (const part of d.parts) if (part.kind === "G") names.set(find(key([part.x, part.y])), "0");
  let next = 1;
  // Voltmeters and oscilloscopes last: adding one must not rename anything.
  const [watching, taking] = [true, false].map((only) => d.parts.filter((p) => onlyWatches(p.kind) === only));
  for (const p of [...taking!, ...watching!].flatMap(pins)) {
    const root = find(key(p));
    if (!names.has(root)) names.set(root, `n${next++}`);
  }
  const at = new Map<string, string>(), points = new Map<string, Point[]>();
  for (const [k, p] of all) {
    const name = names.get(find(k));
    if (name === undefined) continue;
    at.set(k, name);
    points.set(name, [...(points.get(name) ?? []), p]);
  }
  return { at, points };
}

/** Ideal voltmeters and oscilloscopes take no current, so the solver never hears of them. */
export const onlyWatches = (kind: Kind): boolean => kind === "U" || kind === "O";

/** How the model lines of each kind are called, and their type in SPICE. */
const MODEL_NAMES: Partial<Record<Kind, readonly [name: string, type: string]>> =
  { D: ["DIODE", "D"], Z: ["ZENER", "D"], E: ["LED", "D"], Q: ["NPN", "NPN"], B: ["PNP", "PNP"], M: ["NMOS", "NMOS"], P: ["PMOS", "PMOS"], X: ["AMP", "OPAMP"] };

/** The part on the drawing that a name in the solver's answer belongs to. A potentiometer
 *  and a transformer have several names in the netlist, and a series resistance and an ammeter their own. */
export const drawnPart = (name: string): string =>
  name.replace(/\.rs$/, "").replace(/^(RP\w+)_[12]$/, "$1").replace(/^L(T\w+)_[12]$/, "$1").replace(/^K(T\w+)$/, "$1").replace(/^V(AM\w+)$/, "$1");

/** The same inside a message. */
export const drawnParts = (message: string): string =>
  message.replace(/\bPOT\((RP\w+)_1,\1_2\)/g, "$1").replace(/\bL(T\w+)_([12])\b/g, (_, name: string, coil: string) => `${name} (${coil === "1" ? "first" : "second"} coil)`)
    .replace(/\b(RP\w+)_[12]\b/g, "$1").replace(/\bK(T\w+)\b/g, "$1").replace(/\bV(AM\w+)\b/g, "$1").replace(/\b([DL]\w+)\.rs\b/g, "$1");

/** extra: lines to add before ".end". */
export function toNetlist(d: Drawing, nets = findNets(d), extra: readonly string[] = []): string {
  // Diodes, transistors and op-amps keep their numbers in a model line. Those with the
  // same numbers share one.
  const models = new Map<string, string>();
  const model = (part: Part): string => {
    const [name, type] = MODEL_NAMES[part.kind]!;
    const text = `${type}(${part.value})`;
    if (!models.has(text)) models.set(text, `${name}${models.size + 1}`);
    return models.get(text)!;
  };
  const lines = d.parts.filter((p) => p.kind !== "G" && !onlyWatches(p.kind)).flatMap((part) => {
    const nodes = pins(part).map((p) => nets.at.get(key(p)));
    if (part.kind === "K") {
      const [end, slider, other] = nodes, [first, second] = halves(part.value);
      return [`${part.name}_1 ${end} ${slider} ${first}`, `${part.name}_2 ${slider} ${other} ${second}`];
    }
    if (part.kind === "T") {
      const { inductance, resistance, coupling } = coils(part.value);
      const coil = (i: 0 | 1) => `L${part.name}_${i + 1} ${nodes[2 * i]} ${nodes[2 * i + 1]} ${inductance[i]}${resistance[i] > 0 ? ` RS=${resistance[i]}` : ""}`;
      return [coil(0), coil(1), `K${part.name} L${part.name}_1 L${part.name}_2 ${coupling}`];
    }
    // An ideal ammeter is a source of 0 V, whose current the solver works out.
    if (part.kind === "A") return [`V${part.name} ${nodes.join(" ")} 0`];
    if (isMosfet(part.kind)) nodes.push(nodes[2]); // the body, which is joined to the source
    return [part.name, ...nodes, hasModel(part.kind) ? model(part) : part.value].join(" ");
  });
  for (const [text, name] of models) lines.push(`.model ${name} ${text}`);
  return [...lines, ...extra, ".end", ""].join("\n");
}
