// The harmonics of a wave: an answer that the plot, the drawing and the table can show.
import { engineering, plain } from "../format";
import type { FourierResult } from "../protocol";
import { type Chart, type Numbers, type View, decibelTicks, ticks } from "../waves";
import { make } from "./panel";
import { type Moment, type Phasor, type Played, firstVoltages, worthListing } from "./results";

/** A share as a percentage. error: how far off it may be. Digits that are not known are left out,
 *  and a distortion that could be nothing but error is only given an upper end. */
export function percent(share: number, error = 0): string {
  if (Number.isNaN(share)) return "";
  if (share <= 3 * error) {
    const most = 100 * (share + error), unit = 10 ** Math.floor(Math.log10(most));
    // Rounded up, so that it stays true.
    return `under ${Number((Math.ceil(most / unit - 1e-9) * unit).toPrecision(1))}%`;
  }
  const digits = error > 0 ? Math.min(4, Math.max(1, Math.floor(Math.log10(share / error)))) : 4;
  return `${Number((100 * share).toPrecision(digits))}%`;
}

export interface Row { readonly harmonic: number; readonly hertz: number; readonly size: number; /** As a sine, in degrees. */ readonly degrees: number }

/** Positions are the numbers of the harmonics, from 1 on. */
export class Harmonics implements Played {
  readonly view: View;
  /** The harmonics of each signal, from its average on. Those too small to tell from the solver's error are 0. */
  readonly #rows = new Map<string, readonly Row[]>();
  readonly #complex = new Map<string, Numbers>();
  readonly #thd = new Map<string, { share: number; error: number }>();
  readonly #floor: { V: number; A: number };
  readonly #high: number;
  readonly #count: number;

  constructor(readonly result: FourierResult, readonly netlist = "", readonly decibels = false) {
    const { nodes, parts, voltages, currents, errors, distortions, distortionErrors, fundamental } = result;
    const total = nodes.length + parts.length, width = total === 0 ? 1 : errors.length / total;
    this.#count = Math.max(1, width - 1);
    const most = (all: Numbers) => {
      let size = 0;
      for (let i = 0; i < all.length; i += 2) size = Math.max(size, Math.hypot(all[i]!, all[i + 1]!));
      return size;
    };
    this.#floor = { V: 1e-9 * most(voltages), A: 1e-9 * most(currents) };
    let high = 0;
    [...nodes.map((n) => `V(${n})`), ...parts.map((p) => `I(${p})`)].forEach((id, i) => {
      const own = i < nodes.length ? voltages.subarray(2 * i * width, 2 * (i + 1) * width) : currents.subarray(2 * (i - nodes.length) * width, 2 * (i - nodes.length + 1) * width);
      const sizes = Array.from({ length: width }, (_, k) => Math.hypot(own[2 * k]!, own[2 * k + 1]!)), largest = Math.max(0, ...sizes.slice(1));
      const least = (k: number) => Math.max(errors[i * width + k]!, 1e-7 * largest, this.#floor[i < nodes.length ? "V" : "A"]);
      this.#complex.set(id, own.map((v, j) => (sizes[j >> 1]! > least(j >> 1) ? v : 0)));
      // The solver counts phases from a cosine. For most people a sine is what starts at 0.
      const rows = sizes.map((size, k): Row => ({ harmonic: k, hertz: k * fundamental, size: size > least(k) ? (k === 0 ? own[0]! : size) : 0,
        degrees: k === 0 || size <= least(k) ? 0 : asSine(own[2 * k]!, own[2 * k + 1]!) }));
      this.#rows.set(id, rows);
      this.#thd.set(id, { share: distortions[i]!, error: distortionErrors[i]! });
      if (i < nodes.length) high = Math.max(high, largest);
    });
    this.#high = high;
    this.view = this.#makeView();
  }

  rows(id: string): readonly Row[] { return this.#rows.get(id) ?? []; }

  /** Total harmonic distortion in words. Empty if there is no wave at the basic frequency. */
  distortion(id: string): string {
    const { share, error } = this.#thd.get(id) ?? { share: NaN, error: NaN };
    return percent(share, error);
  }

  #makeView(): View {
    const positions = Float64Array.from({ length: this.#count }, (_, i) => i + 1), { fundamental } = this.result;
    const ids = [...this.#rows.keys()], unitOf = (id: string) => (id[0] === "V" ? "V" : "A");
    const chart = (unit: "V" | "A"): Chart => ({
      title: `${unit === "V" ? "Voltage" : "Current"} of each harmonic${this.decibels ? ` in dB (0 dB is 1 ${unit})` : ""}`,
      curves: new Map(ids.filter((id) => unitOf(id) === unit).map((id) => [id, Float64Array.from(this.rows(id).slice(1), ({ size }) => (size === 0 ? NaN : this.decibels ? 20 * Math.log10(size) : size))])),
      ...(this.decibels ? { label: (v: number) => plain(v, "dB"), ticks: decibelTicks, depth: 120 } : { label: (v: number) => engineering(v, unit, 4), ticks, depth: Infinity }),
      flat: { below: 0, room: 0 },
    });
    const moving = ids.filter((id) => id[0] === "V" && this.rows(id).slice(1).some((r) => r.size > 0));
    return {
      positions, charts: [chart("V"), chart("A")], bars: this.decibels ? "decibels" : "sizes", axis: "Harmonic", rest: 1,
      signals: ids.filter((id) => worthListing(id, this.rows(id).every((r) => r.size === 0))),
      chosen: this.#inAndOut(moving),
      describe: (k) => `harmonic ${k}, ${engineering(k * fundamental, "Hz", 4)}`,
      describeInterval: () => "",
      ticks: (about) => {
        const step = Math.max(1, Math.ceil(this.#count / Math.max(1, about)));
        return { labelled: [...positions].filter((k) => (k - 1) % step === 0).map((at) => ({ at, label: engineering(at * fundamental, "Hz", 4) })), plain: [] };
      },
      reading: (id, k) => {
        const { size } = this.rows(id)[k] ?? { size: 0 };
        return engineering(size, unitOf(id), 4);
      },
    };
  }

  /** The input and the output, as far as that can be told: what goes in is compared with what comes out. */
  #inAndOut(moving: readonly string[]): string[] {
    const first = firstVoltages(moving, this.netlist), last = moving.find((id) => /^V\(out\)$/i.test(id)) ?? (/^X/im.test(this.netlist) ? first.at(-1) : moving.at(-1));
    return [...new Set([moving[0], last])].filter((id) => id !== undefined);
  }

  #phasor(id: string, k: number, minus?: string): Phasor {
    const [a, b] = [id, minus].map((s) => (s === undefined ? undefined : this.#complex.get(s)));
    const re = (a?.[2 * k] ?? 0) - (b?.[2 * k] ?? 0), im = (a?.[2 * k + 1] ?? 0) - (b?.[2 * k + 1] ?? 0), size = Math.hypot(re, im);
    return size > this.#floor[id[0] === "V" ? "V" : "A"] ? { size, degrees: asSine(re, im) } : { size: 0, degrees: 0 };
  }

  /** The sizes of one harmonic everywhere. */
  at(position: number): Moment {
    const across = (a: string, b: string) => this.#phasor(`V(${a})`, position, `V(${b})`), through = (part: string) => this.#phasor(`I(${part})`, position);
    return {
      volts: new Map([["0", 0], ...this.result.nodes.map((n) => [n, across(n, "0").size] as const)]),
      amperes: new Map(this.result.parts.map((p) => [p, through(p).size])),
      low: 0, high: this.#high, ac: { across, through },
    };
  }

  value(position: number): number { return position * this.result.fundamental; }

  /** Amplitude and phase of every harmonic, unrounded. The first row is the average. */
  csv(): string {
    const ids = [...this.#rows.keys()];
    const lines = [["harmonic", "frequency", ...ids.flatMap((id) => [id, `${id} degrees`])].join()];
    for (let k = 0; k <= this.#count; ++k) lines.push([k, k * this.result.fundamental, ...ids.flatMap((id) => { const { size, degrees } = this.rows(id)[k]!; return [size, degrees]; })].join());
    return `${lines.join("\n")}\n`;
  }

  get summary(): string {
    const { fundamental, from, to } = this.result;
    return `Solved. These are the harmonics of ${engineering(fundamental, "Hz", 4)} in the last period, from ${engineering(from, "s", 4)} to ${engineering(to, "s", 4)}. The drawing shows the size of the one you point at.`;
  }
}

const asSine = (re: number, im: number): number => {
  const degrees = (Math.atan2(im, re) * 180) / Math.PI + 90;
  // Half a turn is written as 180, never as -180, whichever side the last digits put it.
  return degrees > 180.05 ? degrees - 360 : degrees < -179.95 ? degrees + 360 : degrees;
};

/** The table beside the bars, with the distortion of every signal on show above it. */
export class HarmonicsTable {
  #built = "";
  #played: Harmonics | undefined;
  /** The signal that the table is about, if the reader chose it. */
  #wanted = "";

  constructor(readonly root: HTMLElement, readonly go: (harmonic: number) => void) {}

  show(played: Harmonics | undefined, signals: readonly string[], position: number): void {
    this.root.hidden = !played;
    if (!played) return;
    // The output is what the reader wants to know about first.
    const one = signals.includes(this.#wanted) ? this.#wanted : signals.at(-1), built = [one, ...signals].join();
    if (played !== this.#played || built !== this.#built) {
      this.#played = played;
      this.#built = built;
      const focused = (document.activeElement as HTMLElement | null)?.dataset.distortion;
      this.root.replaceChildren(...this.#build(played, signals, one));
      if (focused) [...this.root.querySelectorAll<HTMLElement>("[data-distortion]")].find((b) => b.dataset.distortion === focused)?.focus();
    }
    for (const row of this.root.querySelectorAll<HTMLElement>("tr[data-harmonic]")) row.classList.toggle("here", Number(row.dataset.harmonic) === position);
  }

  #build(played: Harmonics, signals: readonly string[], one: string | undefined): Node[] {
    if (one === undefined) return [make("p", { className: "quiet", textContent: "Choose a voltage or current to see its harmonics." })];
    const list = make("div", { className: "distortions", role: "group", ariaLabel: "Total harmonic distortion" }, ...signals.map((id) => {
      const thd = played.distortion(id);
      const button = make("button", { type: "button", title: "Show its harmonics in the table" }, make("span", { textContent: id }), make("b", { textContent: thd || `no wave at ${engineering(played.result.fundamental, "Hz", 4)}` }));
      button.dataset.distortion = id;
      button.setAttribute("aria-pressed", String(id === one));
      button.addEventListener("click", () => {
        this.#wanted = id;
        this.show(this.#played, signals, Number(this.root.querySelector<HTMLElement>(".here")?.dataset.harmonic ?? 1));
      });
      return button;
    }));
    const rows = played.rows(one), unit = one[0] === "V" ? "V" : "A", first = rows[1]?.size ?? 0;
    const head = (...names: string[]) => make("tr", {}, ...names.map((textContent) => make("th", { textContent, scope: "col" })));
    const table = make("table", {}, make("thead", {}, head("", "Frequency", "Size", "of first", "Phase")), make("tbody", {}, ...rows.map(({ harmonic, hertz, size, degrees }) => {
      const cells = harmonic === 0 ? ["average", "", engineering(size, unit, 4), "", ""]
        : [String(harmonic), engineering(hertz, "Hz", 4), engineering(size, unit, 4), first === 0 ? "" : size === 0 ? "0%" : `${Number(((100 * size) / first).toPrecision(3))}%`, size === 0 ? "" : plain(Math.round(degrees * 10) / 10, "°")];
      const row = make("tr", {}, ...cells.map((textContent, i) => (i === 0 ? make("th", { textContent, scope: "row" }) : make("td", { textContent }))));
      if (harmonic > 0) {
        row.dataset.harmonic = String(harmonic);
        row.addEventListener("click", () => this.go(harmonic));
      }
      return row;
    })));
    return [make("p", { className: "quiet", textContent: "Total harmonic distortion" }), list, table];
  }
}
