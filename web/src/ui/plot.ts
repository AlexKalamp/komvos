// Curves against time, frequency or the values of a part, with cursors. Voltages, currents and phases
// get separate charts one above the other, because they share no scale.
import { type Chart, type Numbers, type Trace, type View, levelAt, range, thin, valueAt } from "../waves";
import { svg } from "./draw";
import type { CurvesPicture } from "./picture";
import { make } from "./panel";
import { NAMES, type Row, drawTiming, roomFor } from "./timing";

const COLOURS = 8; // --trace-1 to --trace-8 in style.css
const MARGIN = { left: 58, right: 14, top: 20, bottom: 24, between: 30 };

export interface PlotEvents {
  /** The place the reader is looking at has changed. */
  moved(): void;
  /** With several runs: the reader wants to see another voltage or current, or another run on the drawing. */
  signal(id: string): void;
  run(run: number): void;
}

/** run: only with several runs. */
interface Curve { id: string; values: Numbers; positions: Numbers; colour: string; run?: number }
interface Placed { chart: Chart; curves: Curve[]; top: number; height: number; low: number; high: number }

/** Values have an order, so their curves run from pale to dark (or the other way on a dark page). */
const runColour = (run: number, count: number): string =>
  `color-mix(in oklab, var(--run-last) ${count > 1 ? ((100 * run) / (count - 1)).toFixed(1) : 100}%, var(--run-first))`;

export class Plot {
  #view: View | undefined;
  /** Colour of each signal on show. A signal keeps its colour while shown. */
  #shown = new Map<string, number>();
  /** True once the reader has chosen signals: then we stop choosing for them. */
  #chosen = false;
  /** Placed by clicking. With an anchor, the two mark an interval. */
  #cursor: number | undefined;
  #anchor: number | undefined;
  #hover: number | undefined;
  #dragging = false;
  /** The axis last shown, even if a failed run has cleared the plot since. */
  #last: { axis: string; start: number; end: number } | undefined;
  #charts: Placed[] = [];
  /** The timing diagram, if that is wanted in place of the curves. */
  #timing: { rows: readonly Row[]; traces: ReadonlyMap<string, Trace> } | undefined;
  #levelY: (row: number, high: boolean) => number = () => 0;
  readonly #lines = svg("g");
  readonly #marks = svg("g");
  readonly #rows = new Map<string, HTMLElement>();
  /** With several runs: the one signal on show, if the reader or the drawing chose it. */
  #wanted = "";
  readonly #runs = new Map<number, HTMLElement>();

  constructor(readonly root: SVGSVGElement, readonly legend: HTMLElement, readonly key: HTMLElement, readonly readout: HTMLElement, readonly events: PlotEvents) {
    root.append(this.#lines, this.#marks);
    root.addEventListener("pointerdown", (e) => {
      if (!this.#view || e.button !== 0) return;
      root.setPointerCapture(e.pointerId);
      this.#dragging = true;
      this.#anchor = undefined;
      this.#cursor = this.#hover = this.#positionAt(e);
      this.#changed();
    });
    root.addEventListener("pointermove", (e) => {
      if (!this.#view || (e.pointerType === "touch" && !this.#dragging)) return;
      const t = this.#positionAt(e);
      if (t === this.#hover) return;
      if (this.#dragging && this.#view.bars) this.#cursor = t;
      else if (this.#dragging) {
        // Dragging measures from where it began to the pointer.
        this.#anchor ??= this.#cursor;
        this.#cursor = t;
      }
      this.#hover = t;
      this.#changed();
    });
    const release = () => {
      this.#dragging = false;
      if (this.#anchor === this.#cursor) this.#anchor = undefined;
    };
    root.addEventListener("pointerup", release);
    root.addEventListener("pointercancel", release);
    root.addEventListener("pointerleave", () => {
      if (this.#hover === undefined || this.#dragging) return;
      this.#hover = undefined;
      this.#changed();
    });
    root.addEventListener("keydown", (e) => this.#key(e));
    new ResizeObserver(() => this.#draw()).observe(root);
  }

  /** The place being looked at: under the pointer, or else at the cursor. */
  get position(): number {
    return this.#inside(this.#hover ?? this.#cursor ?? this.#view?.rest ?? 0);
  }
  /** Moves the cursor there. */
  set position(position: number) {
    this.#anchor = this.#hover = undefined;
    this.#cursor = this.#inside(position);
    this.#changed();
  }

  /** The signals on show, in the order of the list. */
  get signals(): readonly string[] { return (this.#view?.signals ?? []).filter((id) => this.#shown.has(id)); }

  get #start(): number { return this.#view?.positions[0] ?? 0; }
  get #end(): number { return this.#view?.positions.at(-1) ?? 0; }
  /** Bars need room at both ends of the axis. */
  get #room(): number { return this.#view?.bars ? 0.6 : 0; }
  #inside(position: number): number {
    const inside = Math.min(this.#end, Math.max(this.#start, position));
    return this.#view?.bars ? Math.round(inside) : inside;
  }

  /** Forgets choices that belonged to another circuit. */
  reset(): void {
    this.#shown.clear();
    this.#chosen = false;
    this.#cursor = this.#anchor = this.#hover = undefined;
  }

  /** signal: the one to show at first, and the only one with several runs. If there is no such signal, the most telling are shown. */
  show(view: View | undefined, signal = ""): void {
    if (view === this.#view && signal === this.#wanted) return;
    this.#wanted = signal;
    if (view) {
      // On another axis the old cursors would mean something else.
      const last = this.#last;
      if (view.positions.length === 0) return this.show(undefined);
      this.#last = { axis: view.axis, start: view.positions[0]!, end: view.positions.at(-1)! };
      if (last?.axis !== this.#last.axis || last.start !== this.#last.start || last.end !== this.#last.end) this.#cursor = this.#anchor = this.#hover = undefined;
      const ids = new Set(view.signals);
      for (const id of [...this.#shown.keys()]) if (!ids.has(id)) this.#shown.delete(id);
      if (!this.#chosen) this.#shown = new Map((ids.has(signal) ? [signal] : view.chosen).map((id, i) => [id, i + 1]));
    }
    this.#view = view;
    this.#buildLegend();
    this.#draw();
  }

  /** Shows the timing diagram instead of the curves, or the curves again. */
  showTiming(timing: { rows: readonly Row[]; traces: ReadonlyMap<string, Trace> } | undefined): void {
    if (timing?.traces === this.#timing?.traces && JSON.stringify(timing?.rows) === JSON.stringify(this.#timing?.rows)) return;
    this.#timing = timing;
    this.legend.hidden = timing !== undefined;
    this.root.style.minHeight = timing ? `${roomFor(timing.rows.length) + MARGIN.top + MARGIN.bottom}px` : "";
    this.#draw();
  }

  /** The curves without the cursor, and what their colours mean. */
  picture(): CurvesPicture {
    const view = this.#view, { family } = view ?? {}, entries: { colour: string; text: string }[] = [];
    if (view && family) {
      if (!family.tolerance) for (const { run } of family.runs) entries.push({ colour: runColour(run, family.labels.length), text: family.labels[run]! });
      else entries.push({ colour: "var(--ink)", text: `${this.#one} as drawn` }, { colour: "var(--trace-1)", text: `${family.runs.length - 1} with other values within the tolerance` });
      if (!family.tolerance) entries.unshift({ colour: "", text: this.#one });
    } else if (view && !this.#timing) for (const { curves } of this.#charts) for (const { id, colour } of curves) entries.push({ colour, text: id });
    return { image: this.#lines.cloneNode(true) as SVGElement, width: this.#width, height: this.root.clientHeight, entries };
  }

  /** With several runs: the signal on show. */
  get #one(): string {
    const view = this.#view!;
    return view.signals.includes(this.#wanted) ? this.#wanted : view.chosen[0]!;
  }

  #toggle(id: string): void {
    if (this.#view?.family) return this.events.signal(id);
    this.#chosen = true;
    if (!this.#shown.delete(id)) {
      const used = new Set(this.#shown.values());
      const free = Array.from({ length: COLOURS }, (_, i) => i + 1).find((c) => !used.has(c));
      if (free === undefined) return;
      this.#shown.set(id, free);
    }
    this.#updateLegend();
    this.#draw();
    this.events.moved();
  }

  // ---- Legend: every signal, with its value at the cursor

  #buildLegend(): void {
    this.#rows.clear();
    this.legend.replaceChildren(...(this.#view?.signals ?? []).map((id) => {
      const value = make("span", { className: "reading" });
      const button = make("button", { type: "button" }, make("i"), make("span", { textContent: id }), value);
      button.dataset.signal = id;
      button.addEventListener("click", () => this.#toggle(id));
      this.#rows.set(id, value);
      return button;
    }));
    this.#runs.clear();
    const family = this.#view?.family;
    this.key.hidden = !family;
    this.legend.classList.toggle("one", family !== undefined);
    this.key.replaceChildren(...(!family ? [] : family.tolerance ? [make("p")] : family.runs.map(({ run }) => {
      const value = make("span", { className: "reading" });
      const button = make("button", { type: "button", title: "Show this one on the drawing" }, make("i"), make("span", { textContent: family.labels[run]! }), value);
      button.dataset.run = String(run);
      button.setAttribute("aria-pressed", String(run === family.selected));
      button.querySelector("i")!.style.background = runColour(run, family.labels.length);
      button.addEventListener("click", () => this.events.run(run));
      this.#runs.set(run, value);
      return button;
    })));
    this.#updateLegend();
  }

  #updateLegend(): void {
    const { family } = this.#view ?? {};
    if (family) {
      for (const button of this.legend.querySelectorAll<HTMLButtonElement>("button")) {
        const on = button.dataset.signal === this.#one;
        button.setAttribute("aria-pressed", String(on));
        button.disabled = false;
        button.title = on ? "On show for every curve" : "Show this instead";
      }
      return;
    }
    const full = this.#shown.size >= COLOURS;
    for (const button of this.legend.querySelectorAll<HTMLButtonElement>("button")) {
      const colour = this.#shown.get(button.dataset.signal!);
      button.setAttribute("aria-pressed", String(colour !== undefined));
      button.disabled = colour === undefined && full;
      button.title = button.disabled ? `Up to ${COLOURS} curves fit. Hide one first.` : colour === undefined ? "Show" : "Hide";
      button.querySelector("i")!.style.background = colour === undefined ? "" : `var(--trace-${colour})`;
    }
  }

  // ---- Drawing

  #x(position: number): number {
    return this.#left + ((position - this.#start + this.#room) / (this.#end - this.#start + 2 * this.#room)) * (this.#width - this.#left - MARGIN.right);
  }
  get #left(): number { return this.#timing ? NAMES : MARGIN.left; }
  get #width(): number { return this.root.clientWidth; }

  #positionAt(e: PointerEvent): number {
    const inside = e.clientX - this.root.getBoundingClientRect().x - this.#left;
    return this.#inside(this.#start - this.#room + (this.#end - this.#start + 2 * this.#room) * (inside / (this.#width - this.#left - MARGIN.right)));
  }

  /** The curves of one chart that are on show. */
  #curvesOf(view: View, chart: Chart, index: number): Curve[] {
    const { family } = view, one = family && this.#one;
    if (!family || one === undefined)
      return [...chart.curves].filter(([id]) => this.#shown.has(id)).map(([id, values]) =>
        ({ id, values, positions: view.positions, colour: `var(--trace-${this.#shown.get(id)})` }));
    const curves = family.runs.flatMap(({ run, view: own }) => {
      const values = own.charts[index]?.curves.get(one);
      return values ? [{ id: one, values, positions: own.positions, run,
        colour: !family.tolerance ? runColour(run, family.labels.length) : run === family.selected ? "var(--ink)" : "var(--trace-1)" }] : [];
    });
    // The selected one on top.
    return curves.sort((a, b) => Number(a.run === family.selected) - Number(b.run === family.selected));
  }

  #layOut(view: View): void {
    const height = this.root.clientHeight - MARGIN.top - MARGIN.bottom;
    const groups = view.charts
      .map((chart, i) => ({ chart, curves: this.#curvesOf(view, chart, i) }))
      .filter(({ curves }) => curves.length > 0);
    const each = (height - MARGIN.between * (groups.length - 1)) / Math.max(1, groups.length);
    this.#charts = groups.map(({ chart, curves }, i) => {
      const ranges = curves.map(({ values }) => range(values)).filter(([low, high]) => low <= high); // some are all gaps
      let low = Math.min(...ranges.map((r) => r[0])), high = Math.max(...ranges.map((r) => r[1]));
      if (ranges.length === 0) low = high = 0;
      low = Math.max(low, high - chart.depth);
      // A flat line, or one that moves only by rounding, sits in the middle.
      const size = Math.max(Math.abs(low), Math.abs(high));
      if (view.bars) return { chart, curves, low: view.bars === "sizes" ? 0 : low - 6, high: high > 0 || view.bars === "decibels" ? high + 0.06 * Math.max(1e-300, Math.abs(high - (view.bars === "sizes" ? 0 : low - 6))) : 1, top: MARGIN.top + i * (each + MARGIN.between), height: each };
      const room = high - low > Math.max(1e-9 * size, chart.flat.below) ? 0.06 * (high - low) : chart.flat.room || size * 0.5 || 1;
      return { chart, curves, low: low - room, high: high + room, top: MARGIN.top + i * (each + MARGIN.between), height: each };
    });
  }

  #y({ top, height, low, high }: Placed, value: number): number {
    return top + height * Math.min(1, 1 - (value - low) / (high - low));
  }

  #draw(): void {
    this.#lines.replaceChildren();
    const view = this.#view;
    const width = this.#width;
    if (!view || width < 120 || this.root.clientHeight < 80) return void this.#marks.replaceChildren();
    this.root.setAttribute("viewBox", `0 0 ${width} ${this.root.clientHeight}`);
    const right = width - MARGIN.right;
    if (this.#timing) this.#charts = [];
    else this.#layOut(view);
    const text = (attributes: Record<string, string | number>, content: string) =>
      this.#lines.append(svg("text", { class: "tick", ...attributes }, content));

    const across = view.ticks((right - this.#left) / 90);
    if (this.#timing) this.#drawRows(across, right);
    this.#charts.forEach((placed) => {
      const { chart, top, height } = placed, bottom = top + height;
      for (const v of chart.ticks(placed.low, placed.high, height / 26)) {
        const y = this.#y(placed, v);
        this.#lines.append(svg("path", { class: v === 0 ? "rule zero" : "rule", d: `M${MARGIN.left} ${y}H${right}` }));
        text({ x: MARGIN.left - 7, y: y + 4, "text-anchor": "end" }, chart.label(v));
      }
      if (!view.bars) for (const { at } of across.labelled) this.#lines.append(svg("path", { class: "rule", d: `M${this.#x(at)} ${top}V${bottom}` }));
      for (const at of across.plain) this.#lines.append(svg("path", { class: "rule minor", d: `M${this.#x(at)} ${top}V${bottom}` }));
      text({ x: MARGIN.left, y: top - 7, class: "tick title" }, chart.title);
      if (view.bars) this.#drawBars(placed);
      else for (const { id, values, positions, colour, run } of placed.curves) {
        let drawing = false, d = "";
        for (const [p, v] of thin(positions, values, Math.round(right - MARGIN.left))) {
          const visible = !Number.isNaN(v);
          if (visible) d += `${drawing ? "L" : "M"}${this.#x(p).toFixed(2)} ${this.#y(placed, v).toFixed(2)}`;
          drawing = visible;
        }
        this.#lines.append(svg("path", { d, "data-trace": id, style: `stroke:${colour}`, ...(run !== undefined && { "data-run": run }),
          class: run === undefined ? "trace" : run === view.family!.selected ? "trace selected" : view.family!.tolerance ? "trace loose" : "trace" }));
      }
    });
    if (this.#timing) { /* drawn above */ } else if (this.#charts.length === 0) text({ x: MARGIN.left, y: MARGIN.top + 20 }, "Choose a voltage or current above to plot it.");
    else {
      const y = this.root.clientHeight - 7;
      for (const { at, label } of across.labelled) text({ x: Math.min(this.#x(at), right - 14), y, "text-anchor": "middle" }, label);
    }
    this.#drawMarks();
  }

  /** Those of one harmonic stand side by side, one for each signal. */
  #drawBars(placed: Placed): void {
    const { curves, top, height } = placed, bottom = top + height, slot = this.#x(1) - this.#x(0);
    const width = Math.max(1, Math.min(22, (0.78 * slot) / curves.length - 2)), all = curves.length * (width + 2) - 2;
    curves.forEach(({ id, values, positions, colour }, i) => positions.forEach((p, k) => {
      const v = values[k]!;
      if (Number.isNaN(v) || v <= placed.low) return;
      // The 4 px corners at the top shrink with bars that are thin or low.
      const x = this.#x(p) - all / 2 + i * (width + 2), y = Math.min(this.#y(placed, v), bottom - 1), r = Math.min(4, width / 2, bottom - y);
      this.#lines.append(svg("path", { class: "bar", "data-trace": id, "data-harmonic": p, style: `fill:${colour}`,
        d: `M${x.toFixed(2)} ${bottom}V${(y + r).toFixed(2)}q0 ${-r} ${r} ${-r}h${(width - 2 * r).toFixed(2)}q${r} 0 ${r} ${r}V${bottom}z` }));
    }));
  }

  #drawRows(across: ReturnType<View["ticks"]>, right: number): void {
    const { rows, traces } = this.#timing!, bottom = this.root.clientHeight - MARGIN.bottom;
    for (const { at, label } of across.labelled) this.#lines.append(svg("path", { class: "rule", d: `M${this.#x(at)} ${MARGIN.top}V${bottom}` }),
      svg("text", { class: "tick", x: Math.min(this.#x(at), right - 14), y: bottom + 17, "text-anchor": "middle" }, label));
    const { nodes, y } = drawTiming(rows, traces, { left: NAMES, right, top: MARGIN.top, height: bottom - MARGIN.top, from: this.#start, to: this.#end });
    this.#levelY = y;
    this.#lines.append(...nodes);
  }

  /** The cursor over the timing diagram, with 0 or 1 beside the name of each row. */
  #markRows(position: number, anchor: number | undefined): void {
    const { rows, traces } = this.#timing!, bottom = this.root.clientHeight - MARGIN.bottom;
    if (anchor !== undefined) {
      const [a, b] = [this.#x(anchor), this.#x(position)].sort((p, q) => p - q) as [number, number];
      this.#marks.append(svg("rect", { class: "interval", x: a, y: MARGIN.top, width: b - a, height: bottom - MARGIN.top }), svg("path", { class: "cursor", d: `M${this.#x(anchor)} ${MARGIN.top}V${bottom}` }));
    }
    this.#marks.append(svg("path", { class: "cursor", d: `M${this.#x(position)} ${MARGIN.top}V${bottom}` }));
    rows.forEach(({ pin, label }, i) => {
      const trace = traces.get(pin), high = trace && levelAt(trace, position);
      if (high !== undefined) this.#marks.append(svg("text", { class: `bit ${high ? "high" : "low"}`, "data-level": label, x: NAMES - 12, y: this.#levelY(i, false) - 1, "text-anchor": "middle" }, high ? "1" : "0"));
    });
  }

  #drawMarks(): void {
    this.#marks.replaceChildren();
    const view = this.#view;
    if (!view) return void (this.readout.textContent = "");
    const position = this.position, anchor = this.#anchor;
    if (this.#timing) this.#markRows(position, anchor);
    const first = this.#charts[0], last = this.#charts.at(-1);
    if (first && last && view.bars) {
      const slot = this.#x(1) - this.#x(0);
      this.#marks.append(svg("rect", { class: "interval", x: this.#x(position) - slot / 2, y: first.top, width: slot, height: last.top + last.height - first.top }));
    } else if (first && last) {
      const bottom = last.top + last.height;
      if (anchor !== undefined) {
        const [a, b] = [this.#x(anchor), this.#x(position)].sort((p, q) => p - q) as [number, number];
        this.#marks.append(
          svg("rect", { class: "interval", x: a, y: first.top, width: b - a, height: bottom - first.top }),
          svg("path", { class: "cursor", d: `M${this.#x(anchor)} ${first.top}V${bottom}` }));
      }
      this.#marks.append(svg("path", { class: "cursor", d: `M${this.#x(position)} ${first.top}V${bottom}` }));
      for (const placed of this.#charts) {
        const reach: [number, number] = [Infinity, -Infinity];
        for (const { values, positions, colour, run } of placed.curves) {
          const v = valueAt(positions, values, position);
          if (Number.isNaN(v)) continue;
          if (view.family?.tolerance && run !== view.family.selected) {
            reach[0] = Math.min(reach[0], v);
            reach[1] = Math.max(reach[1], v);
            continue;
          }
          if (reach[0] <= reach[1]) // how far the random runs spread, just behind the point
            this.#marks.append(svg("path", { class: "reach", d: `M${this.#x(position)} ${this.#y(placed, reach[0])}V${this.#y(placed, reach[1])}` }));
          this.#marks.append(svg("circle", { class: "point", r: 4, cx: this.#x(position), cy: this.#y(placed, v),
            style: `fill:${colour}` }));
        }
      }
    }
    const since = anchor === undefined || anchor === position ? undefined : anchor;
    const at = `At ${view.describe(position)}`;
    this.readout.textContent = since === undefined ? at : `${at}. Interval ${view.describeInterval(since, position)}`;
    if (view.family) this.#readRuns(view, view.family, position, since);
    else for (const [id, value] of this.#rows) value.textContent = view.reading(id, position, since);
    for (const [name, v] of Object.entries({ label: `${view.axis} cursor`, valuemin: this.#start, valuemax: this.#end, valuenow: position,
      valuetext: this.readout.textContent }))
      this.root.setAttribute(`aria-${name}`, String(v));
  }

  /** The signal on show, for every run. */
  #readRuns(view: View, family: NonNullable<View["family"]>, position: number, since: number | undefined): void {
    const one = this.#one;
    if (!family.tolerance) {
      for (const { run, view: own } of family.runs) this.#runs.get(run)!.textContent = (own.brief ?? own.reading)(one, position, since);
      return;
    }
    const spread = family.summary(one, position), text = this.key.firstElementChild;
    if (!text) return;
    const words = spread ? [["As drawn", view.reading(one, position)], ["lowest", spread.show(spread.low)], ["average", spread.show(spread.mean)], ["highest", spread.show(spread.high)]] : [];
    text.replaceChildren(...words.flatMap(([name, value]) => [make("span", { textContent: `${name} ` }, make("b", { textContent: value! })), " "]));
  }

  #changed(): void {
    this.#drawMarks();
    this.events.moved();
  }

  /** Arrow keys move the cursor. With Shift they measure from where it was. */
  #key(e: KeyboardEvent): void {
    if (!this.#view || e.ctrlKey || e.metaKey || e.altKey) return;
    const step = this.#view.bars ? 1 : (this.#end - this.#start) / 200;
    const now = this.position;
    const to = { ArrowLeft: now - step, ArrowRight: now + step, PageDown: now - (this.#view.bars ? 5 : 10) * step, PageUp: now + (this.#view.bars ? 5 : 10) * step, Home: this.#start, End: this.#end }[e.key];
    if (to === undefined) {
      if (e.key !== "Escape" || this.#anchor === undefined) return;
      this.#anchor = undefined;
    } else {
      this.#anchor = e.shiftKey && !this.#view.bars ? (this.#anchor ?? now) : undefined;
      this.#cursor = this.#inside(to);
      this.#hover = undefined;
    }
    e.preventDefault();
    e.stopPropagation();
    this.#changed();
  }
}
