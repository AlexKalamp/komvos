// Saved circuits: the text in files and browser storage, and the short form in
// links. Files and links may come from anyone, so everything is checked.
import { type Analysis, DC, type Drawing, type Kind, KINDS, type Part, type Wire, letterOf, normalise } from "./drawing";
import { NO_SWEEP, type SweepSettings, sweepOf } from "./sweep";
import { parseValue, valueProblem } from "./value";

const LIMITS = { bytes: 1_000_000, parts: 1000, wires: 5000, coordinate: 1000, title: 80 };

export function serialise(d: Drawing): string {
  return JSON.stringify({
    format: "komvos",
    version: 1,
    title: d.title,
    parts: d.parts.map((p) => [p.kind, p.name, p.x, p.y, p.rot, p.value]),
    wires: d.wires,
    ...savedAnalysis(d.analysis),
    ...savedSweep(sweepOf(d.analysis)),
  });
}

/** Leaves out what is not set, which keeps links short. */
function savedAnalysis({ type, stop, start, from, to }: Analysis): { analysis?: string[] } {
  if (from !== "" || to !== "") return { analysis: [type, stop, start, from, to] };
  return type === "dc" && stop === "" && start === "zero" ? {} : { analysis: [type, stop, start] };
}

/** Only what differs from the defaults. Older versions of Komvos ignore it. */
function savedSweep(s: SweepSettings): { sweep?: Partial<SweepSettings> } {
  const changed = Object.entries(s).filter(([name, value]) => value !== NO_SWEEP[name as keyof SweepSettings]);
  return changed.length > 0 ? { sweep: Object.fromEntries(changed) } : {};
}

function readSweep(data: unknown): SweepSettings {
  need(typeof data === "object" && data !== null && !Array.isArray(data), "This circuit has bad sweep settings.");
  const out: Record<string, unknown> = { ...NO_SWEEP };
  for (const [name, value] of Object.entries(data)) {
    // What a later version may add is left out.
    if (!Object.hasOwn(NO_SWEEP, name)) continue;
    need(typeof value === typeof out[name], "This circuit has bad sweep settings.");
    if (typeof value === "string") need(value.length <= 200, "This circuit has bad sweep settings.");
    out[name] = value;
  }
  const sweep = out as unknown as SweepSettings;
  need(["one", "values", "tolerance"].includes(sweep.curves) && Number.isInteger(sweep.seed) && sweep.seed >= 0 && sweep.seed < 2 ** 32, "This circuit has bad sweep settings.");
  // Texts are not checked further: a wrong one is explained beside its box, and never reaches the solver.
  return sweep;
}

/** Explains why a stop time cannot be used. */
export function stopProblem(text: string): string | undefined {
  if (text === "") return undefined;
  const seconds = parseValue(text);
  if (seconds === undefined) return "Use a time such as 5m or 20u, or leave it empty.";
  return seconds > 0 ? undefined : "The time must be greater than zero.";
}

/** The ends of a sweep in hertz, lowest first. */
export function sweepEnds(from: string, to: string): [low: number, high: number] {
  const a = parseValue(from) ?? 1, b = parseValue(to) ?? 1e6;
  return [Math.min(a, b), Math.max(a, b)];
}

/** Explains why a sweep cannot run between these frequencies. */
export function sweepProblem(from: string, to: string): string | undefined {
  for (const text of [from, to]) {
    if (text === "") continue;
    const hertz = parseValue(text);
    if (hertz === undefined) return "Use a frequency such as 50, 1k or 10meg.";
    if (hertz <= 0) return "Frequencies must be greater than zero.";
  }
  const [low, high] = sweepEnds(from, to);
  return high > low ? undefined : "The two frequencies must differ.";
}

export class BadFile extends Error {}

function need(condition: boolean, message: string): asserts condition {
  if (!condition) throw new BadFile(message);
}

const isCoordinate = (n: unknown): n is number => Number.isInteger(n) && Math.abs(n as number) <= LIMITS.coordinate;

export function parseFile(text: string): Drawing {
  need(text.length <= LIMITS.bytes, "This file is too large.");
  let data: Record<string, unknown>;
  try {
    data = JSON.parse(text);
  } catch {
    throw new BadFile("This is not a Komvos circuit.");
  }
  need(typeof data === "object" && data !== null && data.format === "komvos", "This is not a Komvos circuit.");
  need(data.version === 1, "This circuit was made with a newer version of Komvos.");
  const { title, parts, wires } = data;
  need(Array.isArray(parts) && Array.isArray(wires), "This circuit is damaged.");
  need(parts.length <= LIMITS.parts && wires.length <= LIMITS.wires, "This circuit has too many parts.");

  const names = new Set<string>();
  const readParts = parts.map((row: unknown): Part => {
    need(Array.isArray(row) && row.length === 6, "This circuit is damaged.");
    const [kind, name, x, y, rot, value] = row as unknown[];
    need(KINDS.includes(kind as Kind), "This circuit has an unknown part.");
    need(typeof name === "string" && /^[A-Z][A-Za-z0-9_]{1,11}$/.test(name) && name.startsWith(letterOf(kind as Kind)), "A part has a bad name.");
    need(!names.has(name.toUpperCase()), `Two parts are called ${name}.`);
    names.add(name.toUpperCase());
    need(isCoordinate(x) && isCoordinate(y) && [0, 1, 2, 3].includes(rot as number), `${name} has a bad position.`);
    need(typeof value === "string", `${name} has no value.`);
    need(kind === "G" ? value === "" : !valueProblem(kind as Kind, value), `${name} has a bad value.`);
    return { kind: kind as Kind, name, x, y, rot: rot as number, value };
  });
  const readWires = wires.map((row: unknown): Wire => {
    need(Array.isArray(row) && row.length === 4 && row.every(isCoordinate), "A wire has a bad position.");
    const [x1, y1, x2, y2] = row as [number, number, number, number];
    need(x1 === x2 || y1 === y2, "A wire is not straight.");
    return [x1, y1, x2, y2];
  });
  let analysis = DC;
  if (data.analysis !== undefined) {
    const row = data.analysis;
    need(Array.isArray(row) && (row.length === 3 || row.length === 5), "This circuit is damaged.");
    const [type, stop, start, from = "", to = ""] = row as unknown[];
    need((type === "dc" || type === "transient" || type === "ac") && (start === "zero" || start === "steady") &&
      typeof stop === "string" && !stopProblem(stop), "This circuit has bad time settings.");
    need(typeof from === "string" && typeof to === "string" && !sweepProblem(from, to), "This circuit has bad frequency settings.");
    analysis = { type, stop, start, from, to } satisfies Analysis;
  }
  if (data.sweep !== undefined) analysis = { ...analysis, sweep: readSweep(data.sweep) };
  return normalise({
    analysis,
    title: typeof title === "string" ? title.slice(0, LIMITS.title) : "",
    parts: readParts,
    wires: readWires,
  });
}

/** Compressed and written with characters that are safe in a link. */
export async function toLink(d: Drawing): Promise<string> {
  const packed = new Blob([serialise(d)]).stream().pipeThrough(new CompressionStream("deflate-raw"));
  const bytes = new Uint8Array(await new Response(packed).arrayBuffer());
  let binary = "";
  for (const b of bytes) binary += String.fromCharCode(b);
  return btoa(binary).replaceAll("+", "-").replaceAll("/", "_").replaceAll("=", "");
}

export async function fromLink(code: string): Promise<Drawing> {
  const chunks: Uint8Array[] = [];
  try {
    const binary = atob(code.replaceAll("-", "+").replaceAll("_", "/"));
    const bytes = Uint8Array.from(binary, (c) => c.charCodeAt(0));
    const reader = new Blob([bytes]).stream().pipeThrough(new DecompressionStream("deflate-raw")).getReader();
    // Stop early: a tiny link can unpack into something enormous.
    for (let size = 0; ; ) {
      const { done, value } = await reader.read();
      if (done) break;
      size += value.length;
      if (size > LIMITS.bytes) {
        void reader.cancel();
        throw new Error("too large");
      }
      chunks.push(value);
    }
  } catch {
    throw new BadFile("This link is damaged or incomplete. Ask for it again.");
  }
  return parseFile(await new Blob(chunks as BlobPart[]).text());
}
