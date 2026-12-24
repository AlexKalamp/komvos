// Finds a path for a wire between two points on the grid.
import { type Drawing, type Point, type Wire, ends, key, onWire, pins, same } from "./drawing";
import { findNets } from "./netlist";

function straight(from: Point, to: Point): Wire[] {
  return same(from, to) ? [] : [[...from, ...to]];
}

/** Largest area searched, in grid points, to keep dragging smooth. */
const MAX_AREA = 40_000;
/** Room allowed around the two ends for going round things. */
const MARGIN = 6;
const COST = { step: 1, corner: 6, body: 4 };

/**
 * Joins two points with horizontal and vertical wires, without touching any
 * other pin or wire end on the way, since that would connect to it. Crossing a
 * wire is fine, but turning on one is not. The starting point's own net is no
 * obstacle, since it is connected to that already. If no such path exists, returns a
 * direct one: the connection it makes is then visible as a dot. Reserved points
 * are also avoided, such as the ends of wires still to be drawn.
 */
export function route(
  d: Drawing, from: Point, to: Point, horizontalFirst: boolean, reserved: readonly Point[] = [],
): Wire[] {
  if (same(from, to)) return [];
  const nets = findNets(d).at;
  const own = nets.get(key(from));
  const isOther = (p: Point) => own === undefined || nets.get(key(p)) !== own;
  const contacts = [...[...d.parts.flatMap(pins), ...d.wires.flatMap(ends)].filter(isOther), ...reserved]
    .filter((p) => !same(p, from) && !same(p, to));
  const others = d.wires.filter((w) => isOther([w[0], w[1]]));

  const corners: Point[] = [[to[0], from[1]], [from[0], to[1]]];
  if (!horizontalFirst) corners.reverse();
  const direct = corners.map((corner) => ({ corner, path: [...straight(from, corner), ...straight(corner, to)] }));
  const clear = direct.find(({ corner, path }) =>
    !contacts.some((p) => path.some((w) => onWire(p, w))) &&
    (same(corner, from) || same(corner, to) || !others.some((w) => onWire(corner, w))));
  return clear?.path ?? search(d, contacts, others, from, to, horizontalFirst) ?? direct[0]!.path;
}

function search(
  d: Drawing, contacts: readonly Point[], others: readonly Wire[], from: Point, to: Point, horizontalFirst: boolean,
): Wire[] | undefined {
  const left = Math.min(from[0], to[0]) - MARGIN, top = Math.min(from[1], to[1]) - MARGIN;
  const width = Math.abs(from[0] - to[0]) + 2 * MARGIN + 1, height = Math.abs(from[1] - to[1]) + 2 * MARGIN + 1;
  if (width * height > MAX_AREA) return undefined;

  const blocked = new Set(contacts.map(key));
  const bodies = new Set(d.parts.flatMap((p) => {
    const [a, b] = pins(p);
    if (!a || !b) return [];
    return [1, 2, 3].map((i) => key([a[0] + (i * (b[0] - a[0])) / 4, a[1] + (i * (b[1] - a[1])) / 4]));
  }));

  // Dijkstra's algorithm. A state is a point plus the direction of travel, so
  // that corners can cost extra. Costs are small whole numbers, so waiting
  // states are kept in one list per cost.
  const steps: Point[] = [[1, 0], [0, 1], [-1, 0], [0, -1]];
  const index = ([x, y]: Point, direction: number) => ((y - top) * width + (x - left)) * 4 + direction;
  const best = new Map<number, number>(), previous = new Map<number, number>();
  const waiting: number[][] = [];
  const offer = (state: number, cost: number, origin?: number) => {
    if (cost >= (best.get(state) ?? Infinity)) return;
    best.set(state, cost);
    if (origin !== undefined) previous.set(state, origin);
    (waiting[cost] ??= []).push(state);
  };
  const point = (state: number): Point => {
    const cell = state >> 2;
    return [left + (cell % width), top + Math.floor(cell / width)];
  };
  for (const direction of [0, 1, 2, 3]) offer(index(from, direction), (direction % 2 === 0) === horizontalFirst ? 0 : 1);

  for (let cost = 0; cost < waiting.length; ++cost) {
    for (const state of waiting[cost] ?? []) {
      if (best.get(state) !== cost) continue;
      const here = point(state), direction = state & 3;
      if (same(here, to)) {
        // Keep only the corners: an end in the middle of a crossing would connect.
        const points = [here];
        for (let s = state, before = previous.get(s); before !== undefined; s = before, before = previous.get(s))
          if ((before & 3) !== (s & 3) || same(point(before), from)) points.unshift(point(before));
        return points.slice(1).flatMap((p, i) => straight(points[i]!, p));
      }
      if (!same(here, from) && !others.some((w) => onWire(here, w)))
        for (const turn of [1, 3]) offer(index(here, (direction + turn) % 4), cost + COST.corner, state);
      const next: Point = [here[0] + steps[direction]![0], here[1] + steps[direction]![1]];
      if (next[0] < left || next[0] >= left + width || next[1] < top || next[1] >= top + height) continue;
      if (blocked.has(key(next))) continue;
      offer(index(next, direction), cost + COST.step + (bodies.has(key(next)) ? COST.body : 0), state);
    }
  }
  return undefined;
}
