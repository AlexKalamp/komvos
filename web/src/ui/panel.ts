// The side panel: the selected part's value and readings.
import type { Part } from "../circuit/drawing";
import { UNITS, parseValue, tidyValue, valueProblem } from "../circuit/value";
import { engineering } from "../format";
import { type PartReading, flowWords, powerWords } from "./results";

export function make<K extends keyof HTMLElementTagNameMap>(
  tag: K, properties: Partial<HTMLElementTagNameMap[K]> = {}, ...children: (Node | string)[]
): HTMLElementTagNameMap[K] {
  const node = Object.assign(document.createElement(tag), properties);
  node.append(...children);
  return node;
}

const QUANTITY = { R: "Resistance", V: "Voltage", I: "Current", G: "" } as const;

export interface PanelEvents {
  value(name: string, value: string): void;
  valueDone(): void;
  rotate(): void;
  remove(): void;
}

export class Panel {
  #shown: string | undefined;
  #input: HTMLInputElement | undefined;
  #note = make("p", { id: "value-note" });
  #readings = make("dl");

  constructor(readonly root: HTMLElement, readonly events: PanelEvents) {}

  focusValue(): void {
    this.#input?.focus();
    this.#input?.select();
  }

  /** Text for when no part is selected. */
  showText(title: string, ...lines: string[]): void {
    const shown = `text:${title}${lines.join()}`;
    if (shown === this.#shown) return;
    this.#shown = shown;
    this.#input = undefined;
    this.root.replaceChildren(make("h2", { textContent: title }), ...lines.map((textContent) => make("p", { textContent })));
  }

  showWire(): void {
    this.showText("Wire", "Delete removes this stretch, up to the next connection.");
    if (!this.root.querySelector("button")) this.root.append(this.#button("Delete", () => this.events.remove()));
  }

  showPart(part: Part, reading: PartReading | undefined): void {
    // Rebuild only for a different part, so typing is not interrupted.
    if (this.#shown !== `part:${part.name}`) this.#build(part);
    if (this.#input && document.activeElement !== this.#input) {
      this.#input.value = part.value;
      this.#explain(part.kind, part.value);
    }
    const rows: [string, string][] = [];
    if (reading) {
      const words = flowWords(part, reading);
      rows.push(["Voltage across", engineering(Math.abs(reading.volts), "V")]);
      rows.push([words ? `Current, ${words}` : "Current", engineering(Math.abs(reading.amperes), "A")]);
      rows.push(["Power", powerWords(part, reading)]);
    }
    this.#readings.replaceChildren(...rows.flatMap(([term, value]) =>
      [make("dt", { textContent: term }), make("dd", { textContent: value })]));
  }

  #build(part: Part): void {
    this.#shown = `part:${part.name}`;
    this.#input = undefined;
    this.root.replaceChildren(make("h2", { textContent: part.kind === "G" ? "Ground" : part.name }));
    const buttons = make("p", { className: "actions" });
    if (part.kind === "G") {
      this.root.append(make("p", { textContent: "This point is 0 V. All other voltages are measured from it." }));
    } else {
      const input = make("input", { id: "value", type: "text", autocomplete: "off", spellcheck: false, autocapitalize: "off" });
      input.setAttribute("aria-describedby", "value-note");
      input.addEventListener("input", () => {
        const value = tidyValue(input.value);
        this.#explain(part.kind, value);
        if (!valueProblem(part.kind, value)) this.events.value(part.name, value);
      });
      input.addEventListener("blur", () => this.events.valueDone());
      input.addEventListener("keydown", (e) => {
        if (e.key === "Enter" || e.key === "Escape") input.blur();
      });
      this.#input = input;
      this.root.append(make("label", { htmlFor: "value", textContent: QUANTITY[part.kind] }), input, this.#note, this.#readings);
      buttons.append(this.#button("Rotate", () => this.events.rotate()));
    }
    buttons.append(this.#button("Delete", () => this.events.remove()));
    this.root.append(buttons);
  }

  #button(textContent: string, action: () => void): HTMLButtonElement {
    const button = make("button", { type: "button", textContent, className: "edits" });
    button.addEventListener("click", action);
    return button;
  }

  #explain(kind: Part["kind"], text: string): void {
    const problem = valueProblem(kind, text);
    const value = parseValue(text);
    this.#note.className = problem ? "bad" : "quiet";
    this.#input?.setAttribute("aria-invalid", String(problem !== undefined));
    this.#note.textContent = problem ?? `Read as ${engineering(value!, UNITS[kind])}.` +
      // As in SPICE, M is milli. Say so to anyone who meant mega.
      (/\dM(?!eg)/.test(text) ? " For mega, type meg." : "");
  }
}
