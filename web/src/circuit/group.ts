// Several parts and wires handled as one: moving, turning, removing, copying and pasting.
import { type Drawing, type Part, type Point, type Wire, EMPTY, ends, key, normalise, pins, same } from "./drawing";
import { insertIntoWires, isFree, nextName, openEnds, trimStubs } from "./edit";
import { BadFile, parseFile, serialise } from "./file";
import { addModel, modelOf, readPlaced, writePlaced } from "./imported";
import { findNets } from "./netlist";
import { route } from "./route";
import { tidyInstruments } from "../live/instruments";

export interface Group {
  /** Names of its parts. */
  readonly parts: readonly string[];
  /** Where its wires lie. Edits renumber wires, so numbers would not last. */
  readonly wires: readonly Wire[];
  /** What it turns around. Kept while it moves, so that four quarter turns end where they began. */
  readonly pivot?: Point;
}

/** Whether two wires share a stretch, and not only a point. */
function overlap(a: Wire, b: Wire): boolean {
  const flat = a[1] === a[3], shared = (p: number, q: number, r: number, s: number) => Math.min(Math.max(p, q), Math.max(r, s)) > Math.max(Math.min(p, q), Math.min(r, s));
  if (flat !== (b[1] === b[3])) return false;
  return flat ? a[1] === b[1] && shared(a[0], a[2], b[0], b[2]) : a[0] === b[0] && shared(a[1], a[3], b[1], b[3]);
}

/** Numbers of the group's wires in a drawing. */
export const wiresOf = (d: Drawing, group: Group): number[] =>
  d.wires.flatMap((w, i) => (group.wires.some((g) => overlap(w, g)) ? [i] : []));

/** A group of these parts and wires, and of the wires between them. */
export function groupOf(d: Drawing, parts: readonly string[], wires: readonly number[] = []): Group {
  const inside = new Set(parts), chosen = new Set(wires);
  const own = new Set<string>(), others = new Set<string>();
  for (const part of d.parts) for (const p of pins(part)) (inside.has(part.name) ? own : others).add(key(p));
  const at = new Map<string, number[]>();
  d.wires.forEach((w, i) => { for (const p of ends(w)) at.set(key(p), [...(at.get(key(p)) ?? []), i]); });
  const seen = new Set<number>();
  d.wires.forEach((_, start) => {
    if (seen.has(start)) return;
    // Everything that hangs together without passing a pin.
    const piece = [start], met = new Set<string>();
    seen.add(start);
    for (const i of piece)
      for (const k of ends(d.wires[i]!).map(key)) {
        met.add(k);
        if (own.has(k) || others.has(k)) continue;
        for (const next of at.get(k)!) if (!seen.has(next)) { seen.add(next); piece.push(next); }
      }
    if ([...met].some((k) => own.has(k)) && ![...met].some((k) => others.has(k))) for (const i of piece) chosen.add(i);
  });
  // On a net that leads elsewhere too, the stretches with something chosen at both ends.
  const held = new Set([...own, ...[...chosen].flatMap((i) => ends(d.wires[i]!).map(key))]);
  d.wires.forEach((w, i) => { if (ends(w).every((p) => held.has(key(p)))) chosen.add(i); });
  return { parts: d.parts.filter((p) => inside.has(p.name)).map((p) => p.name), wires: d.wires.filter((_, i) => chosen.has(i)) };
}

/** The group with a part or some wires added, or without them if it has them all. */
export function toggled(d: Drawing, group: Group, what: { part: string } | { wires: readonly number[] }): Group {
  const now = wiresOf(d, group);
  if ("part" in what) {
    if (!group.parts.includes(what.part)) return groupOf(d, [...group.parts, what.part], now);
    // The wires that led to it from the others stay behind too.
    const part = d.parts.find((p) => p.name === what.part)!, at = new Set(pins(part).map(key));
    return groupOf(d, group.parts.filter((name) => name !== what.part), now.filter((i) => !ends(d.wires[i]!).some((p) => at.has(key(p)))));
  }
  return groupOf(d, group.parts, what.wires.every((i) => now.includes(i)) ? now.filter((i) => !what.wires.includes(i)) : [...now, ...what.wires]);
}

/** Everything whose middle, or for a wire both ends, lies between two corners. */
export function groupWithin(d: Drawing, [x1, y1]: Point, [x2, y2]: Point): Group {
  const within = ([x, y]: Point) => x >= Math.min(x1, x2) && x <= Math.max(x1, x2) && y >= Math.min(y1, y2) && y <= Math.max(y1, y2);
  return groupOf(d, d.parts.filter((p) => within([p.x, p.y])).map((p) => p.name), d.wires.flatMap((w, i) => (ends(w).every(within) ? [i] : [])));
}

const membersOf = (d: Drawing, group: Group): Part[] => d.parts.filter((p) => group.parts.includes(p.name));

/** Its corners, from pins and wire ends. */
export function spanOf(parts: readonly Part[], wires: readonly Wire[]): { from: Point; to: Point } {
  const all = [...parts.flatMap((p): Point[] => [[p.x, p.y], ...pins(p)]), ...wires.flatMap(ends)];
  const [xs, ys] = [all.map((p) => p[0]), all.map((p) => p[1])];
  return { from: [Math.min(...xs), Math.min(...ys)], to: [Math.max(...xs), Math.max(...ys)] };
}

function pivotOf(d: Drawing, group: Group): Point {
  if (group.pivot) return group.pivot;
  const { from, to } = spanOf(membersOf(d, group), group.wires), x = (from[0] + to[0]) / 2, y = (from[1] + to[1]) / 2;
  // Turning around it must lead from grid point to grid point.
  return Number.isInteger(x + y) ? [x, y] : [Math.floor(x), Math.floor(y)];
}

const shifted = ([x1, y1, x2, y2]: Wire, to: (p: Point) => Point): Wire => [...to([x1, y1]), ...to([x2, y2])];

/** The group in its new place. Whatever was connected stays connected. Undefined if a part would land on another. */
function carry(d: Drawing, group: Group, to: (p: Point) => Point, turns: 0 | 1): { drawing: Drawing; group: Group } | undefined {
  const inside = new Set(group.parts), chosen = new Set(wiresOf(d, group)), nets = findNets(d).at;
  const parts = d.parts.map((p): Part => {
    if (!inside.has(p.name)) return p;
    const [x, y] = to([p.x, p.y]);
    return { ...p, x, y, rot: p.kind === "G" ? p.rot : (p.rot + turns) % 4 };
  });
  const moved = parts.filter((p) => inside.has(p.name)), rest = { ...d, parts: parts.filter((p) => !inside.has(p.name)) };
  if (!moved.every((p) => isFree(rest, p))) return undefined;

  const moving = new Map<string, Point>();
  for (const p of [...membersOf(d, group).flatMap(pins), ...d.wires.filter((_, i) => chosen.has(i)).flatMap(ends)])
    if (!same(p, to(p))) moving.set(key(p), p);
  const fixedPins = new Set(rest.parts.flatMap(pins).map(key));
  const left = d.wires.filter((_, i) => !chosen.has(i)), meeting = new Map<string, number>();
  for (const p of left.flatMap(ends)) if (moving.has(key(p))) meeting.set(key(p), (meeting.get(key(p)) ?? 0) + 1);

  // One wire that led to the group follows it. Where several meet, or another part is, they stay and get one new wire.
  const stubs = [...moving].filter(([k]) => fixedPins.has(k) || (meeting.get(k) ?? 0) > 1).map(([, p]) => p), stays = new Set(stubs.map(key));
  const follows = (p: Point) => moving.has(key(p)) && !stays.has(key(p));
  const stretched = left.filter((w) => ends(w).some(follows));
  let work: Drawing = { ...d, parts, wires: [...left.filter((w) => !ends(w).some(follows)), ...d.wires.filter((_, i) => chosen.has(i)).map((w) => shifted(w, to))] };
  // Each new route avoids the ones before it, and the ends of the ones to come.
  const reserved = [...stretched.flatMap(ends).filter((p) => !follows(p)), ...stubs];
  const join = (from: Point, at: Point, flat: boolean) => { work = { ...work, wires: [...work.wires, ...route(work, from, at, flat, reserved)] }; };
  for (const w of stretched) {
    const [a, b] = follows(ends(w)[0]) ? [ends(w)[1], ends(w)[0]] : ends(w);
    join(follows(a) ? to(a) : a, to(b), a[1] === b[1]);
  }
  for (const p of stubs) join(p, to(p), p[0] !== to(p)[0]);
  let { wires } = work;
  for (const part of moved) {
    const before = pins(d.parts.find((p) => p.name === part.name)!).map((p) => nets.get(key(p)));
    wires = insertIntoWires(wires, part, (a, b) => before[a] === before[b] || part.kind === "U" || part.kind === "O");
  }
  const open = new Set(openEnds(d).flatMap((p) => [key(p), key(to(p))]));
  return { drawing: trimStubs(normalise({ ...work, wires }), open), group: { parts: group.parts, wires: group.wires.map((w) => shifted(w, to)), pivot: to(pivotOf(d, group)) } };
}

export const moveGroup = (d: Drawing, group: Group, [dx, dy]: Point) => carry(d, group, ([x, y]) => [x + dx, y + dy], 0);

/** A quarter turn clockwise. */
export function turnGroup(d: Drawing, group: Group) {
  const [px, py] = pivotOf(d, group);
  return carry(d, { ...group, pivot: [px, py] }, ([x, y]) => [px - (y - py), py + (x - px)], 1);
}

export function removeGroup(d: Drawing, group: Group): Drawing {
  const gone = new Set(wiresOf(d, group)), parts = d.parts.filter((p) => !group.parts.includes(p.name));
  return normalise({ ...d, parts, wires: d.wires.filter((_, i) => !gone.has(i)), ...(d.instruments && { instruments: tidyInstruments(d.instruments, parts) }) });
}

// ---- Copy and paste. A copy is a small circuit file, so it can go to another tab, or into a mail.

export const copyGroup = (d: Drawing, group: Group): string => {
  const chosen = new Set(wiresOf(d, group));
  return serialise({ ...EMPTY, title: "", ...(d.models && { models: d.models }), parts: membersOf(d, group), wires: d.wires.filter((_, i) => chosen.has(i)) });
};

/** The points that a wire passes. */
function along([x1, y1, x2, y2]: Wire): Point[] {
  const [dx, dy] = [Math.sign(x2 - x1), Math.sign(y2 - y1)];
  return Array.from({ length: Math.abs(x2 - x1) + Math.abs(y2 - y1) + 1 }, (_, i) => [x1 + i * dx, y1 + i * dy] as const);
}

/** The points under a part, roughly. */
function under(part: Part): Point[] {
  const { from: [x1, y1], to: [x2, y2] } = spanOf([part], []), out: Point[] = [];
  for (let x = x1; x <= x2; ++x) for (let y = y1; y <= y2; ++y) out.push([x, y]);
  return out;
}

/** How far to look for a free place, in grid steps. */
const FAR = 40;

/** The free place nearest to a wanted one: nothing there touches the copy, so it is as separate as it looks. */
function freePlace(d: Drawing, parts: readonly Part[], wires: readonly Wire[], [wx, wy]: Point): Point {
  const contacts = new Set([...d.parts.flatMap(pins), ...d.wires.flatMap(ends)].map(key)), lines = new Set(d.wires.flatMap(along).map(key));
  const covered = new Set(d.parts.flatMap(under).map(key));
  const mine = [...parts.flatMap(pins), ...wires.flatMap(ends)], passes = wires.flatMap(along), bodies = parts.flatMap(under);
  const clear = (dx: number, dy: number) => {
    const at = ([x, y]: Point) => key([x + dx, y + dy]);
    return !mine.some((p) => lines.has(at(p)) || contacts.has(at(p))) && !passes.some((p) => contacts.has(at(p)) || covered.has(at(p))) && !bodies.some((p) => covered.has(at(p)) || lines.has(at(p)));
  };
  for (let r = 0; r <= FAR; ++r)
    for (let i = -r; i <= r; ++i)
      // Below and to the right first, where people look for a copy.
      for (const [dx, dy] of [[i, r], [r, i], [i, -r], [-r, i]] as const) if (clear(wx + dx, wy + dy)) return [wx + dx, wy + dy];
  const rightmost = spanOf(d.parts, d.wires).to[0], { from } = spanOf(parts, wires);
  return [rightmost + 3 - from[0], wy];
}

export interface Pasted { readonly drawing: Drawing; readonly group: Group; /** Some of its labels join it to what was there. */ readonly joined: boolean }

/** Adds a copy, with new names for its parts, at the free place nearest to a point. at: where its middle should be.
 *  Without one it goes beside the original. Throws BadFile if the text is no circuit. */
export function pasteText(d: Drawing, text: string, at?: Point): Pasted {
  const copy = parseFile(text);
  if (copy.parts.length + copy.wires.length === 0) throw new BadFile("This copy is empty.");
  if (d.parts.length + copy.parts.length > 1000) throw new BadFile("The circuit would have too many parts.");
  const { from, to } = spanOf(copy.parts, copy.wires);
  const wanted: Point = at ? [Math.round(at[0] - (from[0] + to[0]) / 2), Math.round(at[1] - (from[1] + to[1]) / 2)] : [2, 2];
  const [dx, dy] = freePlace(d, copy.parts, copy.wires, wanted), wires = copy.wires.map((w) => shifted(w, ([x, y]) => [x + dx, y + dy]));
  let next = d;
  const names: string[] = [];
  for (const part of copy.parts) {
    const name = nextName(next, part.kind), model = modelOf(copy, part);
    names.push(name);
    let { value } = part;
    if (model) {
      const added = addModel(next, model);
      next = added.drawing;
      value = writePlaced({ ...readPlaced(value)!, model: added.name });
    }
    next = { ...next, parts: [...next.parts, { ...part, name, value, x: part.x + dx, y: part.y + dy }] };
  }
  const taken = new Set(d.parts.filter((p) => p.kind === "N").map((p) => p.value.toLowerCase()));
  return { drawing: normalise({ ...next, wires: [...next.wires, ...wires] }), group: { parts: names, wires },
    joined: copy.parts.some((p) => p.kind === "N" && taken.has(p.value.toLowerCase())) };
}
