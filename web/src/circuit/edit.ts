// Changes to a drawing. Each function returns a new drawing.
import { type Drawing, type Kind, type Part, type Point, type Wire, ends, key, letterOf, meetings, normalise, onWire, pins, same } from "./drawing";
import { route } from "./route";

/** The charge of new diodes and transistors is that of common small parts, such as
 *  the 1N4148, 2N3904 and 2N7000. */
export const DEFAULTS: Record<Kind, { value: string; rot: number }> = {
  R: { value: "1k", rot: 0 },
  C: { value: "1u", rot: 1 },
  L: { value: "1m", rot: 0 },
  V: { value: "5", rot: 1 }, // + at the top
  I: { value: "1m", rot: 3 }, // arrow pointing up
  D: { value: "IS=10f N=1 TT=10n CJO=4p", rot: 0 },
  Q: { value: "IS=10f BF=100 BR=1 TF=400p TR=250n CJE=4.5p CJC=3.6p", rot: 0 },
  M: { value: "VTO=2 KP=100m LAMBDA=0 CGS=50p CGD=5p", rot: 0 },
  P: { value: "VTO=-2 KP=100m LAMBDA=0 CGS=50p CGD=5p", rot: 0 },
  X: { value: "GAIN=1meg LOW=-15 HIGH=15", rot: 0 },
  G: { value: "", rot: 0 },
};

export function nextName(d: Drawing, kind: Kind): string {
  const used = new Set(d.parts.map((p) => p.name.toUpperCase()));
  const letter = letterOf(kind);
  let n = 1;
  while (used.has(`${letter}${n}`)) ++n;
  return `${letter}${n}`;
}

/** Two parts on the same spot would hide each other. */
export function isFree(d: Drawing, part: Part): boolean {
  return !d.parts.some((p) => p.name !== part.name && p.x === part.x && p.y === part.y && p.kind !== "G" && part.kind !== "G");
}

/** A part dropped onto a wire goes into it, instead of being shorted by it. */
function insertIntoWires(wires: readonly Wire[], part: Part): Wire[] {
  return wires.flatMap((w): Wire[] => {
    const [a, b] = pins(part).filter((p) => onWire(p, w));
    if (!a || !b) return [w];
    const [start, end] = ends(w);
    const distance = (p: Point) => Math.abs(p[0] - start[0]) + Math.abs(p[1] - start[1]);
    const [near, far] = distance(a) < distance(b) ? [a, b] : [b, a];
    return [[...start, ...near], [...far, ...end]];
  });
}

export function addPart(d: Drawing, part: Part): Drawing {
  return normalise({ ...d, parts: [...d.parts, part], wires: insertIntoWires(d.wires, part) });
}

export function setValue(d: Drawing, name: string, value: string): Drawing {
  return { ...d, parts: d.parts.map((p) => (p.name === name ? { ...p, value } : p)) };
}

export function removePart(d: Drawing, name: string): Drawing {
  return normalise({ ...d, parts: d.parts.filter((p) => p.name !== name) });
}

export function addWires(d: Drawing, wires: readonly Wire[]): Drawing {
  return normalise({ ...d, wires: [...d.wires, ...wires] });
}

/** Moves or turns a part. Whatever was connected to its pins stays connected. */
export function replacePart(d: Drawing, next: Part): Drawing {
  const old = d.parts.find((p) => p.name === next.name);
  if (!old) return d;
  const parts = d.parts.map((p) => (p === old ? next : p));
  const oldPins = pins(old), newPins = pins(next);
  const otherPins = new Set(d.parts.filter((p) => p !== old).flatMap(pins).map(key));

  // Where wire ends go. A pin that touches another part directly leaves its
  // wires behind with that part and gets a new wire of its own.
  const moves = new Map<string, Point>();
  const stubs: [Point, Point][] = [];
  oldPins.forEach((p, i) => {
    if (same(p, newPins[i]!)) return;
    if (otherPins.has(key(p))) stubs.push([p, newPins[i]!]);
    else moves.set(key(p), newPins[i]!);
  });
  const isMoved = (w: Wire) => ends(w).some((p) => moves.has(key(p)));

  let work: Drawing = { ...d, parts, wires: d.wires.filter((w) => !isMoved(w)) };
  // Each new route avoids the ones before it, and the ends of the ones to come.
  const reserved = [...d.wires.filter(isMoved).flatMap(ends).filter((p) => !moves.has(key(p))), ...stubs.map(([p]) => p)];
  const join = (from: Point, to: Point, horizontalFirst: boolean) => {
    work = { ...work, wires: [...work.wires, ...route(work, from, to, horizontalFirst, reserved)] };
  };
  for (const w of d.wires.filter(isMoved)) {
    let [from, to] = ends(w);
    if (moves.has(key(from))) [from, to] = [to, from]; // keep the fixed end first
    const horizontal = from[1] === to[1];
    join(moves.get(key(from)) ?? from, moves.get(key(to)) ?? to, horizontal);
  }
  for (const [from, to] of stubs) join(from, to, from[0] !== to[0]);
  return normalise({ ...work, wires: insertIntoWires(work.wires, next) });
}

/** The wire at an index together with its continuation round plain corners. */
export function wireRun(d: Drawing, index: number): number[] {
  const met = meetings(d);
  const run = new Set([index]);
  const queue = [index];
  while (queue.length > 0) {
    const w = d.wires[queue.pop()!];
    if (!w) return [];
    for (const p of ends(w)) {
      const at = met.get(key(p))!;
      if (at.pins > 0 || at.wires !== 2) continue;
      d.wires.forEach((other, i) => {
        if (!run.has(i) && ends(other).some((q) => same(p, q))) {
          run.add(i);
          queue.push(i);
        }
      });
    }
  }
  return [...run];
}

export function removeWires(d: Drawing, indexes: readonly number[]): Drawing {
  return normalise({ ...d, wires: d.wires.filter((_, i) => !indexes.includes(i)) });
}
