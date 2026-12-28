// "Show the maths": the equations behind the answer on show.
import { type Cell, type Mode, makeRounds, makeTable } from "../equations";
import { drawnPart, drawnParts } from "../circuit/netlist";
import { engineering } from "../format";
import type { Equations } from "../protocol";
import { type Tree, lineToTree, linesToLatex } from "../maths/notation";
import { type Step, makeSteps, stepsToLatex } from "../maths/steps";
import { make } from "./panel";

export interface Explained { readonly equations: Equations; readonly mode: Mode;
  /** The place on the axis, and which of several curves. Either may be empty. */
  readonly at: string; readonly which: string;
  readonly netlist: string; readonly title: string;
  /** In hertz, for AC. */
  readonly frequency: number }

const HINT = "Click a number to see which parts it comes from. Click a part on the drawing to see where it appears.";

export class Maths {
  #shown: Explained | undefined;
  #part: string | undefined;
  /** The number being explained, as "row,column". */
  #chosen: string | undefined;
  /** Which table that number belongs to. */
  #shape = "";
  #cells = new Map<string, { cell: Cell; node: HTMLElement; button: HTMLButtonElement }>();
  readonly #detail = make("p", { id: "maths-detail" });
  #view: "table" | "steps" = "table";
  /** A copy button that has just been used, and what it says meanwhile. */
  #copied: { at: string; says: string } | undefined;
  readonly #tabs = make("div", { id: "maths-view" });

  constructor(readonly root: HTMLElement) {
    this.#detail.setAttribute("aria-live", "polite");
    this.#tabs.setAttribute("role", "group");
    this.#tabs.setAttribute("aria-label", "How to show the maths");
    for (const [view, text] of [["table", "Table"], ["steps", "Step by step"]] as const) {
      const button = make("button", { type: "button", textContent: text });
      button.addEventListener("click", () => {
        if (this.#view === view) return;
        this.#view = view;
        const shown = this.#shown, part = this.#part;
        this.#shown = undefined;
        this.root.scrollTo(0, 0);
        if (shown) this.show(shown, part);
        button.focus({ preventScroll: true });
      });
      button.dataset.view = view;
      this.#tabs.append(button);
    }
  }

  showText(text: string): void {
    this.#shown = undefined;
    this.#cells.clear();
    if (this.root.textContent !== text) this.root.replaceChildren(make("p", { className: "quiet", textContent: text }));
  }

  show(explained: Explained, part: string | undefined): void {
    if (explained !== this.#shown) {
      const copying = this.root.contains(document.activeElement) ? (document.activeElement as HTMLElement).dataset.copy : undefined;
      const focused = [...this.#cells].find(([, { button }]) => button === document.activeElement)?.[0];
      const { scrollTop, scrollLeft } = this.root;
      this.#shown = explained;
      // In another circuit's table the chosen number would mean something else.
      const shape = [explained.mode, ...explained.equations.names].join();
      if (shape !== this.#shape) this.#chosen = undefined;
      this.#shape = shape;
      this.#build(explained);
      this.root.scrollTo(scrollLeft, scrollTop);
      if (copying) this.root.querySelector<HTMLElement>(`[data-copy="${copying}"]`)?.focus({ preventScroll: true });
      if (focused) this.#cells.get(focused)?.button.focus({ preventScroll: true });
    }
    this.#part = part;
    this.#mark();
  }

  #mark(): void {
    for (const [at, { cell, node, button }] of this.#cells) {
      node.classList.toggle("from-part", cell.shares.some((s) => drawnPart(s.part) === this.#part));
      button.setAttribute("aria-pressed", String(at === this.#chosen));
    }
    const chosen = this.#chosen === undefined ? undefined : this.#cells.get(this.#chosen);
    this.#detail.className = chosen ? "" : "quiet";
    this.#detail.textContent = chosen
      ? `${chosen.cell.text} = ${chosen.cell.shares.map((s) => `${s.text} from ${s.part} (${s.why})`).join(", ")}` : HINT;
  }

  #build(explained: Explained): void {
    const { equations: e, mode, at, which } = explained;
    this.#cells.clear();
    for (const button of this.#tabs.children) button.setAttribute("aria-pressed", String((button as HTMLElement).dataset.view === this.#view));
    if (e.readable && this.#view === "steps") return void this.root.replaceChildren(this.#tabs, ...this.#steps(explained));
    const nodes = e.isVoltage.filter((v) => v === 1).length, n = e.names.length;
    const parts: Node[] = [make("p", { textContent: `${which && `With ${which}. `}${intro(e, mode, at)}` })];
    if (e.readable) parts.push(this.#table(e, mode), this.#detail);
    else parts.push(make("p", { textContent: `This circuit has ${n} equations: ${nodes} current balances, one for each node, and ${n - nodes} for the voltage across single parts. That is too many to show as a table. Up to 12 fit.` }));
    const inside = e.names.find((name) => name.endsWith(".rs"));
    if (e.readable && inside) parts.push(make("p", { className: "quiet", textContent: `${inside} is the point inside ${drawnPart(inside)}, behind its ${inside[0] === "X" ? "output" : "series"} resistance.` }));
    if (e.helps.length > 0) parts.push(...this.#rounds(e));
    else if (mode === "ac" && e.entryParts.some((p) => /^[DQMX]/.test(p)))
      parts.push(make("p", { className: "quiet", textContent: "Diodes, transistors and op-amps act as straight lines here, with the slopes they have at the DC answer. Choose DC to see how that was found." }));
    this.root.replaceChildren(...(e.readable ? [this.#tabs] : []), ...parts);
  }

  #steps({ equations, mode, at, which, netlist, title, frequency }: Explained): Node[] {
    const steps = makeSteps(equations, mode, netlist, frequency).map((s): Step => ({ ...s, title: drawnParts(s.title), text: drawnParts(s.text), ...(s.note && { note: drawnParts(s.note) }) }));
    const where = `${title ? `${title}. ` : ""}${which && `With ${which}. `}${place(equations, mode, at)}`;
    return [
      make("p", {}, `${which && `With ${which}. `}${place(equations, mode, at)} Numbers are rounded to five digits here, but worked out with all of them. `,
        this.#copyButton("all", "Copy all as LaTeX", () => stepsToLatex(steps, where.trim()))),
      make("ol", { id: "steps" }, ...steps.map((step, i) => make("li", {},
        make("div", { className: "step-head" }, make("h2", { textContent: step.title }), this.#copyButton(String(i), "Copy LaTeX", () => linesToLatex(step.lines))),
        make("p", { textContent: step.text }),
        make("div", { className: "scroll" }, make("table", { className: "lines" }, ...step.lines.map((line) => {
          const formula = document.createElementNS(MATHML, "math");
          formula.setAttribute("display", "block");
          formula.append(draw(lineToTree(line)));
          return make("tr", {}, make("td", { textContent: line.label ? drawnParts(line.label) : "" }), make("td", {}, formula));
        }))),
        ...(step.note ? [make("p", { className: "quiet", textContent: step.note })] : [])))),
    ];
  }

  #copyButton(at: string, text: string, latex: () => string): HTMLButtonElement {
    const button = make("button", { type: "button", className: "copy", textContent: this.#copied?.at === at ? this.#copied.says : text });
    button.dataset.copy = at;
    if (at !== "all") button.setAttribute("aria-label", `${text} of step ${Number(at) + 1}`);
    const say = (says: string) => {
      const copied = this.#copied = { at, says };
      // The button may have been made anew meanwhile.
      const now = () => this.root.querySelector<HTMLElement>(`[data-copy="${at}"]`);
      now()?.replaceChildren(says);
      setTimeout(() => {
        if (this.#copied !== copied) return;
        this.#copied = undefined;
        now()?.replaceChildren(text);
      }, 2000);
    };
    button.addEventListener("click", () => {
      const words = latex();
      // Without a secure connection there is no clipboard.
      Promise.resolve().then(() => navigator.clipboard.writeText(words)).then(() => say("Copied"), () => this.#offer(button, words));
    });
    return button;
  }

  /** Copying is blocked: show the text, selected. */
  #offer(button: HTMLElement, words: string): void {
    this.root.querySelector("#latex")?.remove();
    const box = make("textarea", { id: "latex", readOnly: true, value: words, rows: 6 });
    box.setAttribute("aria-label", "Copying is blocked here. The LaTeX is selected, so copy it with the keyboard");
    (button.closest(".step-head") ?? button.parentElement!).after(box);
    box.focus();
    box.select();
  }

  #table(e: Equations, mode: Mode): HTMLElement {
    const table = makeTable(e, mode);
    const head = (text: string, scope = "col") => {
      const th = make("th", { textContent: text });
      th.scope = scope;
      return th;
    };
    const rows = table.rows.map((row, r) => make("tr", {}, head(row.label, "row"), ...row.cells.map((cell, c) => {
      const node = make("td", { className: c === row.cells.length - 1 ? "known" : "" });
      if (!cell) return node;
      const button = make("button", { type: "button", textContent: cell.text });
      const at = `${r},${c}`;
      button.addEventListener("click", () => {
        this.#chosen = this.#chosen === at ? undefined : at;
        this.#mark();
      });
      node.append(button);
      this.#cells.set(at, { cell, node, button });
      return node;
    })));
    const node = make("table", { id: "matrix" },
      make("thead", {}, make("tr", {}, head("Equation"), ...table.unknowns.map((u) => head(u)), head("= known"))),
      make("tbody", {}, ...rows),
      make("tfoot", {}, make("tr", {}, head("Answer", "row"), ...table.answers.map((textContent) => make("td", { textContent })), make("td"))));
    return make("div", { className: "scroll" }, node);
  }

  #rounds(e: Equations): HTMLElement[] {
    const { helped, rounds, currents } = makeRounds(e);
    const names = e.readable ? e.names.filter((_, i) => e.isVoltage[i] === 1) : [];
    const cells = (tag: "th" | "td", texts: string[]) => texts.map((textContent) => make(tag, { textContent }));
    return [
      make("h2", { textContent: "Rounds of Newton's method" }),
      make("p", { textContent: "A diode, transistor or op-amp follows a curve. Each round replaces the curve by a straight line at the last voltage and solves again, until nothing moves. The table above is the last round." }),
      ...helped.map((textContent) => make("p", { textContent: `First, ${textContent}` })),
      make("div", { className: "scroll" }, make("table", { id: "rounds" },
        make("thead", {}, make("tr", {}, ...cells("th", ["Round", ...names.map((name) => `V(${name})`), "Largest change", ...(currents ? ["Error in current"] : []), ""]))),
        make("tbody", {}, ...rounds.map((r) => make("tr", {}, ...cells("td",
          [String(r.number), ...(e.readable ? r.volts : []), r.change, ...(currents ? [r.error] : []), r.limited ? "step shortened" : ""])))))),
    ];
  }
}

const MATHML = "http://www.w3.org/1998/Math/MathML";
function draw({ tag, text, children = [], attributes = {} }: Tree): Element {
  const node = document.createElementNS(MATHML, tag);
  for (const [name, value] of Object.entries(attributes)) node.setAttribute(name, value);
  node.append(...(text === undefined ? [] : [text]), ...children.map(draw));
  return node;
}

/** Which moment, frequency or value the equations belong to. */
function place(e: Equations, mode: Mode, at: string): string {
  if (mode !== "transient") return at ? `At ${at}.` : "";
  if (e.step === 0) return "At the start, which is the DC answer.";
  return e.time === 0 ? "At the start: one step that is too short for any capacitor or inductor to change." : `One time step of the solver, which ends at ${engineering(e.time, "s", 4)}.`;
}

function intro(e: Equations, mode: Mode, at: string): string {
  const rows = "Each row is one equation: its numbers times the unknowns above them add up to the known side.";
  if (mode === "dc") return at ? `At ${at}. ${rows}` : rows;
  if (mode === "ac") return `At ${at}. ${rows} j marks a quarter turn of phase.`;
  if (e.step === 0) return `At the start, which is the DC answer. ${rows}`;
  const h = engineering(e.step, "s", 4);
  if (e.time === 0) return `At the start: a step of only h = ${h}, too short for any capacitor or inductor to change. ${rows}`;
  return `The step of h = ${h} that ends at ${engineering(e.time, "s", 4)}. ${rows}`;
}
