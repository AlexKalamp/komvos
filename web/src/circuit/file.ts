// Saved circuits: the text in files and browser storage, and the short form in
// links. Files and links may come from anyone, so everything is checked.
import { type Drawing, type Kind, type Part, type Wire, normalise } from "./drawing";
import { valueProblem } from "./value";

const LIMITS = { bytes: 1_000_000, parts: 1000, wires: 5000, coordinate: 1000, title: 80 };

export function serialise(d: Drawing): string {
  return JSON.stringify({
    format: "komvos",
    version: 1,
    title: d.title,
    parts: d.parts.map((p) => [p.kind, p.name, p.x, p.y, p.rot, p.value]),
    wires: d.wires,
  });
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
    need(typeof kind === "string" && "RVIG".includes(kind) && kind.length === 1, "This circuit has an unknown part.");
    need(typeof name === "string" && /^[RVIG][A-Za-z0-9_]{1,11}$/.test(name) && name[0] === kind, "A part has a bad name.");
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
  return normalise({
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
