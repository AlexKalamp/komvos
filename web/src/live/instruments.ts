// The instruments on a drawing: probes that clip on, and settings of the oscilloscope. Wired instruments are parts,
// and need nothing here but the settings.
import { mainPin, twin } from "../circuit/imported";
import { CHIPS, isChip } from "../circuit/chips";
import { type Drawing, type Kind, type Part, type Point, key, pins } from "../circuit/drawing";
import type { Nets } from "../circuit/netlist";
import { parseValue } from "../circuit/value";

/** A clip holds on to a pin, so that it moves with the part. */
export interface Clip { readonly part: string; /** Number of the pin, as in pins(). */ readonly pin: number }

export const CHANNELS = 4;

export interface Instruments {
  /** One place per channel. Undefined: the site chooses. */
  readonly probes?: readonly (Clip | undefined)[];
  /** The two ends of the clip-on voltmeter. */
  readonly red?: Clip;
  readonly black?: Clip;
  /** The part whose current the clip-on ammeter measures. */
  readonly clamp?: string;
  /** Seconds per square, as typed. Empty lets the site choose, here and below. */
  readonly seconds: string;
  /** Volts per square, for each channel. */
  readonly volts: readonly string[];
  readonly trigger: "off" | "rising" | "falling";
  /** The channel that it watches, from 0. */
  readonly source: number;
  /** Volts, or empty for half way up the wave. */
  readonly level: string;
}

export const NO_INSTRUMENTS: Instruments = { seconds: "", volts: ["", "", "", ""], trigger: "off", source: 0, level: "" };
export const instrumentsOf = (d: Drawing): Instruments => d.instruments ?? NO_INSTRUMENTS;

/** What can be clipped on: a probe by its channel, an end of the voltmeter, or the ammeter. */
export type ClipName = "probe-0" | "probe-1" | "probe-2" | "probe-3" | "red" | "black" | "clamp";
export const isClip = (name: string): name is ClipName => /^(probe-[0-3]|red|black|clamp)$/.test(name);
export const isInstrument = (kind: Kind): boolean => kind === "O" || kind === "U" || kind === "A";

/** Without the clips of parts that are gone. */
export function tidyInstruments(all: Instruments, parts: readonly Part[]): Instruments {
  const good = (clip: Clip | undefined) => (parts.some((p) => p.name === clip?.part && pins(p)[clip.pin]) ? clip : undefined);
  const { probes, red, black, clamp, ...settings } = all;
  const [r, b] = [good(red), good(black)];
  return { ...settings, ...(probes && { probes: probes.map(good) }), ...(r && { red: r }), ...(b && { black: b }),
    ...(clamp !== undefined && parts.some((p) => p.name === clamp) && { clamp }) };
}

export function clipAt(d: Drawing, clip: Clip | undefined): Point | undefined {
  const part = clip && d.parts.find((p) => p.name === clip.part);
  return part && pins(part)[clip.pin];
}

export const netOf = (d: Drawing, nets: Nets, clip: Clip | undefined): string | undefined => {
  const at = clipAt(d, clip);
  return at && nets.at.get(key(at));
};

/** Clips, or takes off if there is no place. */
export function setClip(d: Drawing, name: ClipName, place: Clip | undefined, nets: Nets): Drawing {
  const now = instrumentsOf(d);
  const { [name as "red"]: _, ...rest } = now;
  if (name === "red" || name === "black") return { ...d, instruments: { ...rest, ...(place && { [name]: place }) } };
  if (name === "clamp") return { ...d, instruments: { ...rest, ...(place && { clamp: place.part }) } };
  const channel = Number(name.slice(-1));
  return { ...d, instruments: { ...now, probes: probesOf(d, nets).map((clip, i) => (i === channel ? place : clip)) } };
}

/** The probes, chosen for a reader who has not placed any: where the signal comes from and what comes out. */
export function probesOf(d: Drawing, nets: Nets): readonly (Clip | undefined)[] {
  const chosen = instrumentsOf(d).probes;
  if (chosen) return chosen;
  const none = Array.from({ length: CHANNELS }, () => undefined);
  if (d.parts.some((p) => p.kind === "O")) return none;
  const seen = new Set<string | undefined>(["0", undefined]), out: Clip[] = [];
  const offer = (part: Part | undefined, ...order: number[]) => {
    if (!part) return;
    const points = pins(part), pin = order.find((i) => points[i] && !seen.has(nets.at.get(key(points[i]!))));
    if (pin === undefined) return;
    seen.add(nets.at.get(key(points[pin]!)));
    out.push({ part: part.name, pin });
  };
  const last = (...kinds: Kind[]) => d.parts.findLast((p) => kinds.includes(p.kind));
  // A source that changes says more than a supply.
  offer(d.parts.find((p) => p.kind === "V" && /^(SIN|PULSE)/.test(p.value)) ?? d.parts.find((p) => p.kind === "V" || p.kind === "I"), 0, 1);
  offer(last("X"), 2);
  const amp = d.parts.findLast((p) => /^\S+ OPAMP/.test(p.kind === "SUB" ? p.value : ""));
  offer(amp, amp ? mainPin(amp)! : 0);
  const chip = d.parts.findLast((p) => isChip(p.kind));
  if (chip && isChip(chip.kind)) CHIPS[chip.kind].pins.forEach((p, i) => p.logic === "out" && p.name !== "nq" && offer(chip, i));
  if (out.length < 2) offer(last("Q", "B", "M", "P"), 0, 2);
  if (out.length < 2) offer(d.parts.findLast((p) => ["Q", "B", "M", "P"].includes(twin(p)?.kind ?? "")), 0, 2);
  if (out.length < 2) offer(last("C"), 0, 1);
  if (out.length < 2) offer(last("R", "K", "L", "D", "Z", "E"), 0, 1, 2);
  return [...out, ...none].slice(0, CHANNELS);
}

/** The pin nearest to a point, among those of one net or of one part. */
export function nearestPin(d: Drawing, wanted: (part: Part, pin: Point) => boolean, [x, y]: Point): Clip | undefined {
  let best: Clip | undefined, least = Infinity;
  for (const part of d.parts)
    pins(part).forEach((p, pin) => {
      const distance = Math.abs(p[0] - x) + Math.abs(p[1] - y);
      if (distance >= least || !wanted(part, p)) return;
      [best, least] = [{ part: part.name, pin }, distance];
    });
  return best;
}

/** Explains why a scale cannot be used. */
export function scaleProblem(text: string): string | undefined {
  if (text === "") return undefined;
  const value = parseValue(text);
  return value === undefined || !(value > 0) || !Number.isFinite(1 / value) ? "Use a size above zero, such as 2m or 500u." : undefined;
}
