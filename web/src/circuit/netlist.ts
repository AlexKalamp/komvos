// Turns a drawing into the netlist the solver reads.
import { CHIPS, isChip } from "./chips";
import { type Drawing, type Kind, type Part, type Point, ends, isMosfet, key, pins } from "./drawing";
import { modelOf, modelsInUse, pinsOf, readPlaced } from "./imported";
import { coils, halves, hasModel } from "./value";

export interface Nets {
  /** Net name at every pin and wire end. Wires without parts have no entry. */
  readonly at: ReadonlyMap<string, string>;
  /** The points of each net. Ground is called "0". */
  readonly points: ReadonlyMap<string, Point[]>;
  /** The nets that a label names. */
  readonly named: ReadonlySet<string>;
}

/**
 * Finds which points are joined, by wires or by labels with the same name. Nets
 * are numbered in the order the parts were added, so moving a part does not rename them.
 * A net with a label is called by it, but keeps its number free, so that the others keep theirs.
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
  const labels = d.parts.filter((p) => p.kind === "N"), sameName = new Map<string, string>();
  for (const { value, x, y } of labels) {
    const k = key([x, y]), first = sameName.get(plainName(value));
    if (first === undefined) sameName.set(plainName(value), k);
    else parent.set(find(k), find(first));
  }
  const names = new Map<string, string>(), named = new Set<string>();
  for (const part of d.parts) if (part.kind === "G" || (part.kind === "N" && plainName(part.value) === "0")) names.set(find(key([part.x, part.y])), "0");
  for (const { value, x, y } of labels) {
    const root = find(key([x, y]));
    if (names.has(root)) continue; // it has two names, and the first one counts
    names.set(root, value);
    named.add(value);
  }
  const numbered = new Set<string>();
  let next = 1;
  // Voltmeters and oscilloscopes last: adding one must not rename anything.
  const [watching, taking] = [true, false].map((only) => d.parts.filter((p) => onlyWatches(p.kind) === only));
  for (const p of [...taking!, ...watching!].flatMap(pins)) {
    const root = find(key(p));
    if (numbered.has(root) || names.get(root) === "0") continue;
    numbered.add(root);
    // A label may use such a name too.
    while (!names.has(root) && sameName.has(`n${next}`)) ++next;
    if (!names.has(root)) names.set(root, `n${next}`);
    ++next;
  }
  const at = new Map<string, string>(), points = new Map<string, Point[]>();
  for (const [k, p] of all) {
    const name = names.get(find(k));
    if (name === undefined) continue;
    at.set(k, name);
    points.set(name, [...(points.get(name) ?? []), p]);
  }
  return { at, points, named };
}

/** Large and small letters mean the same in a netlist, and GND is another name for 0. */
const plainName = (name: string): string => name.toLowerCase().replace(/^gnd$/, "0");

/** What a label joins, in words. */
export function labelNote(d: Drawing, nets: Nets, label: Part): string {
  const name = plainName(label.value);
  if (name === "0") return "This is ground: 0 V.";
  const others = d.parts.filter((p) => p !== label && p.name !== label.name && p.kind === "N");
  const twins = others.filter((p) => plainName(p.value) === name).length;
  const net = nets.at.get(key([label.x, label.y])), aliases = [...new Set(others.filter((p) => plainName(p.value) !== name && nets.at.get(key([p.x, p.y])) === net).map((p) => p.value))];
  return [twins === 0 ? "No other label has this name yet. Labels with the same name are joined, with no wire between them." : `Joined to ${twins === 1 ? "the other label" : `the ${twins} other labels`} with this name.`,
    net === "0" ? "It is on ground, so its voltage is 0 V." : aliases.length > 0 && `The same net is also called ${aliases.join(" and ")}.${plainName(net!) === name ? "" : ` Results call it ${net}.`}`].filter((t) => t).join(" ");
}

/** Ideal voltmeters and oscilloscopes take no current, and labels only name things, so the solver never hears of them. */
export const onlyWatches = (kind: Kind): boolean => kind === "U" || kind === "O" || kind === "N";

/** How the model lines of each kind are called, and their type in SPICE. */
const MODEL_NAMES: Partial<Record<Kind, readonly [name: string, type: string]>> =
  { D: ["DIODE", "D"], Z: ["ZENER", "D"], E: ["LED", "D"], Q: ["NPN", "NPN"], B: ["PNP", "PNP"], M: ["NMOS", "NMOS"], P: ["PMOS", "PMOS"], X: ["AMP", "OPAMP"] };

/** Nets that nothing but a single pin of the circuit is on. */
function looseNets(d: Drawing, nets: Nets): Set<string> {
  const count = new Map<string, number>();
  for (const p of d.parts.filter((p) => !onlyWatches(p.kind)).flatMap(pins)) {
    const net = nets.at.get(key(p))!;
    count.set(net, (count.get(net) ?? 0) + 1);
  }
  return new Set([...count].filter(([, n]) => n === 1).map(([net]) => net));
}

/** The nets of a chip's pins. A reset pin that is left open does nothing, as if it were tied to its resting level. */
export function chipNets(d: Drawing, part: Part, nets: Nets, loose = looseNets(d, nets)): { net: string; loose: boolean }[] {
  if (!isChip(part.kind)) return [];
  const chip = CHIPS[part.kind], found = pins(part).map((p) => nets.at.get(key(p))!);
  return found.map((net, i) => {
    const { idle } = chip.pins[i]!;
    return { net: !idle || !loose.has(net) ? net : idle === "ground" ? "0" : found[chip.pins.findIndex((p) => p.name === "vcc")]!, loose: loose.has(net) };
  });
}

/** The part on the drawing that a name in the solver's answer belongs to. A potentiometer
 *  and a transformer have several names in the netlist, and a series resistance and an ammeter their own. */
export const drawnPart = (name: string): string =>
  name.replace(/\.rs$/, "").replace(/^(RP\w+)_[12]$/, "$1").replace(/^L(T\w+)_[12]$/, "$1").replace(/^K(T\w+)$/, "$1").replace(/^V(AM\w+)$/, "$1").replace(/^([UX]\w+)\..+$/, "$1");

/** The same inside a message. */
export const drawnParts = (message: string): string =>
  message.replace(/\bPOT\((RP\w+)_1,\1_2\)/g, "$1").replace(/\bL(T\w+)_([12])\b/g, (_, name: string, coil: string) => `${name} (${coil === "1" ? "first" : "second"} coil)`)
    .replace(/\b(RP\w+)_[12]\b/g, "$1").replace(/\bK(T\w+)\b/g, "$1").replace(/\bV(AM\w+)\b/g, "$1").replace(/\b([DLX]\w+)\.rs\b/g, "$1")
    .replace(/\b(U\w+)\.(?:top|middle|bottom|up|down|discharge|third)\b/g, "$1").replace(/\b(X\w+)\.[A-Za-z_][\w.]*/g, "$1");

/** extra: lines to add before ".end". */
export function toNetlist(d: Drawing, nets = findNets(d), extra: readonly string[] = []): string {
  const loose = looseNets(d, nets);
  // Diodes, transistors, op-amps and chips keep their numbers in a model line. Those with the
  // same numbers share one.
  const models = new Map<string, string>(), imported = modelsInUse(d);
  const taken = new Set(imported.map((m) => m.name.toUpperCase()));
  const model = (part: Part): string => {
    const [name, type] = isChip(part.kind) ? [part.kind, part.kind] : MODEL_NAMES[part.kind]!;
    const text = `${type}(${part.value})`;
    if (!models.has(text)) {
      let n = models.size + 1;
      while (taken.has(`${name}${n}`)) ++n;
      taken.add(`${name}${n}`);
      models.set(text, `${name}${n}`);
    }
    return models.get(text)!;
  };
  const lines = d.parts.filter((p) => p.kind !== "G" && !onlyWatches(p.kind)).flatMap((part) => {
    const nodes = isChip(part.kind) ? chipNets(d, part, nets, loose).map(({ net }) => net) : pins(part).map((p) => nets.at.get(key(p)));
    if (part.kind === "K") {
      const [end, slider, other] = nodes, [first, second] = halves(part.value);
      return [`${part.name}_1 ${end} ${slider} ${first}`, `${part.name}_2 ${slider} ${other} ${second}`];
    }
    if (part.kind === "T") {
      const { inductance, resistance, coupling } = coils(part.value);
      const coil = (i: 0 | 1) => `L${part.name}_${i + 1} ${nodes[2 * i]} ${nodes[2 * i + 1]} ${inductance[i]}${resistance[i] > 0 ? ` RS=${resistance[i]}` : ""}`;
      return [coil(0), coil(1), `K${part.name} L${part.name}_1 L${part.name}_2 ${coupling}`];
    }
    if (part.kind === "SUB") {
      const placed = readPlaced(part.value)!, known = modelOf(d, part);
      return [[part.name, ...(known ? pinsOf(known).map((pin) => nodes[placed.pins.indexOf(pin)]) : nodes), known?.name ?? placed.model].join(" ")];
    }
    // An ideal ammeter is a source of 0 V, whose current the solver works out.
    if (part.kind === "A") return [`V${part.name} ${nodes.join(" ")} 0`];
    if (isMosfet(part.kind)) nodes.push(nodes[2]); // the body, which is joined to the source
    return [part.name, ...nodes, hasModel(part.kind) ? model(part) : part.value].join(" ");
  });
  for (const [text, name] of models) lines.push(`.model ${name} ${text}`);
  for (const { netlist } of imported) lines.push(netlist.trimEnd());
  return [...lines, ...extra, ".end", ""].join("\n");
}
