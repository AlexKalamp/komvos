// Saved circuits: the text in files and browser storage, and the short form in
// links. Files and links may come from anyone, so everything is checked.
import { type Analysis, DC, type Drawing, type Kind, KINDS, type Part, type Wire, letterOf, normalise } from "./drawing";
import { CHANNELS, type Clip, type Instruments, NO_INSTRUMENTS, scaleProblem, tidyInstruments } from "../live/instruments";
import { MOST_MODELS, type Model, fits, modelOf, modelsInUse, readModel, writeModel } from "./imported";
import { NO_SPECTRUM, type SpectrumSettings, spectrumOf } from "./spectrum";
import { NO_SWEEP, type SweepSettings, sweepOf } from "./sweep";
import { parseValue, valueProblem } from "./value";

const LIMITS = { bytes: 1_000_000, parts: 1000, wires: 5000, coordinate: 1000, title: 80 };

export function serialise(d: Drawing): string {
  const models = modelsInUse(d);
  return JSON.stringify({
    format: "komvos",
    version: 1,
    title: d.title,
    parts: d.parts.map((p) => [p.kind, p.name, p.x, p.y, p.rot, p.value]),
    wires: d.wires,
    ...savedAnalysis(d.analysis),
    ...savedSweep(sweepOf(d.analysis)),
    ...savedSpectrum(spectrumOf(d.analysis)),
    ...savedInstruments(d.instruments),
    ...(models.length > 0 && { models: models.map(writeModel) }),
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

function savedSpectrum(s: SpectrumSettings): { spectrum?: Partial<SpectrumSettings> } {
  const changed = Object.entries(s).filter(([name, value]) => value !== NO_SPECTRUM[name as keyof SpectrumSettings]);
  return changed.length > 0 ? { spectrum: Object.fromEntries(changed) } : {};
}

function readSpectrum(data: unknown): SpectrumSettings {
  const bad = "This circuit has bad spectrum settings.";
  need(typeof data === "object" && data !== null && !Array.isArray(data), bad);
  const { on, frequency, decibels } = { ...NO_SPECTRUM, ...data } as Record<string, unknown>;
  // As for a sweep, a wrong frequency is explained beside its box.
  need(typeof on === "boolean" && typeof decibels === "boolean" && typeof frequency === "string" && frequency.length <= 200, bad);
  return { on, frequency, decibels };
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

/** Only what differs from the defaults. A clip is written as [part, pin]. */
function savedInstruments(all: Instruments | undefined): { instruments?: Record<string, unknown> } {
  const short = (value: unknown) => typeof value === "object" && value !== null && "pin" in value ? [(value as Clip).part, value.pin] : value ?? null;
  const changed = Object.entries(all ?? {}).filter(([name, value]) => JSON.stringify(value) !== JSON.stringify(NO_INSTRUMENTS[name as keyof Instruments]))
    .map(([name, value]) => [name, name === "probes" ? (value as unknown[]).map(short) : short(value)]);
  return changed.length > 0 ? { instruments: Object.fromEntries(changed) } : {};
}

function readInstruments(data: unknown, parts: readonly Part[]): Instruments {
  const bad = "This circuit has bad instrument settings.";
  need(typeof data === "object" && data !== null && !Array.isArray(data), bad);
  const { probes, red, black, clamp, seconds = "", volts = NO_INSTRUMENTS.volts, trigger = "off", source = 0, level = "" } = data as Record<string, unknown>;
  const clip = (value: unknown): Clip | undefined => {
    if (value === undefined || value === null) return undefined;
    need(Array.isArray(value) && value.length === 2 && typeof value[0] === "string" && Number.isInteger(value[1]), bad);
    return { part: value[0], pin: value[1] };
  };
  const isScale = (text: unknown): text is string => typeof text === "string" && !scaleProblem(text);
  need(isScale(seconds) && Array.isArray(volts) && volts.length === CHANNELS && volts.every(isScale), bad);
  need(trigger === "off" || trigger === "rising" || trigger === "falling", bad);
  need(Number.isInteger(source) && (source as number) >= 0 && (source as number) < CHANNELS, bad);
  need(typeof level === "string" && (level === "" || parseValue(level) !== undefined), bad);
  need(clamp === undefined || typeof clamp === "string", bad);
  need(probes === undefined || (Array.isArray(probes) && probes.length === CHANNELS), bad);
  const [r, b] = [clip(red), clip(black)];
  return tidyInstruments({ seconds, volts, trigger, source: source as number, level, ...(probes !== undefined && { probes: (probes as unknown[]).map(clip) }),
    ...(r && { red: r }), ...(b && { black: b }), ...(clamp !== undefined && { clamp }) }, parts);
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

function readModels(data: unknown): Model[] {
  if (data === undefined) return [];
  need(Array.isArray(data) && data.length <= MOST_MODELS, "This circuit has damaged models.");
  const names = new Set<string>();
  return data.map((row: unknown) => {
    const model = readModel(row);
    need(model !== undefined && !names.has(model.name.toUpperCase()), "This circuit has damaged models.");
    names.add(model.name.toUpperCase());
    return model;
  });
}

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
    // An ammeter called AM1 is VAM1 in the netlist.
    if (kind === "A") {
      need(!names.has(`V${name}`.toUpperCase()), `Two parts are called V${name}.`);
      names.add(`V${name}`.toUpperCase());
    }
    need(isCoordinate(x) && isCoordinate(y) && [0, 1, 2, 3].includes(rot as number), `${name} has a bad position.`);
    need(typeof value === "string", `${name} has no value.`);
    need(!valueProblem(kind as Kind, value), `${name} has a bad value.`);
    return { kind: kind as Kind, name, x, y, rot: rot as number, value };
  });
  const models = readModels(data.models);
  for (const part of readParts) {
    if (part.kind !== "SUB") continue;
    const model = modelOf({ parts: [], wires: [], title: "", analysis: DC, models }, part);
    need(model !== undefined && fits(part, model), `The model of ${part.name} is missing or damaged.`);
  }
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
  if (data.spectrum !== undefined) analysis = { ...analysis, spectrum: readSpectrum(data.spectrum) };
  return normalise({
    analysis,
    title: typeof title === "string" ? title.slice(0, LIMITS.title) : "",
    parts: readParts,
    wires: readWires,
    ...(models.length > 0 && { models }),
    ...(data.instruments !== undefined && { instruments: readInstruments(data.instruments, readParts) }),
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
