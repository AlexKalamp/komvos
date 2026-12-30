// Changes to a drawing. Each function returns a new drawing.
import { CHIP_KINDS } from "./chips";
import { type Drawing, type Kind, type Part, type Point, type Wire, ends, key, letterOf, meetings, normalise, onWire, pins, same } from "./drawing";
import { tidyInstruments } from "../live/instruments";
import { findNets } from "./netlist";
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
  Z: { value: "BV=5.1 IBV=5m IS=10f N=1 RS=5 CJO=100p", rot: 3 }, // cathode at the top
  E: { value: "IS=1e-18 N=1.8 RS=4 TT=20n CJO=30p", rot: 1 }, // anode at the top
  B: { value: "IS=10f BF=100 BR=1 TF=600p TR=250n CJE=8p CJC=4.5p", rot: 0 },
  S: { value: "OPEN", rot: 0 },
  K: { value: "R=10k POS=50", rot: 1 },
  T: { value: "RATIO=10 L=1 K=0.99 RS=10", rot: 0 },
  O: { value: "", rot: 0 },
  U: { value: "", rot: 1 }, // red lead at the top
  A: { value: "", rot: 0 },
  G: { value: "", rot: 0 },
  N: { value: "NET1", rot: 3 }, // standing on its wire
  SUB: { value: "", rot: 0 }, // depends on the model
  // About a 74HC chip at 5 V, and a common 555.
  ...Object.fromEntries(CHIP_KINDS.map((kind) => [kind, { value: "VDD=5 ROUT=50 TD=10n", rot: 0 }])) as Record<(typeof CHIP_KINDS)[number], { value: string; rot: number }>,
  TIMER: { value: "ROUT=10 TD=100n", rot: 0 },
};

export function nextName(d: Drawing, kind: Kind): string {
  const used = new Set(d.parts.map((p) => p.name.toUpperCase()));
  const letter = letterOf(kind);
  let n = 1;
  while (used.has(`${letter}${n}`)) ++n;
  return `${letter}${n}`;
}

/** A name that no label has yet: a new label must not join anything by accident. */
export function nextNet(d: Drawing): string {
  const used = new Set(d.parts.filter((p) => p.kind === "N").map((p) => p.value.toUpperCase()));
  let n = 1;
  while (used.has(`NET${n}`)) ++n;
  return `NET${n}`;
}

/** Two parts on the same spot would hide each other. */
export function isFree(d: Drawing, part: Part): boolean {
  return !d.parts.some((p) => p.name !== part.name && p.x === part.x && p.y === part.y && p.kind !== "G" && part.kind !== "G");
}

/** A part dropped onto a wire goes into it, instead of being shorted by it.
 *  joined: whether two pins, by index, are meant to be joined. */
export function insertIntoWires(wires: readonly Wire[], part: Part, joined = (_a: number, _b: number) => false): Wire[] {
  return wires.flatMap((w): Wire[] => {
    const [a, b] = pins(part).filter((p) => onWire(p, w));
    if (!a || !b || joined(...[a, b].map((p) => pins(part).findIndex((q) => same(p, q))) as [number, number])) return [w];
    const [start, end] = ends(w);
    const distance = (p: Point) => Math.abs(p[0] - start[0]) + Math.abs(p[1] - start[1]);
    const [near, far] = distance(a) < distance(b) ? [a, b] : [b, a];
    return [[...start, ...near], [...far, ...end]];
  });
}

export function addPart(d: Drawing, part: Part): Drawing {
  // Except a voltmeter or oscilloscope: they go beside things, and would break the circuit.
  return normalise({ ...d, parts: [...d.parts, part], wires: insertIntoWires(d.wires, part, () => part.kind === "U" || part.kind === "O") });
}

export function setValue(d: Drawing, name: string, value: string): Drawing {
  return { ...d, parts: d.parts.map((p) => (p.name === name ? { ...p, value } : p)) };
}

export function removePart(d: Drawing, name: string): Drawing {
  const parts = d.parts.filter((p) => p.name !== name);
  return normalise({ ...d, parts, ...(d.instruments && { instruments: tidyInstruments(d.instruments, parts) }) });
}

export function addWires(d: Drawing, wires: readonly Wire[]): Drawing {
  return normalise({ ...d, wires: [...d.wires, ...wires] });
}

/** Takes away stubs that a move has left: wires that now end nowhere, and did not before. Nothing is connected through them.
 *  open: the points where wires may end. */
export function trimStubs(d: Drawing, open: ReadonlySet<string>): Drawing {
  for (let now = d; ; ) {
    const met = meetings(now), stub = (p: Point) => met.get(key(p))!.wires === 1 && met.get(key(p))!.pins === 0 && !open.has(key(p));
    const wires = now.wires.filter((w) => !ends(w).some(stub));
    if (wires.length === now.wires.length) return now;
    now = normalise({ ...now, wires });
  }
}
/** Where wires end with nothing there. */
export const openEnds = (d: Drawing): Point[] => [...meetings(d)].filter(([, met]) => met.wires === 1 && met.pins === 0).map(([k]) => k.split(",").map(Number) as unknown as Point);

/** Moves or turns a part. Whatever was connected to its pins stays connected. */
export function replacePart(d: Drawing, next: Part): Drawing {
  const old = d.parts.find((p) => p.name === next.name);
  if (!old) return d;
  const parts = d.parts.map((p) => (p === old ? next : p));
  const nets = findNets(d).at;
  const oldPins = pins(old), newPins = pins(next);
  const otherPins = new Set(d.parts.filter((p) => p !== old).flatMap(pins).map(key));

  // Where wire ends go. A pin that touches another part directly leaves its
  // wires behind with that part and gets a new wire of its own.
  const moves = new Map<string, Point>();
  const stubs: [Point, Point][] = [];
  // A label in the middle of a wire leaves the wire where it is, and may slide along it.
  const passing = next.kind === "N" && d.wires.flatMap(ends).filter((p) => same(p, oldPins[0]!)).length > 1;
  const stays = passing && d.wires.some((w) => onWire(newPins[0]!, w) && nets.get(key(ends(w)[0])) === nets.get(key(oldPins[0]!)));
  oldPins.forEach((p, i) => {
    if (same(p, newPins[i]!) || stays) return;
    if (passing || otherPins.has(key(p))) stubs.push([p, newPins[i]!]);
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
  const before = oldPins.map((p) => nets.get(key(p)));
  return trimStubs(normalise({ ...work, wires: insertIntoWires(work.wires, next, (a, b) => before[a] === before[b] || next.kind === "U" || next.kind === "O") }), new Set(openEnds(d).map(key)));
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
