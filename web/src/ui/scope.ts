// The instruments of a live run: the oscilloscope's screen and settings, and the meters.
import type { CurvesPicture } from "./picture";
import { parseValue, tidyValue } from "../circuit/value";
import { engineering } from "../format";
import { type Meter, type Oscilloscope, meterRows, readMeter } from "../live/bench";
import { CHANNELS, type ClipName, type Instruments, NO_INSTRUMENTS } from "../live/instruments";
import { type Measured, type Scale, fitScale, measure, stepBy, triggered } from "../live/measure";
import type { LiveRun } from "../live/run";
import { type Numbers, indexAt, levelAt, thin, valueAt } from "../waves";
import { svg } from "./draw";
import { make } from "./panel";
import { NAMES, type Row, drawTiming, roomFor } from "./timing";

const SQUARES = { across: 10, up: 8 };
/** Settings of real oscilloscopes: 1, 2 or 5 times a power of ten. */
const ladder = (from: number, count: number): number[] => Array.from({ length: count }, (_, i) => stepBy(from, i));
const SECONDS = ladder(1e-9, 31), VOLTS = ladder(1e-3, 19);
/** The speed slider goes this many steps to either side of the site's choice. */
const SLOWER = 9, FASTER = 9;
/** Numbers that change faster than this, in milliseconds, cannot be read. */
const READABLE = 250;

const find = <T extends Element>(selector: string): T => document.querySelector<T>(selector)!;

export interface Bench {
  readonly scopes: readonly Oscilloscope[];
  readonly meters: readonly Meter[];
  readonly settings: Instruments;
  /** The rows of the timing diagram, if that is wanted on the screen. */
  readonly timing?: readonly Row[];
}

export interface ScopeEvents {
  set(change: Partial<Instruments>, group?: string): void;
  /** The reader wants to put this somewhere with the next click. */
  pick(name: ClipName): void;
  remove(name: ClipName): void;
  /** The moment being looked at has changed. */
  moved(): void;
}

export class Scope {
  #bench: Bench = { scopes: [], meters: [], settings: NO_INSTRUMENTS };
  /** The oscilloscope on the screen, by name. */
  #chosen = "";
  #scales: (Scale | undefined)[] = [];
  #measured: (Measured | undefined)[] = [];
  #readings = new Map<string, Measured | undefined>();
  #measuredAt = -Infinity;
  /** While paused: the end of the stretch on the screen, and the cursor. */
  #end: number | undefined;
  #cursor: number | undefined;
  #start = 0;
  #size = "";
  #shape = "";
  #last: { rows: HTMLElement[]; meters: Map<string, HTMLElement> } = { rows: [], meters: new Map() };
  readonly #grid = svg("g");
  readonly #traces = svg("g");
  readonly #screen = find<SVGSVGElement>("#screen");
  readonly #pause = find<HTMLButtonElement>("#pause");
  readonly #speed = find<HTMLInputElement>("#speed");
  readonly #speedText = find<HTMLElement>("#speed-text");
  readonly #seconds = find<HTMLSelectElement>("#seconds");
  readonly #which = find<HTMLSelectElement>("#which-scope");
  readonly #trigger = find<HTMLSelectElement>("#trigger");
  readonly #source = find<HTMLSelectElement>("#trigger-source");
  readonly #level = find<HTMLInputElement>("#trigger-level");
  readonly #clock = find<HTMLElement>("#clock");
  readonly #look = find<HTMLInputElement>("#look");
  readonly #lookBox = find<HTMLElement>("#look-back");
  readonly #channels = find<HTMLElement>("#channels");

  constructor(readonly root: HTMLElement, readonly run: LiveRun, readonly events: ScopeEvents) {
    this.#screen.append(this.#grid, this.#traces);
    this.#seconds.append(make("option", { value: "" }), ...SECONDS.map((s) => make("option", { value: String(s), textContent: engineering(s, "s", 3) })));
    this.#pause.addEventListener("click", () => this.pause(!run.paused));
    this.#speed.min = String(-SLOWER);
    this.#speed.max = String(FASTER);
    this.#speed.addEventListener("input", () => {
      run.speed = stepBy(run.automaticSpeed, Number(this.#speed.value));
      this.show();
    });
    this.#seconds.addEventListener("change", () => events.set({ seconds: this.#seconds.value }));
    this.#which.addEventListener("change", () => this.choose(this.#which.value));
    this.#trigger.addEventListener("change", () => events.set({ trigger: this.#trigger.value as Instruments["trigger"] }));
    this.#source.addEventListener("change", () => events.set({ source: Number(this.#source.value) }));
    this.#level.addEventListener("input", () => {
      const level = tidyValue(this.#level.value), bad = level !== "" && parseValue(level) === undefined;
      this.#level.setAttribute("aria-invalid", String(bad));
      if (!bad) events.set({ level }, "level");
    });
    this.#level.addEventListener("keydown", (e) => (e.key === "Enter" || e.key === "Escape") && this.#level.blur());
    this.#look.addEventListener("input", () => {
      this.#end = Number(this.#look.value);
      this.#cursor = undefined;
      this.#moved();
    });
    this.#screen.addEventListener("pointermove", (e) => (e.pointerType !== "touch" || e.buttons > 0) && this.#point(e));
    this.#screen.addEventListener("pointerdown", (e) => this.#point(e));
    this.#screen.addEventListener("pointerleave", (e) => {
      if (e.pointerType === "touch" || this.#cursor === undefined) return;
      this.#cursor = undefined;
      this.#moved();
    });
    this.#screen.addEventListener("keydown", (e) => {
      const step = { ArrowLeft: -1, ArrowRight: 1, PageDown: -10, PageUp: 10 }[e.key];
      if (step === undefined || !run.paused) return;
      e.preventDefault();
      e.stopPropagation();
      this.#cursor = this.#inside(this.moment + (step * run.width) / 200);
      this.#moved();
    });
    new ResizeObserver(() => this.draw()).observe(this.#screen);
  }

  /** Forgets what belonged to another circuit. */
  reset(): void {
    this.#chosen = "";
    this.#end = this.#cursor = undefined;
    this.#restarted();
  }

  #restarted(): void {
    this.#scales = [];
    this.#measured = [];
    this.#readings.clear();
    this.#measuredAt = -Infinity;
  }

  /** Puts another oscilloscope on the screen, if there is one of this name. */
  choose(name: string): void {
    if (name === this.#chosen || !this.#bench.scopes.some((s) => s.name === name)) return;
    this.#chosen = name;
    this.#restarted();
    this.show();
  }

  pause(paused: boolean): void {
    this.run.pause(paused);
    this.#end = this.#cursor = undefined;
    this.#moved();
  }

  /** The moment that the drawing should show. */
  get moment(): number {
    if (!this.run.paused) return this.run.now;
    return this.#cursor ?? Math.min(this.#viewEnd, this.#start + this.run.width);
  }
  get #viewEnd(): number { return this.run.paused ? this.#end ?? this.run.now : this.run.now; }
  #inside(time: number): number { return Math.min(this.#viewEnd, this.#start + this.run.width, Math.max(this.#start, this.run.past.start, time)); }

  #point(e: PointerEvent): void {
    if (!this.run.paused) return;
    const box = this.#screen.getBoundingClientRect();
    const left = this.#bench.timing ? NAMES : 0;
    this.#cursor = this.#inside(this.#start + ((e.clientX - box.x - left) / (box.width - left)) * this.run.width);
    this.#moved();
  }

  #moved(): void {
    this.show();
    this.events.moved();
  }

  /** What each meter says now, by name. */
  reading(name: string): Measured | undefined { return this.#readings.get(name); }

  get #scope(): Oscilloscope | undefined { return this.#bench.scopes.find((s) => s.name === this.#chosen) ?? this.#bench.scopes[0]; }

  /** Call after any change to the circuit, the settings or the run. */
  show(bench = this.#bench): void {
    this.#bench = bench;
    const { run } = this, { settings, scopes, meters } = bench, scope = this.#scope;
    this.#pause.textContent = run.paused ? "Resume" : "Pause";
    this.#pause.disabled = run.over && !run.paused;
    const speed = run.speed;
    if (speed > 0) {
      if (document.activeElement !== this.#speed) this.#speed.value = String(Math.round(3 * Math.log10(speed / run.automaticSpeed)));
      this.#speedText.textContent = (speed === 1 ? "real time" : `1 s here is ${engineering(speed, "s", 3)} in the circuit`) +
        (run.share < 0.9 && !run.paused ? `, but this device manages ${engineering(speed * run.share, "s", 2)}` : "");
      this.#speed.setAttribute("aria-valuetext", this.#speedText.textContent);
    }
    this.#seconds.options[0]!.textContent = run.width > 0 && settings.seconds === "" ? `${engineering(run.width / SQUARES.across, "s", 3)}, auto` : "auto";
    choose(this.#seconds, settings.seconds, "s");
    this.#which.parentElement!.hidden = scopes.length < 2;
    fill(this.#which, scopes.map(({ name }) => [name, name || "clip-on probes"]));
    this.#which.value = scope?.name ?? "";
    this.#trigger.value = settings.trigger;
    for (const node of this.root.querySelectorAll<HTMLElement>("[data-trigger]")) node.hidden = settings.trigger === "off";
    fill(this.#source, (scope?.nets ?? []).flatMap((net, i) => net === undefined ? [] : [[String(i), `channel ${i + 1}`] as const]));
    this.#source.value = String(settings.source);
    if (document.activeElement !== this.#level) this.#level.value = settings.level;
    // Its room stays, or the screen would change its height with every pause.
    this.#lookBox.style.visibility = run.paused ? "visible" : "hidden";
    if (run.paused) {
      const { start } = run.past;
      Object.assign(this.#look, { min: String(Math.min(run.now, start + run.width)), max: String(run.now), step: "any" });
      if (document.activeElement !== this.#look) this.#look.value = String(this.#viewEnd);
    }
    this.#build(scope, meters, settings);
    this.#measuredAt = -Infinity;
    this.draw();
  }

  /** The list beside the screen. Built again only when it holds other things, so that open menus stay open. */
  #build(scope: Oscilloscope | undefined, meters: readonly Meter[], settings: Instruments): void {
    const nets = scope?.nets ?? [], shape = JSON.stringify([scope?.name, nets, meters.map(({ name, what }) => [name, what])]);
    if (shape !== this.#shape) {
      this.#shape = shape;
      const clips = scope?.name === "", used = nets.filter((n) => n !== undefined).length;
      const small = (textContent: string, title: string, act: () => void) => {
        const button = make("button", { type: "button", textContent, title, ariaLabel: title });
        button.addEventListener("click", act);
        return button;
      };
      this.#last = { rows: [], meters: new Map() };
      const channels = nets.flatMap((net, i) => {
        if (net === undefined) return [];
        const volts = make("select", { ariaLabel: `Volts per square, channel ${i + 1}` }, make("option", { value: "" }), ...VOLTS.map((v) => make("option", { value: String(v), textContent: engineering(v, "V", 3) })));
        volts.addEventListener("change", () => this.events.set({ volts: this.#bench.settings.volts.map((v, k) => (k === i ? volts.value : v)) }));
        const numbers = make("p", { className: "numbers" }), name: ClipName = `probe-${i as 0 | 1 | 2 | 3}`;
        const row = make("div", { className: "channel" }, make("div", { className: "head" }, make("b", { textContent: String(i + 1) }), make("strong", { textContent: net === "0" ? "ground" : `V(${net})` }),
          make("label", {}, volts, " per square"), ...(clips ? [small("Move", `Move probe ${i + 1}`, () => this.events.pick(name)), small("×", `Take off probe ${i + 1}`, () => this.events.remove(name))] : [])), numbers);
        row.dataset.channel = String(i);
        row.querySelector("b")!.style.borderColor = `var(--trace-${i + 1})`;
        this.#last.rows.push(row);
        return [row];
      });
      const boxes = meters.map(({ name, what, clip }) => {
        const numbers = make("p", { className: "numbers" });
        this.#last.meters.set(name, numbers);
        const box = make("div", { className: "meter" }, make("div", { className: "head" }, make("strong", { textContent: name }), make("span", { textContent: what }),
          ...(clip ? [small("Move", `Move the ${name.toLowerCase()}`, () => this.events.pick(clip)), small("×", `Take off the ${name.toLowerCase()}`, () => this.events.remove(clip))] : [])), numbers);
        box.dataset.meter = name;
        return box;
      });
      const add = make("p", { className: "add" }, ...(clips && used < CHANNELS ? [small("Add a probe", "Clip another probe to the oscilloscope", () => this.events.pick(`probe-${nets.indexOf(undefined) as 0}`))] : []),
        ...(meters.some((m) => m.clip === "red") ? [] : [small("Voltmeter", "Clip on a voltmeter", () => this.events.pick("red"))]),
        ...(meters.some((m) => m.clip === "clamp") ? [] : [small("Ammeter", "Clip an ammeter to a part", () => this.events.pick("clamp"))]));
      this.#channels.replaceChildren(...channels, ...boxes, add);
    }
    for (const row of this.#last.rows) choose(row.querySelector("select")!, settings.volts[Number(row.dataset.channel)] ?? "", "V");
  }

  // ---- The screen

  /** The screen as it is now, with its scales in words. */
  picture(): CurvesPicture {
    const { clientWidth: width, clientHeight: height } = this.#screen, { timing } = this.#bench;
    const frame = svg("rect", { class: "w thin", x: 1, y: 1, width: width - 2, height: height - 2, style: "stroke:var(--line)" });
    const entries = [{ colour: "", text: `${engineering(this.run.width / SQUARES.across, "s", 3)} per square` }];
    if (!timing) this.#scope?.nets.forEach((net, i) => {
      const per = this.#scales[i]?.per;
      if (net !== undefined && per !== undefined) entries.push({ colour: `var(--trace-${i + 1})`, text: `${i + 1}: ${net === "0" ? "ground" : `V(${net})`}, ${engineering(per, "V", 3)} per square` });
    });
    return { image: svg("g", {}, frame, this.#grid.cloneNode(true), this.#traces.cloneNode(true)), width, height, entries };
  }

  draw(): void {
    const { run } = this, { width: w, height: h } = this.#screen.getBoundingClientRect(), { settings } = this.#bench, scope = this.#scope;
    if (w < 40 || h < 40 || !scope) return;
    const { timing } = this.#bench, left = timing ? NAMES : 0;
    this.#screen.style.minHeight = timing ? `${roomFor(timing.length) + 12}px` : "";
    if (this.#size !== `${w} ${h} ${left}`) {
      this.#size = `${w} ${h} ${left}`;
      this.#screen.setAttribute("viewBox", `0 0 ${w} ${h}`);
      const line = (d: string, middle: boolean) => svg("path", { class: middle ? "rule zero" : "rule", d });
      this.#grid.replaceChildren(...Array.from({ length: SQUARES.across - 1 }, (_, i) => line(`M${left + ((i + 1) * (w - left)) / SQUARES.across} 0V${h}`, !timing && i + 1 === SQUARES.across / 2)),
        ...Array.from({ length: timing ? 0 : SQUARES.up - 1 }, (_, i) => line(`M0 ${((i + 1) * h) / SQUARES.up}H${w}`, i + 1 === SQUARES.up / 2)));
    }
    if (run.width === 0 || run.past.length === 0) return void this.#traces.replaceChildren();
    const { times } = run.past, end = this.#viewEnd, waves = scope.nets.map((net) => (net === undefined ? undefined : run.past.signal(`V(${net})`)));
    const watched = waves[settings.source];
    const held = settings.trigger !== "off" && watched
      ? triggered(times, watched, { rising: settings.trigger === "rising", level: parseValue(settings.level) }, end, run.width) : undefined;
    this.#start = held ?? Math.max(0, end - run.width);
    const from = this.#start, to = Math.min(end, from + run.width);
    this.#measure(waves, from, to, end);

    const nodes: SVGElement[] = [], x = (t: number) => left + ((t - from) / run.width) * (w - left);
    const moment = this.moment;
    if (timing) {
      const { nodes: rows, y } = drawTiming(timing, run.past.traces, { left, right: w, top: 6, height: h - 12, from, to: from + run.width, until: to });
      nodes.push(...rows, ...timing.flatMap(({ pin, label }, i) => {
        const trace = run.past.traces.get(pin), high = trace && levelAt(trace, moment);
        return high === undefined ? [] : [svg("text", { class: `bit ${high ? "high" : "low"}`, "data-level": label, x: NAMES - 12, y: y(i, false) - 1, "text-anchor": "middle" }, high ? "1" : "0")];
      }));
    } else waves.forEach((values, i) => {
      const scale = this.#scales[i];
      if (!values || !scale) return;
      const y = (v: number) => h * (0.5 - (v / scale.per + scale.zero) / SQUARES.up), colour = `var(--trace-${i + 1})`;
      const a = indexAt(times, from), b = indexAt(times, to) + 1;
      const points: [number, number][] = [[from, valueAt(times, values, from)], ...thin(times.subarray(a + 1, b), values.subarray(a + 1, b), Math.round(w)), [to, valueAt(times, values, to)]];
      nodes.push(svg("path", { class: "trace", "data-trace": i, style: `stroke:${colour}`, d: points.map(([t, v], k) => `${k ? "L" : "M"}${x(t).toFixed(1)} ${Math.min(9 * h, Math.max(-9 * h, y(v))).toFixed(1)}`).join("") }));
      const zero = y(0);
      if (zero >= 0 && zero <= h) nodes.push(svg("path", { class: "zero-mark", style: `fill:${colour}`, d: `M0 ${zero - 6}L9 ${zero}L0 ${zero + 6}z` }), svg("text", { class: "tick", x: 12 + 9 * i, y: zero + 4 }, String(i + 1)));
      if (run.paused) nodes.push(svg("circle", { class: "point", r: 4, cx: x(moment), cy: y(valueAt(times, values, moment)), style: `fill:${colour}` }));
    });
    if (run.paused) nodes.push(svg("path", { class: "cursor", d: `M${x(moment)} 0V${h}` }));
    if (settings.trigger !== "off" && held === undefined) nodes.push(svg("text", { class: "tick", x: w - 8, y: 16, "text-anchor": "end" }, "Not triggered: the wave does not cross that level"));
    this.#traces.replaceChildren(...nodes);
  }

  /** Works out the numbers, a few times a second, and the scales from them. */
  #measure(waves: readonly (Numbers | undefined)[], from: number, to: number, end: number): void {
    const { run } = this, at = performance.now();
    if (at - this.#measuredAt < READABLE) return;
    this.#measuredAt = at;
    const { times } = run.past, { settings, meters } = this.#bench;
    this.#clock.textContent = run.paused ? `At ${engineering(this.moment, "s", 4)}` : `${engineering(run.now, "s", 3)} so far`;
    waves.forEach((values, i) => {
      const seen = values && measure(times, values, from, to);
      this.#measured[i] = seen;
      // The scale also looks at what has just left the screen, or it would jump as a peak goes.
      const wide = values && measure(times, values, from - run.width, to);
      const fitted = wide ? fitScale(wide.low, wide.high, this.#scales[i]) : undefined;
      const volts = parseValue(settings.volts[i] ?? "");
      this.#scales[i] = volts === undefined || !wide ? fitted : { per: volts, zero: fitScale(wide.low, wide.high, undefined).zero };
    });
    for (const row of this.#last.rows) {
      const i = Number(row.dataset.channel), seen = this.#measured[i], values = waves[i], per = this.#scales[i]?.per;
      const select = row.querySelector("select")!;
      select.options[0]!.textContent = settings.volts[i] === "" && per !== undefined ? `${engineering(per, "V", 3)}, auto` : "auto";
      const show = (v: number) => engineering(seen && Math.abs(v) <= 1e-9 * Math.max(-seen.low, seen.high) ? 0 : v, "V", 4);
      row.querySelector(".numbers")!.replaceChildren(...(seen && values ? [
        ...(run.paused ? [pair("here", show(valueAt(times, values, this.moment)))] : []),
        ...(seen.frequency ? [pair("frequency", engineering(seen.frequency, "Hz", 4))] : []),
        pair("peak to peak", show(seen.high - seen.low)), pair("average", show(seen.mean)), pair("RMS", show(seen.rms))] : ["Nothing yet, or a loose lead."]));
    }
    // A meter does not depend on how the oscilloscope is set, so it may look further back.
    for (const meter of meters) {
      const reading = readMeter(meter, run.past, Math.max(run.past.start, end - Math.max(run.width, run.suggested)), end);
      this.#readings.set(meter.name, reading);
      this.#last.meters.get(meter.name)?.replaceChildren(...meterRows(reading, meter.unit).map(([name, value]) => pair(name, value)));
    }
  }
}

const pair = (name: string, value: string): HTMLElement => make("span", {}, `${name} `, make("b", { textContent: value }));

/** Fills a menu only when it changes: an open one must not be rebuilt. */
function fill(box: HTMLSelectElement, options: readonly (readonly [value: string, text: string])[]): void {
  if ([...box.options].map((o) => o.value).join() !== options.map(([value]) => value).join()) box.replaceChildren(...options.map(([value, textContent]) => make("option", { value, textContent })));
}

/** Selects a setting. One from a file may lie between the usual steps. */
function choose(box: HTMLSelectElement, text: string, unit: string): void {
  if (document.activeElement === box && box.value === text) return;
  const value = parseValue(text), found = [...box.options].find((o) => o.value !== "" && Number(o.value) === value) ?? (value === undefined ? box.options[0] : undefined);
  if (found) box.value = found.value;
  else {
    box.append(make("option", { value: String(value), textContent: engineering(value!, unit, 3) }));
    box.value = String(value);
  }
}
