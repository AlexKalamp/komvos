// Turns a drawing into the netlist the solver reads.
import { type Drawing, type Kind, type Part, type Point, ends, isMosfet, key, pins } from "./drawing";
import { hasModel } from "./value";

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
  for (const p of d.parts.flatMap(pins)) {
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

/** How the model lines of each kind are called, and their type in SPICE. */
const MODEL_NAMES: Partial<Record<Kind, readonly [name: string, type: string]>> =
  { D: ["DIODE", "D"], Q: ["NPN", "NPN"], M: ["NMOS", "NMOS"], P: ["PMOS", "PMOS"], X: ["AMP", "OPAMP"] };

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
  const lines = d.parts.filter((p) => p.kind !== "G").map((part) => {
    const nodes = pins(part).map((p) => nets.at.get(key(p)));
    if (isMosfet(part.kind)) nodes.push(nodes[2]); // the body, which is joined to the source
    return [part.name, ...nodes, hasModel(part.kind) ? model(part) : part.value].join(" ");
  });
  for (const [text, name] of models) lines.push(`.model ${name} ${text}`);
  return [...lines, ...extra, ".end", ""].join("\n");
}
