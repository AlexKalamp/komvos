// Voltages and currents against time, with cursors. Voltages and currents get
// separate charts one above the other, because they share no scale.
import { engineering } from "../format";
import { type Signal, type Waves, range, thin, ticks, valueAt } from "../waves";
import { svg } from "./draw";
import { make } from "./panel";

const COLOURS = 8; // --trace-1 to --trace-8 in style.css
const MARGIN = { left: 58, right: 14, top: 20, bottom: 24, between: 30 };

export interface PlotEvents {
  /** The moment the reader is looking at has changed. */
  moved(): void;
}

interface Chart { signals: Signal[]; top: number; height: number; low: number; high: number }

export class Plot {
  #waves: Waves | undefined;
  /** Colour of each signal on show. A signal keeps its colour while shown. */
  #shown = new Map<string, number>();
  /** True once the reader has chosen signals: then we stop choosing for them. */
  #chosen = false;
  /** Placed by clicking. With an anchor, the two mark an interval. */
  #cursor: number | undefined;
  #anchor: number | undefined;
  #hover: number | undefined;
  #dragging = false;
  #charts: Chart[] = [];
  readonly #lines = svg("g");
  readonly #marks = svg("g");
  readonly #rows = new Map<string, { value: HTMLElement; signal: Signal; peak: number }>();

  constructor(readonly root: SVGSVGElement, readonly legend: HTMLElement, readonly readout: HTMLElement, readonly events: PlotEvents) {
    root.append(this.#lines, this.#marks);
    root.addEventListener("pointerdown", (e) => {
      if (!this.#waves || e.button !== 0) return;
      root.setPointerCapture(e.pointerId);
      this.#dragging = true;
      this.#anchor = undefined;
      this.#cursor = this.#hover = this.#timeAt(e);
      this.#changed();
    });
    root.addEventListener("pointermove", (e) => {
      if (!this.#waves || (e.pointerType === "touch" && !this.#dragging)) return;
      const t = this.#timeAt(e);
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

  /** The moment being looked at: under the pointer, or else at the cursor. */
  get time(): number {
    return Math.min(this.#hover ?? this.#cursor ?? Infinity, this.#end);
  }

  get #end(): number { return this.#waves?.times.at(-1) ?? 0; }

  /** Forgets choices that belonged to another circuit. */
  reset(): void {
    this.#shown.clear();
    this.#chosen = false;
    this.#cursor = this.#anchor = this.#hover = undefined;
  }

  show(waves: Waves | undefined): void {
    if (waves === this.#waves) return;
    const end = this.#end;
    this.#waves = waves;
    if (waves) {
      // Cursors past the end of a shorter run would be off the plot.
      if (this.#end !== end) this.#cursor = this.#anchor = this.#hover = undefined;
      const ids = new Set(waves.signals.map((s) => s.id));
      for (const id of [...this.#shown.keys()]) if (!ids.has(id)) this.#shown.delete(id);
      if (!this.#chosen) this.#choose(waves);
    }
    this.#buildLegend();
    this.#draw();
  }

  /** Up to four voltages, and the current of one capacitor or inductor. */
  #choose({ signals }: Waves): void {
    const wanted = signals.filter((s) => s.unit === "V").slice(0, 4);
    const current = signals.find((s) => /^I\([CL]/.test(s.id)) ?? signals.find((s) => s.unit === "A");
    if (current) wanted.push(current);
    this.#shown = new Map(wanted.map((s, i) => [s.id, i + 1]));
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
    this.legend.replaceChildren(...(this.#waves?.signals ?? []).map((signal) => {
      const value = make("span", { className: "reading" });
      const button = make("button", { type: "button" }, make("i"), make("span", { textContent: signal.id }), value);
      button.dataset.signal = signal.id;
      button.addEventListener("click", () => this.#toggle(signal.id));
      this.#rows.set(signal.id, { value, signal, peak: Math.max(...range(signal.values).map(Math.abs)) });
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

  #x(t: number): number {
    return MARGIN.left + (t / this.#end) * (this.#width - MARGIN.left - MARGIN.right);
  }
  get #width(): number { return this.root.clientWidth; }

  #timeAt(e: PointerEvent): number {
    const inside = e.clientX - this.root.getBoundingClientRect().x - MARGIN.left;
    return this.#end * Math.min(1, Math.max(0, inside / (this.#width - MARGIN.left - MARGIN.right)));
  }

  #layOut(waves: Waves): void {
    const height = this.root.clientHeight - MARGIN.top - MARGIN.bottom;
    const groups = (["V", "A"] as const)
      .map((unit) => waves.signals.filter((s) => s.unit === unit && this.#shown.has(s.id)))
      .filter((signals) => signals.length > 0);
    const each = (height - MARGIN.between * (groups.length - 1)) / Math.max(1, groups.length);
    this.#charts = groups.map((signals, i) => {
      const ranges = signals.map((s) => range(s.values));
      let low = Math.min(...ranges.map((r) => r[0])), high = Math.max(...ranges.map((r) => r[1]));
      // A flat line, or one that moves only by rounding, sits in the middle.
      const size = Math.max(Math.abs(low), Math.abs(high));
      const room = high - low > 1e-9 * size ? 0.06 * (high - low) : size * 0.5 || 1;
      low -= room;
      high += room;
      return { signals, low, high, top: MARGIN.top + i * (each + MARGIN.between), height: each };
    });
  }

  #y(chart: Chart, value: number): number {
    return chart.top + chart.height * (1 - (value - chart.low) / (chart.high - chart.low));
  }

  #draw(): void {
    this.#lines.replaceChildren();
    const waves = this.#waves;
    const width = this.#width;
    if (!waves || width < 120 || this.root.clientHeight < 80) return void this.#marks.replaceChildren();
    this.root.setAttribute("viewBox", `0 0 ${width} ${this.root.clientHeight}`);
    this.#layOut(waves);
    const right = width - MARGIN.right, end = this.#end;
    const text = (attributes: Record<string, string | number>, content: string) =>
      this.#lines.append(svg("text", { class: "tick", ...attributes }, content));

    const timeTicks = ticks(0, end, (right - MARGIN.left) / 90);
    this.#charts.forEach((chart) => {
      const bottom = chart.top + chart.height;
      for (const v of ticks(chart.low, chart.high, chart.height / 26)) {
        const y = this.#y(chart, v);
        this.#lines.append(svg("path", { class: v === 0 ? "rule zero" : "rule", d: `M${MARGIN.left} ${y}H${right}` }));
        text({ x: MARGIN.left - 7, y: y + 4, "text-anchor": "end" }, engineering(v, chart.signals[0]!.unit, 4));
      }
      for (const t of timeTicks) this.#lines.append(svg("path", { class: "rule", d: `M${this.#x(t)} ${chart.top}V${bottom}` }));
      text({ x: MARGIN.left, y: chart.top - 7, class: "tick title" }, chart.signals[0]!.unit === "V" ? "Voltage" : "Current");
      for (const { id, values } of chart.signals) {
        const points = thin(waves.times, values, Math.round(right - MARGIN.left));
        const d = points.map(([t, v], i) => `${i ? "L" : "M"}${this.#x(t).toFixed(2)} ${this.#y(chart, v).toFixed(2)}`).join("");
        this.#lines.append(svg("path", { class: "trace", d, "data-trace": id, style: `stroke:var(--trace-${this.#shown.get(id)})` }));
      }
    });
    if (this.#charts.length === 0) text({ x: MARGIN.left, y: MARGIN.top + 20 }, "Choose a voltage or current above to plot it.");
    else {
      const y = this.root.clientHeight - 7;
      for (const t of timeTicks) text({ x: Math.min(this.#x(t), right - 14), y, "text-anchor": "middle" }, engineering(t, "s", 4));
    }
    this.#drawMarks();
  }

  #drawMarks(): void {
    this.#marks.replaceChildren();
    const waves = this.#waves;
    if (!waves) return void (this.readout.textContent = "");
    const time = this.time, anchor = this.#anchor;
    const first = this.#charts[0], last = this.#charts.at(-1);
    if (first && last) {
      const bottom = last.top + last.height;
      if (anchor !== undefined) {
        const [a, b] = [this.#x(anchor), this.#x(time)].sort((p, q) => p - q) as [number, number];
        this.#marks.append(
          svg("rect", { class: "interval", x: a, y: first.top, width: b - a, height: bottom - first.top }),
          svg("path", { class: "cursor", d: `M${this.#x(anchor)} ${first.top}V${bottom}` }));
      }
      this.#marks.append(svg("path", { class: "cursor", d: `M${this.#x(time)} ${first.top}V${bottom}` }));
      for (const chart of this.#charts)
        for (const { id, values } of chart.signals)
          this.#marks.append(svg("circle", { class: "point", r: 4, cx: this.#x(time), cy: this.#y(chart, valueAt(waves.times, values, time)),
            style: `fill:var(--trace-${this.#shown.get(id)})` }));
    }
    const span = anchor === undefined ? 0 : Math.abs(time - anchor);
    const at = `At ${engineering(time, "s", 4)}`;
    this.readout.textContent = span > 0 ? `${at}. Interval ${engineering(span, "s", 4)}, or ${engineering(1 / span, "Hz", 4)}` : at;
    for (const { value, signal, peak } of this.#rows.values()) {
      // A sine never crosses exactly zero: sin(6π) is about 1e-15 in a computer.
      const clean = (v: number) => (Math.abs(v) < 1e-12 * peak ? 0 : v);
      const now = clean(valueAt(waves.times, signal.values, time));
      const change = span > 0 ? clean(now - valueAt(waves.times, signal.values, anchor!)) : undefined;
      value.textContent = engineering(now, signal.unit, 4) +
        (change === undefined ? "" : ` (${change > 0 ? "+" : ""}${engineering(change, signal.unit, 4)})`);
    }
    for (const [name, v] of Object.entries({ valuemin: 0, valuemax: this.#end, valuenow: time, valuetext: this.readout.textContent }))
      this.root.setAttribute(`aria-${name}`, String(v));
  }

  #changed(): void {
    this.#drawMarks();
    this.events.moved();
  }

  /** Arrow keys move the cursor. With Shift they measure from where it was. */
  #key(e: KeyboardEvent): void {
    if (!this.#waves || e.ctrlKey || e.metaKey || e.altKey) return;
    const step = this.#end / 200;
    const now = this.time;
    const to = { ArrowLeft: now - step, ArrowRight: now + step, PageDown: now - 10 * step, PageUp: now + 10 * step, Home: 0, End: this.#end }[e.key];
    if (to === undefined) {
      if (e.key !== "Escape" || this.#anchor === undefined) return;
      this.#anchor = undefined;
    } else {
      this.#anchor = e.shiftKey ? (this.#anchor ?? now) : undefined;
      this.#cursor = Math.min(this.#end, Math.max(0, to));
      this.#hover = undefined;
    }
    e.preventDefault();
    e.stopPropagation();
    this.#changed();
  }
}
