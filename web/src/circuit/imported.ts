// Parts from manufacturers' model files. The solver reads such a file (solver/include/komvos/import.hpp) and
// rewrites each model as a subcircuit. The drawing keeps that text, and a part on it says which model it
// uses, with which symbol, and which pin of the model is where.
import type { ImportedModels } from "../wasm/komvos.mjs";
import type { Drawing, Kind, Part } from "./drawing";

type Point = readonly [x: number, y: number];
export type FoundModel = ImportedModels["models"][number];

/** A model in a drawing. */
export interface Model {
  readonly name: string;
  /** ".subckt NAME pins", its parts, ".ends". */
  readonly netlist: string;
  /** What the file asks for and Komvos does not have. If there is any, results are approximate. */
  readonly missing: readonly string[];
  /** What the file says about copyright. */
  readonly notice: string;
  /** Only if its file lets a circuit choose some of its numbers. */
  readonly choices?: Choices;
}

/** The numbers that can be chosen, and what is needed to work the model out again with others. */
export interface Choices {
  /** The model's name in the file, and the part of the file that it needs. */
  readonly original: string;
  readonly source: string;
  readonly settings: readonly Setting[];
}
export interface Setting {
  readonly name: string;
  readonly value: number;
  /** What the reader typed. Empty if this is still the file's own value, which may follow from the other settings. */
  readonly text: string;
}

export interface Look {
  readonly title: string;
  /** What each pin of the symbol is. A box takes the names from the model. */
  readonly pins: readonly string[];
  /** The part of our own that looks the same, with its pins in the same order. */
  readonly kind?: Kind;
  /** The pin whose current is shown beside the part. */
  readonly main?: number;
}
export const LOOKS = {
  DIODE: { title: "Diode", pins: ["Anode", "Cathode"], kind: "D", main: 0 },
  NPN: { title: "NPN transistor", pins: ["Collector", "Base", "Emitter"], kind: "Q", main: 0 },
  PNP: { title: "PNP transistor", pins: ["Collector", "Base", "Emitter"], kind: "B", main: 0 },
  NMOS: { title: "NMOS transistor", pins: ["Drain", "Gate", "Source"], kind: "M", main: 0 },
  PMOS: { title: "PMOS transistor", pins: ["Drain", "Gate", "Source"], kind: "P", main: 0 },
  OPAMP: { title: "Op-amp", pins: ["+ input", "− input", "Output"], kind: "X", main: 2 },
  OPAMP5: { title: "Op-amp with supply pins", pins: ["+ input", "− input", "+ supply", "− supply", "Output"], main: 4 },
  BOX: { title: "Box with named pins", pins: [] },
} as const satisfies Record<string, Look>;
export type LookName = keyof typeof LOOKS;
export const lookOf = (name: LookName): Look => LOOKS[name];

/** The most pins that a box has room for. */
export const MOST_PINS = 40;

export interface Placed {
  readonly model: string;
  readonly look: LookName;
  /** The model's pins, in the order of the symbol's. */
  readonly pins: readonly string[];
}

const WORD = "[A-Za-z0-9_]{1,60}";
const PLACED = new RegExp(`^(${WORD}) (${Object.keys(LOOKS).join("|")}) (${WORD}(?:,${WORD})*)$`);

/** Reads the value of a part, such as "KOP741 OPAMP5 1,2,3,4,5". */
export function readPlaced(value: string): Placed | undefined {
  const [, model, look, list] = PLACED.exec(value) ?? [];
  if (!model) return undefined;
  const pins = list!.split(","), wanted = lookOf(look as LookName).pins.length;
  if (new Set(pins.map((p) => p.toUpperCase())).size !== pins.length || pins.length > MOST_PINS || (wanted > 0 && wanted !== pins.length)) return undefined;
  return { model, look: look as LookName, pins };
}
export const writePlaced = ({ model, look, pins }: Placed): string => `${model} ${look} ${pins.join()}`;

/** Symbols with as many pins as the model. */
export const looksFor = (pins: number): LookName[] => (Object.keys(LOOKS) as LookName[]).filter((name) => name === "BOX" || LOOKS[name].pins.length === pins);

/** What the importer takes a model for, as a symbol. */
export function guessLook({ kind, pins }: Pick<FoundModel, "kind" | "pins">): LookName {
  const guess = ({ diode: "DIODE", npn: "NPN", pnp: "PNP", nmos: "NMOS", pmos: "PMOS", opamp: pins.length === 5 ? "OPAMP5" : "OPAMP", circuit: "BOX" } as const)[kind];
  return looksFor(pins.length).includes(guess) ? guess : "BOX";
}

/** What a drawing keeps of a model that was found in a file. texts: settings that the reader has changed, by name. */
export function keptModel(m: FoundModel, texts: ReadonlyMap<string, string> = new Map()): Model {
  return {
    name: m.name, netlist: m.netlist, missing: m.missing.map((x) => x.slice(0, LIMITS.text)).slice(0, LIMITS.lines), notice: m.notice.slice(0, LIMITS.notice),
    ...(m.settings.length > 0 && { choices: { original: m.original, source: m.source, settings: m.settings.map(({ name, value }) => ({ name, value, text: texts.get(name) ?? "" })) } }),
  };
}

/** The same model, worked out again with other settings. */
export function changedModel(model: Model, found: FoundModel, texts: ReadonlyMap<string, string>): Model {
  const next = keptModel(found, texts);
  return { ...next, ...(next.choices && model.choices && { choices: { ...model.choices, settings: next.choices.settings } }) };
}

/** Names of the pins of a part, for the reader. */
export const pinTitles = ({ look, pins }: Placed): string[] => pins.map((pin, i) => (look === "BOX" ? pin : lookOf(look).pins[i]!));

/** Pins of a box from its centre, before it is turned: the first half down the left side, the others down the right. */
export function boxPins(count: number): Point[] {
  const left = Math.ceil(count / 2), gap = left > 5 ? 1 : 2, top = -Math.floor(((left - 1) * gap) / 2);
  return Array.from({ length: count }, (_, i) => (i < left ? [-4, top + i * gap] : [4, top + (i - left) * gap]));
}
/** Half the width of a box, and its top and bottom, in drawing units. */
export function boxBody(count: number): { w: number; top: number; bottom: number } {
  const rows = boxPins(count).map(([, y]) => 20 * y);
  return { w: 60, top: Math.min(...rows) - 18, bottom: Math.max(...rows) + 18 };
}
export const OPAMP5_PINS: readonly Point[] = [[-2, 1], [-2, -1], [0, -2], [0, 2], [2, 0]];

/** The pin whose current stands for the part, by its place on the symbol. A box has none. */
export const mainPin = (part: Part): number | undefined => {
  const placed = part.kind === "SUB" ? readPlaced(part.value) : undefined;
  return placed && lookOf(placed.look).main;
};

/** The part of our own that this one looks like, if there is one. */
export function twin(part: Part): Part | undefined {
  const kind = part.kind === "SUB" ? readPlaced(part.value) : undefined, own = kind && lookOf(kind.look).kind;
  return own && { ...part, kind: own, value: "" };
}

// ---- The models of a drawing

const sameName = (a: string, b: string): boolean => a.toUpperCase() === b.toUpperCase();
export const modelOf = (d: Drawing, part: Part | undefined): Model | undefined => {
  const placed = part?.kind === "SUB" ? readPlaced(part.value) : undefined;
  return placed && d.models?.find((m) => sameName(m.name, placed.model));
};
/** Those that a part uses, in the order of the parts. */
export const modelsInUse = (d: Drawing): Model[] => [...new Set(d.parts.map((p) => modelOf(d, p)).filter((m) => m !== undefined))];

const sameSettings = (a: Model, b: Model): boolean => JSON.stringify(a.choices?.settings) === JSON.stringify(b.choices?.settings);

/** Gives one part another version of its model. Other parts keep theirs, and the old version goes if nobody else uses it. */
export function swapModel(d: Drawing, part: Part, model: Model): Drawing {
  const others = modelsInUse({ ...d, parts: d.parts.filter((p) => p !== part) });
  // The same settings of the same file are the same model, whatever name it got.
  const twin = others.find((m) => m.choices && m.choices.source === model.choices?.source && m.choices.original === model.choices.original && sameSettings(m, model));
  const { drawing, name } = twin ? { drawing: { ...d, models: others }, name: twin.name } : addModel({ ...d, models: others }, model);
  const value = writePlaced({ ...readPlaced(part.value)!, model: name });
  return { ...drawing, parts: d.parts.map((p) => (p === part ? { ...p, value } : p)) };
}

/** Adds a model, unless the very same one is there. If another one has its name, it gets a new name. */
export function addModel(d: Drawing, model: Model): { drawing: Drawing; name: string } {
  const all = d.models ?? [];
  const base = model.name.slice(0, 50);
  for (let n = 1; ; ++n) {
    const name = n === 1 ? model.name : `${base}_${n}`, there = all.find((m) => sameName(m.name, name));
    // Its name is on the first line only.
    const renamed: Model = name === model.name ? model : { ...model, name, netlist: model.netlist.replace(/^\.subckt \S+/, `.subckt ${name}`) };
    if (!there) return { drawing: { ...d, models: [...all, renamed] }, name };
    if (there.netlist === renamed.netlist && sameSettings(there, renamed)) return { drawing: d, name: there.name };
  }
}

/** What is missing in the parts of a drawing, one line for each model. Empty if nothing is. */
export const shortfalls = (d: Drawing): string[] =>
  modelsInUse(d).filter((m) => m.missing.length > 0).map((m) => {
    const users = d.parts.filter((p) => modelOf(d, p) === m).map((p) => p.name);
    return `${users.join(" and ")} (${m.name}) lack${users.length === 1 ? "s" : ""} something that its file asks for`;
  });

const LIMITS = { models: 50, lines: 60, text: 400, notice: 1000, netlist: 200_000, settings: 200 };
/** Lines that a rewritten model has. Anything else, such as an analysis, has no place in a file that may come from anyone. */
const LINE = /^(?:\.subckt [A-Za-z0-9_]+(?: [A-Za-z0-9_]+)+|\.model [ -~]+|\.ends|[A-Za-z][ -~]*)$/;

/** Checks a model from a file or link. Undefined if it is damaged. */
export function readModel(row: unknown): Model | undefined {
  if (!Array.isArray(row) || (row.length !== 4 && row.length !== 5)) return undefined;
  const [name, netlist, missing, notice, more] = row as unknown[];
  if (typeof name !== "string" || !new RegExp(`^${WORD}$`).test(name) || typeof netlist !== "string" || netlist.length > LIMITS.netlist || typeof notice !== "string" || notice.length > LIMITS.notice) return undefined;
  if (!Array.isArray(missing) || missing.length > LIMITS.lines || !missing.every((m) => typeof m === "string" && m.length <= LIMITS.text)) return undefined;
  const lines = netlist.split("\n");
  if (lines.pop() !== "" || !lines[0]?.startsWith(`.subckt ${name} `) || !lines.every((line) => LINE.test(line))) return undefined;
  let depth = 0;
  for (const [i, line] of lines.entries()) {
    if (line.startsWith(".subckt ")) ++depth;
    if (line === ".ends") --depth;
    // It ends with its last line, and not before.
    if ((depth === 0) !== (i === lines.length - 1)) return undefined;
  }
  const choices = readChoices(more);
  if (row.length === 5 && !choices) return undefined;
  return { name, netlist, missing: missing as string[], notice, ...(choices && { choices }) };
}

function readChoices(data: unknown): Choices | undefined {
  if (!Array.isArray(data) || data.length !== 3) return undefined;
  const [original, source, rows] = data as unknown[];
  if (typeof original !== "string" || original.length > 200 || typeof source !== "string" || source.length > LIMITS.netlist || !Array.isArray(rows) || rows.length === 0 || rows.length > LIMITS.settings) return undefined;
  const settings: Setting[] = [];
  for (const row of rows as unknown[]) {
    if (!Array.isArray(row) || row.length !== 3) return undefined;
    const [name, value, text] = row as unknown[];
    if (typeof name !== "string" || !/^[!-~]{1,60}$/.test(name) || typeof value !== "number" || typeof text !== "string" || text.length > LIMITS.text) return undefined;
    settings.push({ name, value, text });
  }
  return { original, source, settings };
}
export const writeModel = ({ name, netlist, missing, notice, choices }: Model): unknown[] =>
  [name, netlist, missing, notice, ...(choices ? [[choices.original, choices.source, choices.settings.map((s) => [s.name, s.value, s.text])]] : [])];
export const MOST_MODELS = LIMITS.models;

/** The pins of a model, in its own order. */
export const pinsOf = (m: Model): string[] => m.netlist.slice(0, m.netlist.indexOf("\n")).split(" ").slice(2);

/** Whether a part uses each pin of its model once. */
export function fits(part: Part, model: Model): boolean {
  const mine = readPlaced(part.value)?.pins, own = pinsOf(model);
  return mine !== undefined && mine.length === own.length && own.every((pin) => mine.includes(pin));
}

/** The parts of a netlist that are on the drawing. What is inside a model comes after them. */
export const withoutModels = (netlist: string): string => netlist.replace(/^\.subckt [\s\S]*$/m, "");
