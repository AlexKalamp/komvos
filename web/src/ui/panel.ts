// The side panel: the selected part's values and readings.
import { CHIPS, chipRows, isChip } from "../circuit/chips";
import { type Part, isBipolar, isDiode, isMosfet } from "../circuit/drawing";
import { type Model, LOOKS, pinsOf, readPlaced, writePlaced } from "../circuit/imported";
import { pinRows } from "./importer";
import { NAMED_PARTS, namedPart } from "../circuit/named";
import {
  type Field, type Shape, fieldProblem, fieldsOf, hasValue, isRealOpAmp, isSource, numberOf, joinSpec, parseValue, reshape, splitSpec, storesCharge, tidyValue, valueProblem,
} from "../circuit/value";
import { brief, engineering, plain } from "../format";
import { type PartReading, flowWords, mosfetState, opampState, powerWords, transistorState } from "./results";

export function make<K extends keyof HTMLElementTagNameMap>(
  tag: K, properties: Partial<HTMLElementTagNameMap[K]> = {}, ...children: (Node | string)[]
): HTMLElementTagNameMap[K] {
  const node = Object.assign(document.createElement(tag), properties);
  node.append(...children);
  return node;
}

const SHAPES: Partial<Record<Shape, string>> = { dc: "Constant", sin: "Sine wave", pulse: "Pulses" };
const POSITIONS: Partial<Record<Shape, string>> = { open: "Open", closed: "Closed" };

const SUPPLY = "It has no supply pins, so set the output limits to suit your supply.";

/** Says what a part's model leaves out. */
function modelNote(part: Part): string {
  if (part.kind === "SUB") return "From a model file, at 27 °C. A manufacturer's model describes a typical piece, and real ones differ.";
  if (part.kind === "O") return "An ideal oscilloscope: it takes no current. Each input shows its voltage against ground, in live mode.";
  if (part.kind === "U") return "An ideal voltmeter: it takes no current. It reads the voltage at its + end, less that at the other.";
  if (part.kind === "A") return "An ideal ammeter: it has no resistance. Current into its + end counts as positive.";
  if (part.kind === "TIMER")
    return "Drawn with the pins of the real chip. Its output is high after a trigger below a third of the supply, and low once the threshold pin passes two thirds. RST may stay open. A real one also takes current from its supply to run, and its output stops short of it.";
  if (isChip(part.kind)) {
    const { pins } = CHIPS[part.kind], edge = "It acts when the clock rises";
    return [{ DFF: `${edge}: Q takes the value of D.`, JKFF: `${edge}: J sets Q, K clears it, and both together turn it over.`, COUNTER: "It counts each rise of the clock from 0 to 15, and starts again." }[part.kind as string],
      pins.some((p) => p.name === "r") && "R clears it at once while high, and may stay open. It starts at 0. A real one may start at either.",
      part.kind === "SCHMITT" ? "Its input counts as 1 above two thirds of the supply, and as 0 again below one third." : "An input counts as 1 above half the supply.",
      "It needs no supply pins here. A real one has a small gap around that level, and its delay differs from piece to piece."].filter((t) => t).join(" ");
  }
  const charge = storesCharge(part.kind, part.value);
  const named = namedPart(part.kind, part.value);
  if (named && part.kind === "X") return `Approximate numbers for the ${named.name}, based on its data sheet. ${SUPPLY} Real ones differ from piece to piece, above all in their offset.`;
  if (named) return (part.kind === "E" ? `Approximate numbers for a typical ${named.name[0]!.toLowerCase()}${named.name.slice(1)}. It glows on the drawing.`
    : `Approximate numbers for the ${named.name}, based on its data sheet.`) + " Real ones differ from piece to piece, and heat changes them.";
  if (part.kind === "S") return "Closed it has 10 mΩ, and open 1 TΩ. Only a transient follows the time it flips. DC and AC use the position above.";
  if (part.kind === "K") return "Two resistors that share its resistance. At 100 % the slider is at the first end, the upper one before you turn the part.";
  if (part.kind === "T") return "Two coupled coils. The dots mark the ends that rise together. It passes no steady current, and each side needs a ground. A real iron core also saturates and warms up.";
  if (part.kind === "Z" || part.kind === "E") return `The standard model at 27 °C.${part.kind === "E" ? " It glows on the drawing, in a colour that follows its voltage." : ""}`;
  if (isDiode(part.kind) || isBipolar(part.kind))
    return isBipolar(part.kind) && ["VAF", "IKF"].some((n) => numberOf(part.kind, part.value, n)) ? `A fuller model at 27 °C, and still simpler than a manufacturer's. ${charge ? "It stores charge, so it needs time to switch." : "It stores no charge, so it switches faster than a real one."}`
      : charge ? "The standard model at 27 °C. It stores charge, so it needs time to switch."
      : "An ideal model at 27 °C. It stores no charge, so it switches faster than a real one.";
  if (isMosfet(part.kind))
    return `A simple model (the square law). ${charge ? "Its gate must be charged before it switches. In a real one those capacitances change with the voltage."
      : "It stores no charge, so it switches faster than a real one."} A real one also has a diode between source and drain. It is left out here, but you can draw one beside it.`;
  if (part.kind === "X" && isRealOpAmp(part.value)) return `A simple model of a real op-amp. ${SUPPLY} It takes no current at its inputs, and its gain falls evenly with frequency.`;
  if (part.kind === "X")
    return "An ideal model: no supply pins, no current into the inputs, no limit on the output current, and no delay. A real one is slower.";
  return "";
}

export interface PanelEvents {
  value(name: string, change: (value: string) => string): void;
  valueDone(): void;
  /** Gives an imported part another value for one of its settings, or the file's own if the text is empty. Says why if it cannot. */
  setting(name: string, setting: string, text: string): Promise<string | undefined>;
  rotate(): void;
  remove(): void;
  copy(): void;
  duplicate(): void;
}

export class Panel {
  #shown: string | undefined;
  #inputs: { field: Field; input: HTMLInputElement }[] = [];
  #note = make("p", { id: "value-note" });
  #readings = make("dl");
  /** The numbers that most circuits do without, folded away so that the readings stay in view.
   *  Once opened they stay open, for the next part too. */
  #folded = make("details", {}, make("summary"), make("div"));
  /** Common parts of the same kind, by name. */
  #named: HTMLSelectElement | undefined;
  /** Only for a potentiometer: moves its slider. */
  #slider: HTMLInputElement | undefined;
  /** What the model leaves out. */
  #model = make("p", { className: "quiet" });

  /** The names that nets have already, to pick from. */
  /** Pin menus and notes of an imported part. */
  readonly #imported = make("div");
  readonly #names = make("datalist", { id: "net-names" });

  constructor(readonly root: HTMLElement, readonly events: PanelEvents) {}

  focusValue(): void {
    this.#inputs[0]?.input.focus();
    this.#inputs[0]?.input.select();
  }

  /** Text for when no part is selected. */
  showText(title: string, ...lines: string[]): void {
    const shown = `text:${title}${lines.join()}`;
    if (shown === this.#shown) return;
    this.#shown = shown;
    this.#inputs = [];
    this.root.replaceChildren(make("h2", { textContent: title }), ...lines.map((textContent) => make("p", { textContent })));
  }

  showWire(): void {
    this.showText("Wire", "Delete removes this stretch, up to the next connection.");
    if (!this.root.querySelector("button")) this.root.append(this.#button("Delete", () => this.events.remove()));
  }

  showGroup(parts: number, wires: number): void {
    const count = (n: number, what: string) => (n === 0 ? [] : [`${n} ${what}${n === 1 ? "" : "s"}`]);
    this.showText([...count(parts, "part"), ...count(wires, "wire")].join(", "), "Drag one of them to move them all. Shift and a click adds or takes away.");
    if (!this.root.querySelector("button")) this.root.append(make("p", { className: "actions" }, this.#button("Rotate", () => this.events.rotate()), this.#button("Copy", () => this.events.copy()),
      this.#button("Duplicate", () => this.events.duplicate()), this.#button("Delete", () => this.events.remove())));
  }

  /** What a label joins, and the names there are. */
  showNames(note: string, names: readonly string[]): void {
    this.#model.textContent = note;
    this.#model.hidden = false;
    if ([...this.#names.options].map((o) => o.value).join() !== names.join()) this.#names.replaceChildren(...names.map((value) => make("option", { value })));
  }

  /** meter: what an instrument says, if not the reading of this moment. when: the time or frequency of the readings. ac: an AC sweep is chosen. */
  showPart(part: Part, reading: PartReading | undefined, when?: string, ac = false, meter?: readonly (readonly [string, string])[], model?: Model): void {
    const spec = splitSpec(part.kind, part.value);
    // Rebuild only for a different part or form, so typing is not interrupted.
    const shown = `part:${part.name}:${spec?.shape}:${ac}`;
    if (this.#shown !== shown) {
      this.#shown = shown;
      this.#build(part, spec?.shape ?? "dc", ac);
    }
    if (!this.#inputs.some(({ input }) => input === document.activeElement)) {
      this.#inputs.forEach(({ input }, i) => { input.value = spec?.texts[i] ?? ""; });
      this.#explain(part.kind, 0);
    }
    if (this.#named) this.#named.value = namedPart(part.kind, part.value)?.name ?? "";
    if (part.kind === "SUB") this.#showImported(part, model);
    this.#model.textContent = modelNote(part);
    this.#model.hidden = this.#model.textContent === "";
    if (this.#slider && document.activeElement !== this.#slider) this.#slider.value = String(numberOf("K", part.value, "POS") ?? 50);
    const rows: (readonly [string, string])[] = [];
    if (meter) rows.push(...meter);
    else if (part.kind === "N") {
      if (reading) rows.push(...(when ? [["Readings", when] as const] : []), ["Voltage", engineering(reading.volts, "V") + (reading.phase && reading.volts !== 0 ? ` at ${plain(reading.phase.volts, "°")}` : "")]);
    }
    else if (part.kind === "U") rows.push(...(when ? [["Reading", when] as const] : []), ["Voltage", !reading ? "nothing yet, or a loose lead" : engineering(reading.volts, "V") + (reading.phase ? ` at ${plain(reading.phase.volts, "°")}` : "")]);
    else if (reading) {
      const words = flowWords(part, reading), { phase } = reading;
      const at = (degrees: number | undefined, size: number) => (degrees === undefined || size === 0 ? "" : ` at ${plain(degrees, "°")}`);
      if (when) rows.push(["Readings", when]);
      if (reading.pins) for (const pin of reading.pins) rows.push([pin.label, pin.phase
        ? `${engineering(pin.volts, "V")}${at(pin.phase.volts, pin.volts)}, ${engineering(pin.amperes, "A")}${at(pin.phase.amperes, pin.amperes)}`
        : `${engineering(pin.volts, "V")}, ${engineering(Math.abs(pin.amperes), "A")} ${pin.amperes < 0 ? "out" : "in"}`]);
      else       if (reading.logic && isChip(part.kind)) {
        rows.push(...chipRows(part.kind, (pin) => reading.logic!.get(pin)));
        for (const { label, volts, amperes } of reading.outputs!)
          rows.push([reading.outputs!.length > 1 ? `Voltage at ${label}` : "Output voltage", engineering(volts, "V") + (amperes ? `, ${engineering(Math.abs(amperes), "A")} ${amperes < 0 ? "out of" : "into"} it` : "")]);
      } else if (reading.base) {
        const { volts, amperes } = reading.base;
        const pnp = part.kind === "B" && !phase; // its currents and voltages are the other way round
        if (!phase) rows.push(["State", transistorState(part.kind, reading, (spec?.texts ?? []).map((text) => parseValue(text) ?? 0))]);
        if (pnp) {
          rows.push(["Collector current, out of it", engineering(0 - reading.amperes, "A")], ["Base current, out of it", engineering(0 - amperes, "A")]);
          rows.push(["Emitter to base", engineering(0 - volts, "V")], ["Emitter to collector", engineering(0 - reading.volts, "V")]);
        } else {
          rows.push(["Collector current", engineering(reading.amperes, "A")], ["Base current", engineering(amperes, "A")]);
          rows.push(["Base to emitter", engineering(volts, "V")], ["Collector to emitter", engineering(reading.volts, "V")]);
        }
      } else if (reading.second) {
        const { volts, amperes } = reading.second, coil = part.kind === "T";
        const size = (v: number, unit: string) => engineering(phase ? Math.abs(v) : v, unit);
        rows.push([coil ? "First coil, voltage" : "First end to slider", size(reading.volts, "V")], [coil ? "First coil, current into the dot" : "Current in that half", size(reading.amperes, "A")]);
        rows.push([coil ? "Second coil, voltage" : "Slider to other end", size(volts, "V")], [coil ? "Second coil, current into the dot" : "Current in that half", size(amperes, "A")]);
      } else if (reading.gate !== undefined) {
        if (!phase) rows.push(["State", mosfetState(part.kind, reading, parseValue(spec?.texts[0] ?? "") ?? 0)]);
        const way = phase || reading.amperes === 0 ? "" : reading.amperes > 0 ? ", drain to source" : ", source to drain";
        rows.push([`Current${way}`, engineering(Math.abs(reading.amperes), "A")]);
        rows.push(["Gate to source", engineering(reading.gate, "V")], ["Drain to source", engineering(reading.volts, "V")]);
        // Only its charge lets a gate carry current.
        if (reading.gateCurrent) rows.push(["Gate current", engineering(reading.gateCurrent, "A")]);
      } else if (reading.between !== undefined) {
        if (!phase) rows.push(["State", opampState(reading, part.value)]);
        rows.push(["Output voltage", engineering(reading.volts, "V") + at(phase?.volts, reading.volts)]);
        rows.push([`Current${words && `, ${words}`}`, engineering(Math.abs(reading.amperes), "A") + at(phase?.amperes, reading.amperes)]);
        rows.push(["Between the inputs", engineering(reading.between, "V")]);
      } else {
        if (reading.closed !== undefined) rows.push(["Position now", reading.closed ? "closed" : "open"]);
        if (part.kind !== "A") rows.push(["Voltage across", engineering(Math.abs(reading.volts), "V") + at(phase?.volts, reading.volts)]);
        rows.push([words ? `Current, ${words}` : "Current", engineering(Math.abs(reading.amperes), "A") + at(phase?.amperes, reading.amperes)]);
      }
      // A small signal's power says little about a part, so leave it out.
      if (!phase && reading.between === undefined && part.kind !== "A" && !reading.logic) rows.push(["Power", powerWords(part, reading)]);
    }
    this.#readings.replaceChildren(...rows.flatMap(([term, value]) =>
      [make("dt", { textContent: term }), make("dd", { textContent: value })]));
  }

  #showImported(part: Part, model: Model | undefined): void {
    const placed = readPlaced(part.value), shown = part.value + (model?.missing.length ?? "") + JSON.stringify(model?.choices?.settings ?? "");
    if (!placed || !model || this.#imported.dataset.shown === shown) return;
    const focused = this.#imported.contains(document.activeElement) ? document.activeElement : undefined;
    this.#imported.dataset.shown = shown;
    const menus = pinRows("part", placed, pinsOf(model), (pins) => {
      this.events.value(part.name, (now) => writePlaced({ ...readPlaced(now)!, pins }));
      this.events.valueDone();
    });
    this.#imported.replaceChildren(make("p", { textContent: `Model: ${model.name}. Symbol: ${LOOKS[placed.look].title.toLowerCase().replace(/^[np](pn|np|mos)/, (k) => k.toUpperCase())}.` }),
      ...(model.missing.length > 0 ? [make("p", { className: "warn", textContent: "Approximate. Komvos leaves out:" }), make("ul", {}, ...model.missing.map((textContent) => make("li", { textContent })))] : []),
      ...this.#settings(part.name, model),
      ...(menus.length > 0 ? [make("details", { className: "pins" }, make("summary", { textContent: "Pins of the model" }), ...menus)] : []),
      ...(model.notice ? [make("p", { className: "quiet", textContent: `Its file says: ${model.notice}` })] : []));
    // Working the model out again takes a moment. The reader may be typing in the next box by then.
    const same = focused?.id ? document.getElementById(focused.id) : undefined;
    if (same instanceof HTMLInputElement && focused instanceof HTMLInputElement && focused.dataset.typing) same.value = focused.value;
    same?.focus();
  }

  /** The numbers that the author of a model lets a circuit choose. */
  #settings(name: string, model: Model): HTMLElement[] {
    const settings = model.choices?.settings ?? [];
    if (settings.length === 0) return [];
    const note = make("p", { className: "bad", id: "setting-note" });
    note.setAttribute("aria-live", "polite");
    const rows = settings.map((setting, i) => {
      const id = `setting-${i}`, now = setting.text || brief(setting.value), input = make("input", { id, type: "text", value: now, autocomplete: "off", spellcheck: false, autocapitalize: "off", maxLength: 100 });
      input.setAttribute("aria-describedby", "setting-note");
      input.addEventListener("input", () => { input.dataset.typing = "yes"; });
      input.addEventListener("change", async () => {
        delete input.dataset.typing;
        const text = input.value.trim();
        if (text === now) return;
        note.textContent = "";
        const problem = await this.events.setting(name, setting.name, text).catch((error: unknown) => (error instanceof Error ? error.message : String(error)));
        input.classList.toggle("bad", problem !== undefined);
        if (problem) note.textContent = `${setting.name} stays ${now}: ${problem.replace(`${setting.name}: `, "")}.`;
      });
      input.addEventListener("keydown", (e) => {
        if (e.key === "Escape") { input.value = now; input.blur(); }
      });
      return make("p", { className: "field" }, make("label", { htmlFor: id, textContent: setting.name }), input);
    });
    return [make("details", { className: "pins settings", open: settings.length <= 6 }, make("summary", { textContent: "Settings of the model" }), ...rows, note,
      make("p", { className: "quiet", textContent: "They change this part only. An empty box takes the file's own value." }))];
  }

  #build(part: Part, shape: Shape, ac: boolean): void {
    delete this.#imported.dataset.shown;
    this.#inputs = [];
    this.#slider = undefined;
    this.root.replaceChildren(make("h2", { textContent: part.kind === "G" ? "Ground" : part.kind === "N" ? "Net label" : part.name }));
    const buttons = make("p", { className: "actions" });
    if (part.kind === "G") {
      this.root.append(make("p", { textContent: "This point is 0 V. All other voltages are measured from it." }));
    } else if (!hasValue(part.kind) || part.kind === "SUB") {
      this.#named = undefined;
      this.root.append(...(part.kind === "SUB" ? [this.#imported] : []), this.#readings, this.#model);
      buttons.append(this.#button("Rotate", () => this.events.rotate()));
    } else {
      this.#named = undefined;
      const common = NAMED_PARTS[part.kind];
      if (common) {
        const select = this.#named = make("select", { id: "named" }, make("option", { value: "", textContent: "Your own numbers", disabled: true }),
          ...common.map(({ name, what }) => make("option", { value: name, textContent: `${name}, ${what}` })));
        select.addEventListener("change", () => {
          const chosen = common.find(({ name }) => name === select.value);
          if (chosen) this.events.value(part.name, () => chosen.value);
          this.events.valueDone();
        });
        this.root.append(make("label", { htmlFor: "named", textContent: "Part" }), select);
      }
      if (isSource(part.kind) || part.kind === "S") {
        const select = make("select", { id: "shape" }, ...Object.entries(part.kind === "S" ? POSITIONS : SHAPES).map(([value, textContent]) => make("option", { value, textContent })));
        select.value = shape;
        select.addEventListener("change", () => {
          // Read the value afresh: it may have been edited since the form was built.
          this.events.value(part.name, (now) => reshape(part.kind, now, select.value as Shape));
          this.events.valueDone();
          this.root.querySelector<HTMLSelectElement>("#shape")?.focus();
        });
        this.root.append(make("label", { htmlFor: "shape", textContent: part.kind === "S" ? "Position" : "Shape" }), select);
      }
      const folded = this.#folded.querySelector("div")!;
      folded.replaceChildren();
      this.#folded.querySelector("summary")!.textContent = part.kind === "X" ? "Limits of a real one" : "Charge and speed";
      fieldsOf(part.kind, shape).forEach((field, i) => {
        const id = i === 0 ? "value" : `value-${i}`;
        const input = make("input", { id, type: "text", autocomplete: "off", spellcheck: false, autocapitalize: "off", placeholder: field.optional ? field.empty ?? "0" : "" });
        const label = make("label", { htmlFor: id, textContent: field.label });
        // Kept in the form even when hidden, so that other edits do not lose it.
        input.hidden = label.hidden = field.ac === true && !ac;
        input.setAttribute("aria-describedby", "value-note");
        if (field.name) {
          input.maxLength = 12;
          input.setAttribute("list", this.#names.id);
          this.root.append(this.#names);
        }
        input.addEventListener("focus", () => this.#explain(part.kind, i));
        input.addEventListener("input", () => {
          this.#explain(part.kind, i);
          const text = this.#text(part.kind, shape);
          if (!valueProblem(part.kind, text)) this.events.value(part.name, () => text);
        });
        input.addEventListener("blur", () => this.events.valueDone());
        input.addEventListener("keydown", (e) => {
          if (e.key === "Enter" || e.key === "Escape") input.blur();
        });
        this.#inputs.push({ field, input });
        (field.folded ? folded : this.root).append(label, input);
      });
      if (part.kind === "K") {
        const slider = this.#slider = make("input", { type: "range", id: "slide", min: "0", max: "100", step: "1", ariaLabel: "Turn it" });
        slider.addEventListener("input", () => this.events.value(part.name, (now) => now.replace(/POS=\S+/, `POS=${slider.value}`)));
        slider.addEventListener("change", () => this.events.valueDone());
        this.root.append(slider);
      }
      if (folded.hasChildNodes()) this.root.append(this.#folded);
      this.root.append(this.#note, this.#readings, this.#model);
      buttons.append(this.#button("Rotate", () => this.events.rotate()));
    }
    buttons.append(this.#button("Duplicate", () => this.events.duplicate()), this.#button("Delete", () => this.events.remove()));
    this.root.append(buttons);
  }

  #button(textContent: string, action: () => void): HTMLButtonElement {
    const button = make("button", { type: "button", textContent, className: "edits" });
    button.addEventListener("click", action);
    return button;
  }

  #text(kind: Part["kind"], shape: Shape): string {
    return joinSpec(kind, { shape, texts: this.#inputs.map(({ input }) => tidyValue(input.value)) });
  }

  /** Marks every unusable field, and explains the one being edited. */
  #explain(kind: Part["kind"], edited: number): void {
    if (this.#inputs.length === 0) return;
    const problems = this.#inputs.map(({ field, input }) => fieldProblem(field, tidyValue(input.value)));
    this.#inputs.forEach(({ input }, i) => input.setAttribute("aria-invalid", String(problems[i] !== undefined)));
    const { field, input } = this.#inputs[edited]!;
    const text = tidyValue(input.value);
    const shape = (this.root.querySelector<HTMLSelectElement>("#shape")?.value ?? "dc") as Shape;
    const problem = problems[edited] ?? problems.find((p) => p) ?? valueProblem(kind, this.#text(kind, shape));
    const value = parseValue(text);
    this.#note.className = problem ? "bad" : "quiet";
    this.#note.textContent = problem ?? (field.name || value === undefined || field.unit === "°" || field.unit === "%" ? field.optional ?? ""
      : `Read as ${field.unit === "" ? plain(value, "").trim() : field.unit === "V/s" ? `${plain(value / 1e6, "V/µs")}` : engineering(value, field.unit)}.` +
        // As in SPICE, M is milli. Say so to anyone who meant mega.
        (/\dM(?!eg)/.test(text) ? " For mega, type meg." : ""));
    input.after(this.#note);
  }
}
