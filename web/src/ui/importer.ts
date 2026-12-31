// The window that imports parts from manufacturers' model files: open or paste, choose, check the pins, place.
import { type FoundModel, type LookName, type Model, LOOKS, guessLook, keptModel, looksFor, pinTitles, writePlaced } from "../circuit/imported";
import type { ImportedModels } from "../wasm/komvos.mjs";
import { brief } from "../format";
import { make } from "./panel";

export interface ImporterEvents {
  /** Reads a file's text, away from the page. */
  read(text: string): Promise<ImportedModels>;
  /** The reader wants to place this part. */
  place(value: string, model: Model): void;
  /** Models that the circuit has already, each with the value of a part that uses it. */
  present(): readonly { readonly model: Model; readonly value: string }[];
}

const KINDS: Record<FoundModel["kind"], string> =
  { diode: "Diode", npn: "NPN transistor", pnp: "PNP transistor", nmos: "NMOS transistor", pmos: "PMOS transistor", opamp: "Op-amp", circuit: "Circuit" };
const MOST_BYTES = 2_000_000;
/** Longer lists get a box to search in. */
const MANY = 8;

/** Files from simulators come in several encodings: LTspice writes UTF-16. */
export function decode(bytes: Uint8Array): string {
  const sixteen = bytes[0] === 0xff && bytes[1] === 0xfe ? "utf-16le" : bytes[0] === 0xfe && bytes[1] === 0xff ? "utf-16be" : bytes[1] === 0 && bytes[3] === 0 ? "utf-16le" : undefined;
  if (sixteen) return new TextDecoder(sixteen).decode(bytes);
  try {
    return new TextDecoder("utf-8", { fatal: true }).decode(bytes);
  } catch {
    return new TextDecoder("windows-1252").decode(bytes);
  }
}

/** The comments around a .subckt line. Its author usually says there which pin is which. */
export function commentsAt(text: string, name: string): string[] {
  const lines = text.split(/\r?\n/);
  const at = lines.findIndex((line) => { const [first = "", second = ""] = line.trim().split(/\s+/); return first.toLowerCase() === ".subckt" && second.toUpperCase() === name.toUpperCase(); });
  if (at < 0) return [];
  const isNote = (line: string | undefined) => line !== undefined && /^\s*\*/.test(line);
  let from = at, to = at + 1;
  while (at - from < 12 && isNote(lines[from - 1])) --from;
  while (lines[to]?.startsWith("+")) ++to;
  const after = to;
  while (to - after < 12 && isNote(lines[to])) ++to;
  return [...lines.slice(from, at), ...lines.slice(after, to)].map((line) => line.trimEnd().slice(0, 100)).filter((line) => /[A-Za-z0-9]/.test(line));
}

export class Importer {
  #text = "";
  #found: readonly FoundModel[] = [];
  #chosen: FoundModel | undefined;
  /** Counts what was read, so that a late answer to an older question is dropped. */
  #asked = 0;
  readonly #picker = make("input", { type: "file", hidden: true, accept: ".lib,.mod,.model,.sub,.subckt,.ckt,.cir,.spi,.sp,.spice,.net,.txt,text/plain" });
  readonly #box = make("textarea", { id: "model-text", rows: 4, spellcheck: false, placeholder: ".model 2N3904 NPN(IS=... BF=...)" });
  readonly #note = make("p", { id: "import-note" });
  readonly #present = make("div");
  readonly #search = make("input", { type: "search", id: "model-search", placeholder: "Search", ariaLabel: "Search the models", hidden: true });
  readonly #list = make("div", { id: "models" });
  readonly #detail = make("div", { id: "model" });

  constructor(readonly root: HTMLElement, readonly events: ImporterEvents) {
    this.#note.setAttribute("aria-live", "polite");
    this.#list.setAttribute("role", "group");
    this.#list.setAttribute("aria-label", "Models in this file");
    const open = make("button", { type: "button", textContent: "Open a file", className: "main" });
    open.addEventListener("click", () => this.#picker.click());
    this.#picker.addEventListener("change", async () => {
      const file = this.#picker.files?.[0];
      this.#picker.value = "";
      if (!file) return;
      if (file.size > 2 * MOST_BYTES) return this.#say("This file is too large. Copy only the model that you need, and paste it below.", true);
      const text = decode(new Uint8Array(await file.arrayBuffer()));
      this.#box.value = "";
      await this.read(text, file.name);
    });
    let timer = 0;
    this.#box.addEventListener("input", () => {
      clearTimeout(timer);
      this.#forget();
      timer = window.setTimeout(() => void this.read(this.#box.value), 250);
    });
    this.#search.addEventListener("input", () => this.#showList());
    root.replaceChildren(
      make("h2", { textContent: "Import a part" }),
      make("p", { className: "quiet", textContent: "Manufacturers publish SPICE models of their parts, as files that end in .lib, .mod, .sub or similar. The file is read on this device and goes nowhere." }),
      this.#present, make("p", { className: "row" }, open, this.#picker),
      make("label", { htmlFor: "model-text", textContent: "Or paste its text" }), this.#box, this.#note, this.#search, this.#list, this.#detail);
    root.addEventListener("beforetoggle", (e) => { if ((e as ToggleEvent).newState === "open") this.#showPresent(); });
  }

  #say(text: string, bad = false): void {
    this.#note.className = bad ? "bad" : "quiet";
    this.#note.textContent = text;
  }

  #showPresent(): void {
    const all = this.events.present();
    this.#present.replaceChildren(...(all.length === 0 ? [] : [make("p", { className: "quiet", textContent: "Place another one of" }), make("div", { className: "choices" }, ...all.map(({ model, value }) => {
      const button = make("button", { type: "button", textContent: model.name });
      button.addEventListener("click", () => this.events.place(value, model));
      return button;
    }))]));
  }

  /** Takes away what the last text offered, so that nobody places a part of it by mistake. */
  #forget(): void {
    ++this.#asked;
    this.#found = [];
    this.#choose(undefined);
    this.#search.value = "";
    this.#showList();
  }

  async read(text: string, file?: string): Promise<void> {
    this.#forget();
    const asked = this.#asked;
    this.#text = text;
    if (text.trim() === "") return this.#say("");
    this.#say("Reading");
    try {
      // Some files write micro as a letter of its own.
      const { models, note } = await this.events.read(text.replace(/[µμ]/g, "u"));
      if (asked !== this.#asked) return;
      this.#found = models;
      const usable = models.filter((m) => !m.problem).length;
      this.#say(note || `${file ? `${file}: ` : ""}${models.length === 1 ? "one model" : `${models.length} models`}${usable < models.length ? `, ${usable === 0 ? "none" : usable} of them usable` : ""}.`, note !== "" || usable === 0);
      this.#showList();
      if (models.length === 1) this.#choose(models[0]);
    } catch (error) {
      if (asked === this.#asked) this.#say(`This text could not be read: ${error instanceof Error ? error.message : String(error)}`, true);
    }
  }

  #showList(): void {
    this.#search.hidden = this.#found.length <= MANY;
    const wanted = this.#search.value.trim().toUpperCase();
    const shown = this.#found.filter((m) => m.original.toUpperCase().includes(wanted));
    this.#list.replaceChildren(...(this.#found.length === 1 ? [] : shown.slice(0, 200).map((m) => {
      const about = m.problem ? "cannot be used" : m.missing.length > 0 ? "approximate" : "";
      const button = make("button", { type: "button" }, make("b", { textContent: m.original }), make("span", { textContent: this.#describe(m) }), make("span", { className: m.problem ? "bad" : "warn", textContent: about }));
      button.setAttribute("aria-pressed", String(m === this.#chosen));
      button.addEventListener("click", () => {
        this.#choose(m);
        for (const other of this.#list.children) other.setAttribute("aria-pressed", String(other === button));
        this.#detail.scrollIntoView({ block: "nearest" });
      });
      return button;
    })), ...(shown.length > 200 ? [make("p", { className: "quiet", textContent: `And ${shown.length - 200} more. Search for the one you need.` })] : []));
  }

  #describe = ({ kind, circuit, pins }: FoundModel): string => (circuit && kind === "circuit" ? `Circuit with ${pins.length} pins` : KINDS[kind]);

  #choose(m: FoundModel | undefined): void {
    this.#chosen = m;
    this.#detail.replaceChildren();
    if (!m) return;
    const add = (...nodes: Node[]) => this.#detail.append(...nodes);
    add(make("h3", { textContent: `${m.original}, ${this.#describe(m).toLowerCase().replace(/^(npn|pnp|nmos|pmos)/, (k) => k.toUpperCase())}` }));
    if (m.problem) return add(make("p", { className: "bad", textContent: `Komvos cannot use this model: ${m.problem}.` }),
      make("p", { className: "quiet", textContent: "The manufacturer may have an older or simpler model of the same part, often called level 1 or a macromodel without formulas." }));
    if (m.missing.length > 0) add(make("p", { className: "warn", textContent: "Komvos leaves out something that this file asks for. Results with this part would be approximate, and are marked so:" }),
      make("ul", {}, ...m.missing.map((textContent) => make("li", { textContent }))));

    let look: LookName = guessLook(m), pins = [...m.pins];
    const rows = make("div", { className: "pins" });
    const symbols = make("select", { id: "look" }, ...looksFor(m.pins.length).map((name) => make("option", { value: name, textContent: LOOKS[name].title })));
    symbols.value = look;
    const show = () => rows.replaceChildren(...pinRows("import", { model: m.name, look, pins }, m.pins, (next) => { pins = next; show(); }));
    symbols.addEventListener("change", () => {
      look = symbols.value as LookName;
      pins = [...m.pins];
      show();
    });
    show();
    add(make("p", { className: "field" }, make("label", { htmlFor: "look", textContent: "Symbol" }), symbols), rows);
    if (m.circuit) {
      const notes = commentsAt(this.#text, m.original);
      add(make("p", { className: "quiet", textContent: `The author of the file chose the order of these pins, so check them. ${notes.length > 0 ? "The file says:" : "The file or the data sheet should say which is which."}` }));
      if (notes.length > 0) add(make("pre", { textContent: notes.join("\n") }));
    }
    if (m.settings.length > 0) add(make("p", { className: "quiet", id: "model-settings", textContent: `You can change these numbers once it is placed: ${m.settings.slice(0, 12).map((s) => `${s.name} = ${brief(s.value)}`).join(", ")}${m.settings.length > 12 ? `, and ${m.settings.length - 12} more` : ""}.` }));
    const place = make("button", { type: "button", className: "main", id: "place-model", textContent: m.missing.length > 0 ? "Use it anyway, marked as approximate" : "Place it" });
    place.addEventListener("click", () => this.events.place(writePlaced({ model: m.name, look, pins }), keptModel(m)));
    add(make("div", { className: "place" }, place));
    if (m.unused.length > 0) add(make("details", {}, make("summary", { textContent: "Settings that change nothing here" }), make("ul", {}, ...m.unused.map((textContent) => make("li", { textContent })))));
    if (m.notice) add(make("p", { className: "quiet", textContent: `The file says: ${m.notice}` }));
  }
}

/** One menu for each pin of a symbol, with the pins of the model to choose from. Two pins that would be the same change places. */
export function pinRows(where: string, placed: { model: string; look: LookName; pins: readonly string[] }, own: readonly string[], change: (pins: string[]) => void): HTMLElement[] {
  // A box has every pin under its own name.
  if (placed.look === "BOX") return [];
  return pinTitles(placed).map((title, i) => {
    const id = `${where}-pin-${i}`, select = make("select", { id }, ...own.map((pin) => make("option", { value: pin, textContent: pin })));
    select.value = placed.pins[i]!;
    select.addEventListener("change", () => {
      const next = [...placed.pins], other = next.indexOf(select.value);
      [next[i], next[other]] = [select.value, next[i]!];
      change(next);
      document.getElementById(id)?.focus();
    });
    return make("p", { className: "field" }, make("label", { htmlFor: id, textContent: title }), select);
  });
}
