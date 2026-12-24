// Curves against time or frequency, with cursors. Voltages, currents and phases
// get separate charts one above the other, because they share no scale.
import { type Chart, type Numbers, type View, range, thin, valueAt } from "../waves";
import { svg } from "./draw";
import { make } from "./panel";

const COLOURS = 8; // --trace-1 to --trace-8 in style.css
const MARGIN = { left: 58, right: 14, top: 20, bottom: 24, between: 30 };

export interface PlotEvents {
  /** The place the reader is looking at has changed. */
  moved(): void;
}

interface Placed { chart: Chart; curves: [id: string, values: Numbers][]; top: number; height: number; low: number; high: number }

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
  readonly #lines = svg("g");
  readonly #marks = svg("g");
  readonly #rows = new Map<string, HTMLElement>();

  constructor(readonly root: SVGSVGElement, readonly legend: HTMLElement, readonly readout: HTMLElement, readonly events: PlotEvents) {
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
      if (this.#dragging) {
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

  get #start(): number { return this.#view?.positions[0] ?? 0; }
  get #end(): number { return this.#view?.positions.at(-1) ?? 0; }
  #inside(position: number): number { return Math.min(this.#end, Math.max(this.#start, position)); }

  /** Forgets choices that belonged to another circuit. */
  reset(): void {
    this.#shown.clear();
    this.#chosen = false;
    this.#cursor = this.#anchor = this.#hover = undefined;
  }

  show(view: View | undefined): void {
    if (view === this.#view) return;
    if (view) {
      // On another axis the old cursors would mean something else.
      const last = this.#last;
      this.#last = { axis: view.axis, start: view.positions[0]!, end: view.positions.at(-1)! };
      if (last?.axis !== this.#last.axis || last.start !== this.#last.start || last.end !== this.#last.end) this.#cursor = this.#anchor = this.#hover = undefined;
      const ids = new Set(view.signals);
      for (const id of [...this.#shown.keys()]) if (!ids.has(id)) this.#shown.delete(id);
      if (!this.#chosen) this.#shown = new Map(view.chosen.map((id, i) => [id, i + 1]));
    }
    this.#view = view;
    this.#buildLegend();
    this.#draw();
  }

  #toggle(id: string): void {
    this.#chosen = true;
    if (!this.#shown.delete(id)) {
      const used = new Set(this.#shown.values());
      const free = Array.from({ length: COLOURS }, (_, i) => i + 1).find((c) => !used.has(c));
      if (free === undefined) return;
      this.#shown.set(id, free);
    }
    this.#updateLegend();
    this.#draw();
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
    this.#updateLegend();
  }

  #updateLegend(): void {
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
    return MARGIN.left + ((position - this.#start) / (this.#end - this.#start)) * (this.#width - MARGIN.left - MARGIN.right);
  }
  get #width(): number { return this.root.clientWidth; }

  #positionAt(e: PointerEvent): number {
    const inside = e.clientX - this.root.getBoundingClientRect().x - MARGIN.left;
    return this.#inside(this.#start + (this.#end - this.#start) * (inside / (this.#width - MARGIN.left - MARGIN.right)));
  }

  #layOut(view: View): void {
    const height = this.root.clientHeight - MARGIN.top - MARGIN.bottom;
    const groups = view.charts
      .map((chart) => ({ chart, curves: [...chart.curves].filter(([id]) => this.#shown.has(id)) }))
      .filter(({ curves }) => curves.length > 0);
    const each = (height - MARGIN.between * (groups.length - 1)) / Math.max(1, groups.length);
    this.#charts = groups.map(({ chart, curves }, i) => {
      const ranges = curves.map(([, values]) => range(values)).filter(([low, high]) => low <= high); // some are all gaps
      let low = Math.min(...ranges.map((r) => r[0])), high = Math.max(...ranges.map((r) => r[1]));
      if (ranges.length === 0) low = high = 0;
      low = Math.max(low, high - chart.depth);
      // A flat line, or one that moves only by rounding, sits in the middle.
      const size = Math.max(Math.abs(low), Math.abs(high));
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
    this.#layOut(view);
    const right = width - MARGIN.right;
    const text = (attributes: Record<string, string | number>, content: string) =>
      this.#lines.append(svg("text", { class: "tick", ...attributes }, content));

    const across = view.ticks((right - MARGIN.left) / 90);
    this.#charts.forEach((placed) => {
      const { chart, top, height } = placed, bottom = top + height;
      for (const v of chart.ticks(placed.low, placed.high, height / 26)) {
        const y = this.#y(placed, v);
        this.#lines.append(svg("path", { class: v === 0 ? "rule zero" : "rule", d: `M${MARGIN.left} ${y}H${right}` }));
        text({ x: MARGIN.left - 7, y: y + 4, "text-anchor": "end" }, chart.label(v));
      }
      for (const { at } of across.labelled) this.#lines.append(svg("path", { class: "rule", d: `M${this.#x(at)} ${top}V${bottom}` }));
      for (const at of across.plain) this.#lines.append(svg("path", { class: "rule minor", d: `M${this.#x(at)} ${top}V${bottom}` }));
      text({ x: MARGIN.left, y: top - 7, class: "tick title" }, chart.title);
      for (const [id, values] of placed.curves) {
        let drawing = false, d = "";
        for (const [p, v] of thin(view.positions, values, Math.round(right - MARGIN.left))) {
          const visible = !Number.isNaN(v);
          if (visible) d += `${drawing ? "L" : "M"}${this.#x(p).toFixed(2)} ${this.#y(placed, v).toFixed(2)}`;
          drawing = visible;
        }
        this.#lines.append(svg("path", { class: "trace", d, "data-trace": id, style: `stroke:var(--trace-${this.#shown.get(id)})` }));
      }
    });
    if (this.#charts.length === 0) text({ x: MARGIN.left, y: MARGIN.top + 20 }, "Choose a voltage or current above to plot it.");
    else {
      const y = this.root.clientHeight - 7;
      for (const { at, label } of across.labelled) text({ x: Math.min(this.#x(at), right - 14), y, "text-anchor": "middle" }, label);
    }
    this.#drawMarks();
  }

  #drawMarks(): void {
    this.#marks.replaceChildren();
    const view = this.#view;
    if (!view) return void (this.readout.textContent = "");
    const position = this.position, anchor = this.#anchor;
    const first = this.#charts[0], last = this.#charts.at(-1);
    if (first && last) {
      const bottom = last.top + last.height;
      if (anchor !== undefined) {
        const [a, b] = [this.#x(anchor), this.#x(position)].sort((p, q) => p - q) as [number, number];
        this.#marks.append(
          svg("rect", { class: "interval", x: a, y: first.top, width: b - a, height: bottom - first.top }),
          svg("path", { class: "cursor", d: `M${this.#x(anchor)} ${first.top}V${bottom}` }));
      }
      this.#marks.append(svg("path", { class: "cursor", d: `M${this.#x(position)} ${first.top}V${bottom}` }));
      for (const placed of this.#charts)
        for (const [id, values] of placed.curves) {
          const v = valueAt(view.positions, values, position);
          if (!Number.isNaN(v))
            this.#marks.append(svg("circle", { class: "point", r: 4, cx: this.#x(position), cy: this.#y(placed, v),
              style: `fill:var(--trace-${this.#shown.get(id)})` }));
        }
    }
    const since = anchor === undefined || anchor === position ? undefined : anchor;
    const at = `At ${view.describe(position)}`;
    this.readout.textContent = since === undefined ? at : `${at}. Interval ${view.describeInterval(since, position)}`;
    for (const [id, value] of this.#rows) value.textContent = view.reading(id, position, since);
    for (const [name, v] of Object.entries({ label: `${view.axis} cursor`, valuemin: this.#start, valuemax: this.#end, valuenow: position,
      valuetext: this.readout.textContent }))
      this.root.setAttribute(`aria-${name}`, String(v));
  }

  #changed(): void {
    this.#drawMarks();
    this.events.moved();
  }

  /** Arrow keys move the cursor. With Shift they measure from where it was. */
  #key(e: KeyboardEvent): void {
    if (!this.#view || e.ctrlKey || e.metaKey || e.altKey) return;
    const step = (this.#end - this.#start) / 200;
    const now = this.position;
    const to = { ArrowLeft: now - step, ArrowRight: now + step, PageDown: now - 10 * step, PageUp: now + 10 * step, Home: this.#start, End: this.#end }[e.key];
    if (to === undefined) {
      if (e.key !== "Escape" || this.#anchor === undefined) return;
      this.#anchor = undefined;
    } else {
      this.#anchor = e.shiftKey ? (this.#anchor ?? now) : undefined;
      this.#cursor = this.#inside(to);
      this.#hover = undefined;
    }
    e.preventDefault();
    e.stopPropagation();
    this.#changed();
  }
}
