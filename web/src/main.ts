import "@fontsource/barlow/latin-400.css";
import "@fontsource/barlow/latin-500.css";
import "@fontsource/barlow/latin-600.css";
import "./style.css";
import { isChip } from "./circuit/chips";
import { type Analysis, type Drawing, EMPTY, type Part, type Point, key, normalise, pins } from "./circuit/drawing";
import { setValue } from "./circuit/edit";
import { EXAMPLES } from "./circuit/examples";
import { BadFile, fromLink, parseFile, serialise, stopProblem, sweepEnds, sweepProblem, toLink } from "./circuit/file";
import { changedModel, modelsInUse, modelOf, shortfalls, swapModel } from "./circuit/imported";
import { type Group, copyGroup, pasteText, wiresOf } from "./circuit/group";
import { History } from "./circuit/history";
import { type Nets, drawnPart, drawnParts, findNets, labelNote, onlyWatches, toNetlist } from "./circuit/netlist";
import { type SpectrumPlan, type SpectrumSettings, planSpectrum, spectrumOf, wantsSpectrum } from "./circuit/spectrum";
import { type SweepPlan, type SweepSettings, axisParts, forSweep, planSweep, presentValue, settingsOf, showValue, sweepOf, valueParts } from "./circuit/sweep";
import { hasModel, isClosed, isSource, parseValue, reshape, splitSpec, tidyValue } from "./circuit/value";
import { engineering } from "./format";
import { meterRows, metersOf, scopesOf } from "./live/bench";
import { type ClipName, clipAt, instrumentsOf, isInstrument, probesOf, setClip } from "./live/instruments";
import { LiveRun, type Setup } from "./live/run";
import { type DcResult, type Family, type Job, isAc, isFamily, isFourier, isTransient } from "./protocol";
import { offerInstall, startOffline } from "./offline";
import { Cancelled, Solver } from "./solver";
import { Editor, type Selection, type Tool } from "./ui/editor";
import type { ClipMark, Scene } from "./ui/draw";
import { Importer } from "./ui/importer";
import { Harmonics, HarmonicsTable } from "./ui/harmonics";
import { type Explained, Maths } from "./ui/maths";
import { Panel, make } from "./ui/panel";
import { type Picture, pictureOf, toPng, toSvg } from "./ui/picture";
import { Plot } from "./ui/plot";
import { Scope } from "./ui/scope";
import { prefersTiming, timingRows } from "./ui/timing";
import { Curves, type PartReading, type Played, Readings, Recording, Sweep, dcMoment, playFamily } from "./ui/results";

function element<T extends Element>(id: string): T {
  const found = document.getElementById(id);
  if (!found) throw new Error(`missing element #${id}`);
  return found as unknown as T;
}

const STORAGE_KEY = "komvos.circuit";
/** What this tab shows, while it loads a new version of the site. */
const RELOAD_KEY = "komvos.reload";
/** "clip" or "wired": which kind of instrument the tools add. */
const INSTRUMENTS_KEY = "komvos.instruments";
/** Longer links break in some mail and chat programs. */
const MAX_LINK = 8000;

const titleBox = element<HTMLInputElement>("title");
const runButton = element<HTMLButtonElement>("run");
const liveButton = element<HTMLButtonElement>("go-live");
const liveArea = element<HTMLElement>("live");
const undoButton = element<HTMLButtonElement>("undo");
const redoButton = element<HTMLButtonElement>("redo");
const status = element<HTMLElement>("status");
const scale = element<HTMLElement>("scale");
const plotArea = element<HTMLElement>("plot");
const lower = element<HTMLElement>("lower");
const mathsArea = element<HTMLElement>("maths");
const mathsButton = element<HTMLButtonElement>("show-maths");
const fromBox = element<HTMLInputElement>("from");
const toBox = element<HTMLInputElement>("to");
const stopBox = element<HTMLInputElement>("stop");
const stopNote = element<HTMLElement>("stop-note");
const startBox = element<HTMLSelectElement>("start");
const sweepArea = element<HTMLElement>("sweep");
const sweepButton = element<HTMLButtonElement>("sweep-toggle");
const sweepNote = element<HTMLElement>("sweep-note");
const alongBox = element<HTMLSelectElement>("along");
const curvesBox = element<HTMLSelectElement>("curves");
const ofBox = element<HTMLSelectElement>("of");
/** The text boxes of a sweep, by the setting they hold. */
const sweepBoxes = Object.entries({ from: "along-from", to: "along-to", values: "values", R: "loose-R", C: "loose-C", L: "loose-L" } as const)
  .map(([setting, id]) => ({ setting: setting as "from" | "to" | "values" | "R" | "C" | "L", box: element<HTMLInputElement>(id) }));
const fundamentalBox = element<HTMLInputElement>("fundamental");
const barsBox = element<HTMLSelectElement>("bars-scale");
const spectrumNote = element<HTMLElement>("spectrum-note");
const csvButton = element<HTMLButtonElement>("csv");
const small = matchMedia("(max-width: 640px)");

// ---- State

const history = new History(EMPTY);
let preview: Drawing | undefined;
/** Where the group that is being dragged is in the preview. */
let previewGroup: Group | undefined;
let selection: Selection;
/** True after Run: results then follow every edit. */
let following = false;
/** The latest answer and the exact job it belongs to. */
let answer: { key: string } & ({ dc: DcResult } | { played: Played; family?: Family } | { problem: string }) | undefined;
let solving: string | undefined;
let slow = false;
/** Runs of a sweep solved so far. */
let progress = "";
/** The run of a sweep that the reader wants on the drawing, and the list it belongs to. */
let picked: { list: string; run: number } | undefined;
/** Whether the reader wants the timing diagram. Undefined: as suits the circuit. */
let timing: boolean | undefined;
let hint = "";

/** The equations on show, and what they belong to. */
let explained: { key: string } & ({ about: Explained } | { problem: string }) | undefined;
let explaining = false;
/** Made when first needed. Separate, so that looking at the maths never
 *  interrupts the main run. */
let explainer: Solver | undefined;

const solver = new Solver((done, of) => {
  progress = `Solved ${done} of ${of}`;
  if (slow) render();
});
const maths = new Maths(mathsArea);

const editor = new Editor(element<SVGSVGElement>("canvas"), () => !small.matches, {
  edit,
  select(next) {
    selection = next;
    hint = "";
    render();
  },
  toolChanged(tool) {
    // Probes show something only while the circuit runs.
    if (editor.clipping && !live.running && history.present.parts.some((p) => p.kind !== "G" && !onlyWatches(p.kind))) startLive();
    for (const button of document.querySelectorAll<HTMLButtonElement>("[data-tool-button]"))
      button.setAttribute("aria-pressed", String(button.dataset.toolButton === tool));
    hint = "";
    render();
  },
  hint(text) {
    hint = text;
    render();
  },
  preview(next, group) {
    preview = next;
    previewGroup = next && group;
    render();
  },
  editValue: () => panel.focusValue(),
  flip,
  slide(name, percent) {
    const part = history.present.parts.find((p) => p.name === name);
    if (percent === undefined) history.endGroup();
    else if (part) {
      const value = part.value.replace(/POS=\S+/, `POS=${percent}`);
      if (value !== part.value) edit(setValue(history.present, name, value), `value:${name}`);
    }
  },
  clip: (name, place) => edit(setClip(history.present, name, place, findNets(history.present))),
});

const panel = new Panel(element("panel"), {
  value(name, change) {
    const part = history.present.parts.find((p) => p.name === name);
    if (!part) return;
    const value = change(part.value);
    // A new time to flip counts, even after a flip by hand.
    if (part.kind === "S" && splitSpec("S", value)?.texts[0] !== splitSpec("S", part.value)?.texts[0]) byHand.delete(name);
    else if (part.kind === "S") byHand.add(name);
    edit(setValue(history.present, name, value), `value:${name}`);
  },
  valueDone() {
    history.endGroup();
    render();
  },
  async setting(name, setting, text) {
    const now = () => modelOf(history.present, history.present.parts.find((p) => p.name === name));
    const model = now();
    if (!model?.choices) return undefined;
    const { original, source, settings } = model.choices;
    const texts = new Map(settings.filter((s) => s.text !== "").map((s) => [s.name, s.text]));
    if (text === "") texts.delete(setting);
    else texts.set(setting, text);
    const [found] = (await ask((mine) => mine.readModel({ source, original, changes: [...texts].flat() }))).models;
    if (!found || found.problem) return found?.problem ?? "it cannot be read again";
    // The drawing may have moved on in the meantime.
    const part = history.present.parts.find((p) => p.name === name);
    if (part && now() === model) edit(swapModel(history.present, part, changedModel(model, found, texts)));
    return undefined;
  },
  rotate: () => editor.rotate(),
  remove: () => editor.remove(),
  copy: () => copy(false),
  duplicate,
});

const plot = new Plot(element<SVGSVGElement>("waves"), element("legend"), element("key"), element("cursor"), {
  // The drawing shows the moment under the cursor. Once per frame is enough.
  moved() {
    if (moving) return;
    moving = true;
    requestAnimationFrame(() => {
      moving = false;
      render();
    });
  },
  signal: (show) => setSweep({ show }, "show"),
  run(run) {
    const plan = planSweep(history.present);
    if (!plan || !answer || !("family" in answer) || !answer.family) return;
    picked = { list: plan.lines.at(-1)!, run };
    answer = { ...answer, played: playFamily(answer.family, plan, jobFor(history.present, plan)!.netlist, run) };
    render();
  },
});
const harmonics = new HarmonicsTable(element("harmonics"), (k) => { plot.position = k; });
let moving = false;

function edit(next: Drawing, group?: string): void {
  history.push(next, group);
  changed();
}

/** Call after any change to history.present. */
function changed(): void {
  hint = "";
  if (selection && !("part" in selection)) selection = undefined; // wires are renumbered by edits
  save();
  render();
}

function save(): void {
  try {
    localStorage.setItem(STORAGE_KEY, serialise(history.present));
  } catch {
    // Storage may be full or switched off. The circuit can still be downloaded.
  }
  // The address described the circuit as it was opened.
  if (location.hash) window.history.replaceState(null, "", location.pathname + location.search);
}

/** Replaces the whole circuit. Undo brings the previous one back. */
function open(d: Drawing, run: boolean): void {
  history.push(normalise(d));
  selection = undefined;
  // While one circuit runs, the next one opened runs too. Its speed and screen are its own.
  const running = live.running;
  stopLive();
  following = run;
  plot.reset();
  timing = undefined;
  if (running && run) startLive();
  editor.setTool("select");
  render();
  editor.fit();
}

// ---- Solving

/** Undefined if the settings of a sweep or a spectrum are not usable. */
function jobFor(d: Drawing, plan: SweepPlan | undefined, nets = findNets(d)): Job | undefined {
  if (plan?.problem) return undefined;
  const { type, stop, start, from, to } = d.analysis;
  const netlist = toNetlist(forSweep(d, plan), nets, plan?.lines), sweep = plan && { sweep: true };
  if (type === "dc") return { netlist, ...sweep };
  if (type === "ac") {
    const [low, high] = sweepEnds(from, to);
    return { netlist, ac: { start: low, stop: high }, ...sweep };
  }
  const spectrum = wantsSpectrum(d.analysis) ? planSpectrum(d) : undefined;
  if (spectrum?.problem) return undefined;
  return { netlist, ...(spectrum && { fundamental: spectrum.frequency! }), transient: { stop: parseValue(stop) ?? 0, steady: start === "steady" }, ...sweep };
}

/** The run to show: the reader's choice, or else the value that the part has on the drawing. */
function runFor(plan: SweepPlan): number {
  if (picked?.list === plan.lines.at(-1)) return picked!.run;
  return Math.max(0, plan.of?.values.indexOf(presentValue(plan.of.part)) ?? 0);
}

function solve(job: Job, key: string, plan: SweepPlan | undefined): void {
  solving = key;
  progress = "";
  slow = false;
  // Only mention it if it takes long enough to notice.
  const timer = setTimeout(() => {
    slow = solving === key;
    render();
  }, 300);
  solver.solve(job).then(
    (result) => {
      if (isFamily(result)) answer = { key, played: playFamily(result, plan!, job.netlist, runFor(plan!)), family: result };
      else if (isFourier(result)) answer = { key, played: new Harmonics(result, job.netlist, spectrumOf(history.present.analysis).decibels) };
      else answer = isTransient(result) ? { key, played: new Recording(result, job.netlist) } : isAc(result) ? { key, played: new Sweep(result, job.netlist) } : { key, dc: result };
    },
    (error: unknown) => {
      // Cancelled by the reader, or by an edit that made it pointless.
      if (error instanceof Cancelled) following = live.running ? following : solving !== key;
      else answer = { key, problem: `The solver stopped: ${error instanceof Error ? error.message : String(error)}` };
    },
  ).finally(() => {
    clearTimeout(timer);
    if (solving !== key) return;
    slow = false;
    solving = undefined;
    render(); // solves again if the circuit changed meanwhile
  });
}

function explain(job: Job, key: string, value: number, run: number, { at, which }: { at: string; which: string }): void {
  const { title } = history.present;
  explaining = true;
  explainer ??= new Solver();
  explainer.explain(job, { at: value, run }).then(
    (equations) => {
      explained = equations.status === "failed" ? { key, problem: "There are no equations to show here." }
        : { key, about: { equations, mode: job.ac ? "ac" : job.transient ? "transient" : "dc", at, which,
          netlist: job.netlist, title, frequency: job.ac ? value : 0 } };
    },
    (error: unknown) => { explained = { key, problem: `The solver stopped: ${error instanceof Error ? error.message : String(error)}` }; },
  ).finally(() => {
    explaining = false;
    render(); // asks again if the cursor moved on meanwhile
  });
}

// ---- Live mode: the circuit runs until it is stopped, and can be worked meanwhile

const live = new LiveRun({
  changed: () => renderSoon(),
  restarted() {
    // From zero, switches flip by themselves again.
    if (byHand.size > 0) {
      byHand.clear();
      live.start(setupFor(history.present));
    }
    hint = "The circuit itself changed, so it started again from zero.";
  },
});
const scope = new Scope(liveArea, live, {
  set: (change, group) => edit({ ...history.present, instruments: { ...instrumentsOf(history.present), ...change } }, group),
  pick: (name) => editor.pickClip(name),
  remove(name) {
    const nets = findNets(history.present), less = setClip(history.present, name, undefined, nets);
    edit(name === "red" ? setClip(less, "black", undefined, nets) : less); // a voltmeter goes with both its leads
  },
  moved: () => renderSoon(),
});
/** Switches that were flipped by hand in this run. From then on they no longer flip by themselves. */
const byHand = new Set<string>();

function setupFor(d: Drawing): Setup {
  const parts = d.parts.map((p) => (p.kind === "S" && byHand.has(p.name) ? { ...p, value: p.value.replace(/ AT=.*/, "") } : p));
  return { netlist: toNetlist({ ...d, parts }, findNets(d)), steady: d.analysis.start === "steady",
    span: d.analysis.type === "transient" ? parseValue(d.analysis.stop) ?? 0 : 0, values: new Map(parts.map((p) => [p.name, p.value])) };
}

function startLive(): void {
  solver.cancel();
  mathsArea.hidden = true;
  byHand.clear();
  scope.reset();
  live.start(setupFor(history.present));
  lastFrame = lastDrawn = performance.now();
  requestAnimationFrame(frame);
}

function stopLive(): void {
  if (!live.running) return;
  live.stop();
  if (editor.clipping) editor.setTool("select");
}

function flip(name: string): void {
  const part = history.present.parts.find((p) => p.name === name);
  if (!part || !live.running) return;
  const closed = isClosed(setupFor(history.present).values.get(name)!, live.past.end), wanted = closed ? "open" : "closed";
  byHand.add(name);
  if (splitSpec("S", part.value)!.shape === wanted) render(); // it had flipped by itself, and now goes back
  else edit(setValue(history.present, name, reshape("S", part.value, wanted)));
}

let lastFrame = 0, lastDrawn = 0;
/** Milliseconds that drawing the circuit takes on this device. */
let drawingTime = 0;
function frame(at: number): void {
  if (!live.running) return;
  live.frame(Math.max(0, at - lastFrame) / 1000);
  lastFrame = at;
  if (!live.paused) {
    scope.draw();
    // The drawing is redrawn whole, so not for every frame. Even less often while the keyboard is on it:
    // each time, a screen reader would start again.
    const every = document.body.dataset.keyboard !== undefined && editor.root.contains(document.activeElement) ? 1000 : Math.max(80, 8 * drawingTime);
    if (at - lastDrawn > every) {
      lastDrawn = at;
      render();
      drawingTime = performance.now() - at;
    }
  }
  requestAnimationFrame(frame);
}

function renderSoon(): void {
  if (moving) return;
  moving = true;
  requestAnimationFrame(() => {
    moving = false;
    render();
  });
}

/** Numbers in the panel change too fast to read, so they wait a little. */
let panelAt = 0, panelPart = "";

function renderLive(drawing: Drawing, nets: Nets, part: Part | undefined): void {
  const { present } = history;
  // While a value is being typed, "1" may only be the start of "10k".
  const typing = document.activeElement instanceof HTMLInputElement && document.activeElement.type === "text" && element("panel").contains(document.activeElement);
  if (!typing) live.follow(setupFor(present));
  const settings = instrumentsOf(present), square = parseValue(settings.seconds);
  live.setWidth(square ? 10 * square : live.suggested);

  for (const button of document.querySelectorAll("[data-analysis], #sweep-toggle, #show-maths")) button.setAttribute("aria-pressed", "false");
  plotArea.hidden = true;
  if (lower.hidden || liveArea.hidden) {
    lower.hidden = liveArea.hidden = false;
    editor.fit();
  }
  const meters = metersOf(present, nets);
  if (part?.kind === "O") scope.choose(part.name);
  const rows = timingRows(present, nets), wanted = showViews(present, rows.length);
  scope.show({ scopes: scopesOf(present, nets), meters, settings, ...(wanted && { timing: rows }) });

  const time = scope.moment, solved = live.past.length > 0, values = live.valuesAt(time);
  // Switches stand as they did at this moment. Someone who looks back also sees the values of that time.
  const back = live.paused && time < live.past.end;
  const shown: Drawing = { ...drawing, analysis: { ...drawing.analysis, type: "transient" }, parts: drawing.parts.map((p) =>
    p.kind === "S" || (back && (p.kind === "R" || p.kind === "K" || isSource(p.kind))) ? { ...p, value: values.get(p.name) ?? p.value } : p) };
  const readings = solved ? new Readings({ ...live.past.at(time), low: live.past.low, high: live.past.high, time }, nets) : undefined;
  const failed = live.over ? live.last : undefined;
  const clips: ClipMark[] = [];
  const mark = (name: ClipName, at: ReturnType<typeof clipAt>) => at && clips.push({ name, at });
  probesOf(present, nets).forEach((clip, i) => mark(`probe-${i as 0}`, clipAt(drawing, clip)));
  mark("red", clipAt(drawing, settings.red));
  mark("black", clipAt(drawing, settings.black));
  const held = drawing.parts.find((p) => p.name === settings.clamp);
  if (held) clips.push({ name: "clamp", at: [held.x, held.y], beside: pins(held).every(([x]) => x === held.x) });
  const say = (name: string, unit: "V" | "A") => meterRows(scope.reading(name), unit);
  editor.show({
    drawing: shown, nets, readings, clips, ...marked(failed), ...chosen(drawing, nets, part),
    meters: new Map(meters.filter((m) => !m.clip).map(({ name, unit }) => {
      const [dc, ac] = say(name, unit);
      return [name, !ac ? "" : ac[1].startsWith("0 ") ? dc![1] : `${dc![1]}, AC ${ac[1]}`];
    })),
  });

  const now = performance.now();
  if (live.paused || now - panelAt > 250 || panelPart !== part?.name) {
    [panelAt, panelPart] = [now, part?.name ?? ""];
    const state = shown.parts.find((p) => p.name === part?.name);
    // The boxes hold what is being typed. Only the readings belong to the moment.
    showPanel(part, state && readings?.part(state), solved ? live.paused ? `at ${engineering(time, "s", 4)}` : "now" : undefined, false,
      part && isInstrument(part.kind) && part.kind !== "O" ? say(part.name, part.kind === "A" ? "A" : "V") : undefined);
  }

  const lines: string[] = [];
  if (hint) lines.push(hint);
  if (live.problem) lines.push(`The solver stopped: ${live.problem}`);
  else if (failed) lines.push(...(time > 0 ? [`The run stopped at ${engineering(live.past.end, "s", 4)}.`] : []), ...failed.diagnostics.map(friendly));
  else if (live.last?.status === "warning") lines.push(`Running, but take care: ${live.last.diagnostics.map((d) => drawnParts(d.message)).join("; ")}.`);
  else if (editor.clipping) lines.push(CLIPPING[editor.clipNext] ?? "Click a wire or a pin to clip the probe there. Esc stops.");
  else if (live.paused) lines.push("Paused. Move over the screen to see any moment there, or look further back with the slider. Any change makes it go on.");
  else {
    const some = (kind: Part["kind"]) => present.parts.some((p) => p.kind === kind);
    const ways = [...(some("S") ? ["Click a switch to flip it."] : []), ...(some("K") ? ["Drag along a potentiometer to turn it."] : []),
      `Change ${some("S") || some("K") ? "other" : "resistor or source"} values in the panel${clips.length ? ", and drag the probes to other wires" : ""}.`];
    lines.push(`Running. ${ways.join(" ")}`);
  }
  const short = !live.problem && !failed && sayApproximate(present, lines);
  showStatus(live.problem || failed ? "bad" : short || live.last?.status === "warning" ? "warn" : "", lines);
  showFrame(drawing, readings);
}

const CLIPPING: Partial<Record<ClipName, string>> = {
  red: "Click a wire or a pin for the red lead of the voltmeter. Until you place the black one, it measures from ground. Esc stops.",
  black: "Now the black lead: click a wire or a pin. Esc leaves it on ground.",
  clamp: "Click a part to measure the current through it. Esc stops.",
};

const FRIENDLY: Record<string, string> = {
  "no-ground": "The circuit has no ground. Add one and wire it to the point you want to call 0 V.",
  "no-ac-source": "No source has an AC amplitude, so there is no signal to follow. Click the source that is the input and give it one, such as 1.",
};

const friendly = (d: { code: string; message: string }): string => FRIENDLY[d.code] ?? drawnParts(d.message[0]!.toUpperCase() + d.message.slice(1)) + ".";

// ---- Showing

function render(): void {
  const drawing = preview ?? history.present;
  const nets = findNets(drawing);
  const hasParts = drawing.parts.some((p) => p.kind !== "G" && !onlyWatches(p.kind));
  const part = drawing.parts.find((p) => selection && "part" in selection && p.name === selection.part);
  if (!hasParts) stopLive();
  if (!preview) editor.setBase(drawing, selection && "group" in selection ? selection.group : undefined);
  editor.live = live.running;
  liveArea.hidden &&= !live.running;
  if (live.running) return renderLive(drawing, nets, part);
  liveArea.hidden = true;
  const plan = planSweep(drawing);
  const job = jobFor(drawing, plan, nets);
  const jobKey = JSON.stringify(job) ?? "";
  // A quick solve is left to finish. A slow one, such as a hundred transients, is stopped when its circuit changes.
  if (following && hasParts && job && solving !== jobKey && (!solving || slow) && answer?.key !== jobKey) solve(job, jobKey, plan);

  // An answer is shown only for the exact circuit it was worked out for.
  const current = following && hasParts && job && answer?.key === jobKey ? answer : undefined;
  let played = current && "played" in current ? current.played : undefined;
  const { decibels } = spectrumOf(drawing.analysis), spectrum = wantsSpectrum(drawing.analysis) ? planSpectrum(drawing) : undefined;
  // Another scale needs no new answer.
  if (played instanceof Harmonics && played.decibels !== decibels) {
    played = new Harmonics(played.result, played.netlist, decibels);
    answer = { key: jobKey, played };
  }
  const result = played?.result ?? (current && "dc" in current ? current.dc : undefined);
  const failed = result?.status === "failed" ? result : undefined;
  showAnalysis(drawing.analysis, failed ? undefined : played, solving !== undefined && !slow);
  showSweep(drawing, plan);
  showSpectrum(drawing, spectrum, solving !== undefined && !slow);
  // Several runs share one plot, which has room for one signal of each.
  if (played || solving === undefined || slow) {
    const rows = played instanceof Recording ? timingRows(drawing, nets) : [], wanted = showViews(drawing, rows.length);
    plot.showTiming(played instanceof Recording && wanted ? { rows, traces: played.traces } : undefined);
    harmonics.show(played instanceof Harmonics && !failed ? played : undefined, plot.signals, plot.position);
  }
  const moment = !result || failed ? undefined : played ? played.at(plot.position) : dcMoment(result as DcResult);
  const readings = moment && new Readings(moment, nets);

  showMaths(job, jobKey, result && !failed ? { played } : undefined, selection && "part" in selection ? selection.part : undefined);

  editor.show({ drawing, nets, readings, ...marked(failed), ...chosen(drawing, nets, part) });
  showPanel(part, part && readings?.part(part), played && !failed ? `at ${place(played)}` : undefined, drawing.analysis.type === "ac");

  const lines: string[] = [];
  let mood: "" | "bad" | "warn" = "";
  if (hint) lines.push(hint);
  else if (!hasParts) lines.push("Choose a part, then click the grid to place it. Or open an example.");
  else if (slow) lines.push(progress || "Running");
  else if (following && plan?.problem) {
    mood = "bad";
    lines.push(plan.problem);
  }
  else if (following && spectrum?.problem) {
    mood = "bad";
    lines.push(spectrum.problem);
  }
  else if (current && "problem" in current) {
    mood = "bad";
    lines.push(current.problem);
  } else if (failed) {
    mood = "bad";
    lines.push(...failed.diagnostics.map(friendly));
  } else if (result?.status === "warning") {
    mood = "warn";
    lines.push(`Solved, but take care: ${result.diagnostics.map((d) => drawnParts(d.message)).join("; ")}.`);
  } else if (played) lines.push(`${played.summary} Currents balance at every node.` +
      (drawing.analysis.type === "ac" && drawing.parts.some((p) => (hasModel(p.kind) || p.kind === "SUB") && !isChip(p.kind))
        ? " Diodes, transistors and op-amps count as straight lines here, so read the sizes as gains, not as voltages the circuit can reach." : "") +
      (drawing.analysis.type === "ac" && drawing.parts.some((p) => isChip(p.kind)) ? " Chips do not switch here: each output stays at the level of the DC answer." : ""));
  else if (result) lines.push("Solved. Currents balance at every node.");
  else if (!following) lines.push("Press Run to see voltages and currents.");
  if (result && !failed) mood = sayApproximate(drawing, lines) || mood;
  // While a quick solve is under way, leave the last message alone.
  showStatus(mood, lines);
  showFrame(drawing, readings);
}

/** Results that lean on a model with something left out say so, for as long as they are shown. */
function sayApproximate(d: Drawing, lines: string[]): "warn" | "" {
  const short = shortfalls(d);
  if (short.length === 0) return "";
  lines.push(`These results are approximate: ${short.join("; ")}. Click the part to see what.`);
  return "warn";
}

/** What is selected, as the drawing shows it. */
function chosen(drawing: Drawing, nets: Nets, part: Part | undefined): Pick<Scene, "selectedPart" | "selectedWires" | "group" | "lit"> {
  const group = preview ? previewGroup : selection && "group" in selection ? selection.group : undefined;
  return {
    selectedPart: part?.name, selectedWires: new Set(group ? wiresOf(drawing, group) : selection && "wires" in selection && !preview ? selection.wires : []),
    ...(group && { group: new Set(group.parts) }),
    // The label of a net shows how far it reaches, also where no wire does.
    lit: part?.kind === "N" ? nets.at.get(key([part.x, part.y])) : undefined,
  };
}

/** Colours what a failed run complains about. */
function marked(failed: Pick<DcResult, "diagnostics"> | undefined): { badParts: Set<string>; badNets: Set<string> } {
  return {
    badParts: new Set(failed?.diagnostics.flatMap((d) => d.parts.map(drawnPart))),
    // For a source loop the sources say it all: colouring its nodes would
    // paint most of the drawing.
    badNets: new Set(failed?.diagnostics.filter((d) => d.code === "floating-node").flatMap((d) => d.nodes)),
  };
}

function showPanel(part: Part | undefined, reading: PartReading | undefined, when: string | undefined, ac: boolean, meter?: [string, string][]): void {
  if (part) {
    const { present } = history;
    panel.showPart(part, reading, when, ac, meter, modelOf(present, part));
    if (part.kind === "N") panel.showNames(labelNote(present, findNets(present), present.parts.find((p) => p.name === part.name) ?? part),
      [...new Set(present.parts.filter((p) => p.kind === "N" && p.name !== part.name).map((p) => p.value))]);
  } else if (selection && "wires" in selection) panel.showWire();
  else if (selection && "group" in selection) panel.showGroup(selection.group.parts.length, wiresOf(history.present, selection.group).length);
  else if (editor.tool === "wire")
    panel.showText("New wire", "Click a pin to start and another to finish.", "Click empty grid to add a corner. Esc cancels.");
  else if (editor.clipping) panel.showText("Clip on", "Click a wire, a pin or a part. The circuit stays as it is.", "Esc stops.");
  else if (editor.tool !== "select")
    panel.showText("New part", "Click the grid to place it.", "Space rotates it. Esc stops placing.");
  else if (small.matches) panel.showText("Circuit", "Tap a part to see its readings. To draw, open this page on a larger screen.");
  else panel.showText("Circuit", "Click a part to see and change its value.", "Drag a part to move it. Drag across the grid to select several, and scroll to look around.");
}

function showStatus(mood: "" | "bad" | "warn", lines: readonly string[]): void {
  status.className = mood;
  if (lines.length > 0 && lines.join("\n") !== [...status.children].map((c) => c.textContent).join("\n"))
    status.replaceChildren(...lines.map((textContent) => make("p", { textContent })));
}

/** The choice between curves, the timing diagram and the spectrum, as far as there is one. Returns whether it is the diagram. */
function showViews(d: Drawing, rows: number): boolean {
  const spectrum = !live.running && wantsSpectrum(d.analysis), wanted = !spectrum && rows > 0 && (timing ?? prefersTiming(d));
  const can = { curves: true, timing: rows > 0 || (spectrum && timingRows(d, findNets(d)).length > 0), spectrum: !live.running && d.analysis.type === "transient" && d.analysis.sweep?.on !== true };
  const now = spectrum ? "spectrum" : wanted ? "timing" : "curves";
  for (const group of document.querySelectorAll<HTMLElement>(".views")) {
    group.hidden = !can.timing && !can.spectrum;
    for (const button of group.querySelectorAll<HTMLElement>("button")) {
      button.hidden = !can[button.dataset.view as keyof typeof can];
      button.setAttribute("aria-pressed", String(button.dataset.view === now));
    }
  }
  return wanted;
}

/** pending: a new answer is due any moment. */
function showSpectrum({ analysis }: Drawing, plan: SpectrumPlan | undefined, pending: boolean): void {
  for (const label of document.querySelectorAll<HTMLElement>("[data-spectrum]")) label.hidden = !plan;
  if (!plan && !pending) harmonics.show(undefined, [], 1);
  spectrumNote.textContent = plan?.problem ?? "";
  if (!plan) return;
  const { frequency, decibels } = spectrumOf(analysis);
  if (document.activeElement !== fundamentalBox) fundamentalBox.value = frequency;
  fundamentalBox.placeholder = plan.from ? `${engineering(plan.frequency!, "Hz", 4)} (from ${plan.from})` : "such as 1k";
  fundamentalBox.setAttribute("aria-invalid", String(plan.problem !== undefined));
  barsBox.value = decibels ? "decibels" : "sizes";
}

/** The buttons, the title and the scale: the same in every mode. */
function showFrame(drawing: Drawing, readings: Readings | undefined): void {
  const hasParts = drawing.parts.some((p) => p.kind !== "G" && !onlyWatches(p.kind));
  liveButton.textContent = live.running ? "Stop" : "Live";
  liveButton.disabled = !hasParts;
  runButton.textContent = slow ? "Cancel" : "Run";
  runButton.disabled = !hasParts;
  undoButton.disabled = !history.canUndo;
  redoButton.disabled = !history.canRedo;
  if (document.activeElement !== titleBox) titleBox.value = drawing.title;
  document.title = drawing.title ? `${drawing.title} | Komvos` : "Komvos";
  showScale(readings);
}

/** pending: a new answer is due any moment, so keep the old curves, faded. */
function showAnalysis({ type, stop, start, from, to, sweep }: Analysis, played: Played | undefined, pending: boolean): void {
  for (const button of document.querySelectorAll<HTMLButtonElement>("[data-analysis]"))
    button.setAttribute("aria-pressed", String(button.dataset.analysis === type));
  const visible = type !== "dc" || sweep?.on === true;
  mathsButton.setAttribute("aria-pressed", String(!mathsArea.hidden));
  plotArea.hidden = !visible;
  const needed = visible || !mathsArea.hidden;
  if (lower.hidden === needed) {
    lower.hidden = !needed;
    if (history.present.parts.length > 0) editor.fit();
  }
  for (const label of plotArea.querySelectorAll<HTMLElement>("[data-for]")) label.hidden = label.dataset.for !== type;
  if (document.activeElement !== stopBox) stopBox.value = stop;
  // While one end is being typed the other may still be wrong, so keep both.
  if (document.activeElement !== fromBox && document.activeElement !== toBox) [fromBox.value, toBox.value] = [from, to];
  showSettingProblem(type);
  startBox.value = start;
  csvButton.disabled = !played;
  plotArea.classList.toggle("pending", !played && pending);
  if (!visible || played || !pending) plot.show(visible ? played?.view : undefined, sweep?.show);
  const seconds = chosenStop(played);
  if (seconds) stopBox.placeholder = `${engineering(seconds, "s", 4)} (chosen for you)`;
  else if (!pending) stopBox.placeholder = "chosen for you";
}

/** The length of a transient on show. All runs of a sweep have the same. */
function chosenStop(played: Played | undefined): number | undefined {
  if (played instanceof Harmonics) return played.result.to;
  const one = played instanceof Curves ? played.members.find((m) => m) : played;
  return one instanceof Recording ? one.result.stop : undefined;
}

/** What the cursor points at, in words. */
function place(played: Played): string {
  const which = whichCurve(played);
  return played.view.describe(plot.position) + (which && `, ${which}`);
}

/** The value behind the selected curve, when there is one for each value. */
function whichCurve(played: Played | undefined): string {
  return played instanceof Curves && played.plan.of ? played.labels[played.run]! : "";
}

/** Fills a menu with parts, only when they have changed: an open menu must not be rebuilt. */
function fillParts(box: HTMLSelectElement, names: readonly string[], chosen: string | undefined): void {
  if ([...box.options].map((o) => o.value).join() !== names.join()) box.replaceChildren(...names.map((name) => make("option", { value: name, textContent: name })));
  if (chosen !== undefined) box.value = chosen;
}

function showSweep(d: Drawing, plan: SweepPlan | undefined): void {
  const settings = settingsOf(d);
  sweepButton.setAttribute("aria-pressed", String(settings.on));
  sweepArea.hidden = !plan;
  if (!plan) return;
  const dc = d.analysis.type === "dc";
  for (const node of sweepArea.querySelectorAll<HTMLElement>("[data-sweep]"))
    node.hidden = node.dataset.sweep === "dc" ? !dc : node.dataset.sweep !== plan.curves;
  curvesBox.options[0]!.hidden = curvesBox.options[0]!.disabled = !dc;
  curvesBox.value = plan.curves;
  fillParts(alongBox, axisParts(d).map((p) => p.name), plan.along?.part.name);
  fillParts(ofBox, valueParts(d).filter((p) => p !== plan.along?.part).map((p) => p.name), plan.of?.part.name);
  // What the site chose is shown as a hint, as with the length of a transient.
  const hint = { from: plan.along && settings.from === "" ? showValue(plan.along.part, plan.along.from) : "",
    to: plan.along && settings.to === "" ? showValue(plan.along.part, plan.along.to) : "",
    values: plan.of && settings.values === "" ? plan.of.values.map((v) => showValue(plan.of!.part, v)).join(", ") : "", R: "0", C: "0", L: "0" };
  for (const { setting, box } of sweepBoxes) {
    if (document.activeElement !== box) box.value = settings[setting];
    box.placeholder = hint[setting];
    box.setAttribute("aria-invalid", String(plan.problem !== undefined));
  }
  sweepNote.textContent = plan.problem ?? "";
}

function showSettingProblem(type: Analysis["type"]): void {
  const problem = type === "ac" ? sweepProblem(tidyValue(fromBox.value), tidyValue(toBox.value)) : stopProblem(tidyValue(stopBox.value));
  stopNote.textContent = problem ?? "";
  for (const box of [stopBox, fromBox, toBox]) box.setAttribute("aria-invalid", String(problem !== undefined));
}

/** solved: there is an answer on show for this job. */
function showMaths(job: Job | undefined, jobKey: string, solved: { played: Played | undefined } | undefined, part: string | undefined): void {
  if (mathsArea.hidden) return;
  if (job && history.present.parts.some((p) => p.kind === "SUB")) {
    mathsArea.classList.remove("pending");
    maths.showText("Not for circuits with an imported part. What is inside one adds dozens of equations of its own, which say little about your circuit. Swap it for one of Komvos's own parts to see how the circuit is solved.");
    return;
  }
  if (!solved || !job) {
    // A new answer is due any moment, so keep the old equations, faded.
    mathsArea.classList.toggle("pending", solving !== undefined);
    if (solving === undefined) maths.showText("Once the circuit is solved, its equations appear here.");
    return;
  }
  const { played } = solved;
  if (played instanceof Harmonics) {
    mathsArea.classList.remove("pending");
    maths.showText("The equations belong to one moment. Choose Curves to pick it. The harmonics come from the whole last period: each is an integral of the wave times a sine and a cosine of its frequency.");
    return;
  }
  const value = played ? played.value(plot.position) : 0;
  const run = played instanceof Curves ? played.run : 0;
  const key = `${run} ${value} ${jobKey}`;
  if (explained?.key !== key && !explaining) explain(job, key, value, run, { at: played?.view.describe(plot.position) ?? "", which: whichCurve(played) });
  mathsArea.classList.toggle("pending", explained?.key !== key && !explained?.key.endsWith(jobKey));
  if (!explained) maths.showText("Working out the equations.");
  else if ("problem" in explained) maths.showText(explained.problem);
  else maths.show(explained.about, part);
}

function showScale(readings: Readings | undefined): void {
  scale.hidden = !readings || readings.high === readings.low;
  if (!readings || scale.hidden) return;
  const ends = [...scale.querySelectorAll("span")];
  ends[0]!.textContent = `${Number(readings.low.toPrecision(3))} V`;
  ends[1]!.textContent = `${Number(readings.high.toPrecision(3))} V`;
}

// ---- Buttons and keys

const run = (): void => {
  if (slow) return solver.cancel();
  stopLive();
  hint = "";
  following = true;
  if (answer && "problem" in answer) answer = undefined; // try again
  render();
};
const undo = (): void => { history.undo(); changed(); };
const redo = (): void => { history.redo(); changed(); };

// ---- Copy and paste

/** What was copied, for as long as this page is open: some browsers keep the clipboard to themselves. */
let kept: string | undefined;
const COMMAND = /Mac|iP/.test(navigator.platform) ? "⌘" : "Ctrl+";

function copy(cut: boolean): void {
  const group = editor.chosen;
  if (!group) return;
  const text = copyGroup(history.present, group), { length } = group.parts;
  const done = (): void => {
    hint = `${cut ? "Cut" : "Copied"} ${length === 0 ? "the wires" : length === 1 ? group.parts[0] : `${length} parts`}. Paste with ${COMMAND}V, here or in another tab.`;
    render();
  };
  // Asked for at once, while the key or click still counts as permission.
  const written = navigator.clipboard ? navigator.clipboard.writeText(text) : Promise.reject(new Error("no clipboard"));
  written.then(() => { kept = undefined; }, () => { kept = text; }).finally(done);
  if (cut) editor.remove();
}

/** at: where its middle should be. Undefined: beside the original. */
function paste(text: string, at: Point | undefined): void {
  if (!editor.canDraw()) return;
  try {
    const { drawing, group, joined } = pasteText(history.present, text, at);
    if (editor.tool !== "select") editor.setTool("select");
    edit(drawing);
    selection = { group };
    hint = joined ? "Added a copy. Its labels keep their names, so they join it to the original." : "Added a copy. Drag it to its place.";
    render();
    editor.reveal(group);
  } catch (error) {
    hint = error instanceof BadFile && error.message.startsWith("The circuit would") ? error.message : "That is not a part of a Komvos circuit. Select something and copy it first.";
    render();
  }
}

/** A copy beside the original. The clipboard stays as it is. */
function duplicate(): void {
  const group = editor.chosen;
  if (group) paste(copyGroup(history.present, group), undefined);
}
runButton.addEventListener("click", run);
liveButton.addEventListener("click", () => {
  if (live.running) stopLive();
  else startLive();
  render();
});
undoButton.addEventListener("click", undo);
redoButton.addEventListener("click", redo);
element("fit").addEventListener("click", () => editor.fit());
element("zoom-in").addEventListener("click", () => editor.zoom(1.25));
element("zoom-out").addEventListener("click", () => editor.zoom(0.8));
for (const button of document.querySelectorAll<HTMLButtonElement>("[data-tool-button]"))
  button.addEventListener("click", () => editor.setTool(button.dataset.toolButton as Tool));

// ---- Settings
const instrumentBoxes = [...document.querySelectorAll<HTMLInputElement>("[name=instruments]")];
const showChoice = (choice: string): void => {
  editor.clipOn = choice !== "wired";
  for (const box of instrumentBoxes) box.checked = (box.value === "wired") !== editor.clipOn;
};
try {
  showChoice(localStorage.getItem(INSTRUMENTS_KEY) ?? "clip");
} catch {
  showChoice("clip");
}
for (const box of instrumentBoxes)
  box.addEventListener("change", () => {
    editor.setTool("select");
    showChoice(box.value);
    try {
      localStorage.setItem(INSTRUMENTS_KEY, box.value);
    } catch {
      // It then lasts until the page is closed.
    }
  });

for (const button of document.querySelectorAll<HTMLElement>("[data-view]"))
  if (button.closest(".views")) button.addEventListener("click", () => {
    const { view } = button.dataset, spectrum = view === "spectrum";
    if (!spectrum) timing = view === "timing";
    // A spectrum says nothing without its answer, so it runs at once.
    else following = true;
    if (spectrum !== spectrumOf(history.present.analysis).on && !live.running) setSpectrum({ on: spectrum });
    else render();
  });
const setAnalysis = (change: Partial<Analysis>, group?: string): void =>
  edit({ ...history.present, analysis: { ...history.present.analysis, ...change } }, group);
for (const button of document.querySelectorAll<HTMLButtonElement>("[data-analysis]"))
  button.addEventListener("click", () => {
    const type = button.dataset.analysis as Analysis["type"];
    const running = live.running;
    stopLive();
    if (running) following = true;
    if (type !== history.present.analysis.type) setAnalysis({ type });
    else render();
  });
function setSweep(change: Partial<SweepSettings>, group?: string): void {
  setAnalysis({ sweep: { ...sweepOf(history.present.analysis), ...change } }, group);
}
function setSpectrum(change: Partial<SpectrumSettings>, group?: string): void {
  setAnalysis({ spectrum: { ...spectrumOf(history.present.analysis), ...change } }, group);
}
fundamentalBox.addEventListener("input", () => setSpectrum({ frequency: tidyValue(fundamentalBox.value) }, "fundamental"));
barsBox.addEventListener("change", () => setSpectrum({ decibels: barsBox.value === "decibels" }));
sweepButton.addEventListener("click", () => {
  const on = live.running || !sweepOf(history.present.analysis).on;
  stopLive();
  // A sweep says nothing without its answer, so it runs at once.
  if (on) following = true;
  setSweep({ on });
});
// Limits and values belong to one part, so another part starts with its own.
alongBox.addEventListener("change", () => setSweep({ along: alongBox.value, from: "", to: "" }));
ofBox.addEventListener("change", () => setSweep({ of: ofBox.value, values: "" }));
curvesBox.addEventListener("change", () => setSweep({ curves: curvesBox.value as SweepSettings["curves"] }));
for (const { setting, box } of sweepBoxes) {
  box.addEventListener("input", () => {
    // Typing a limit settles which part it is for, even if the site had chosen that part.
    const plan = planSweep(history.present);
    const owner = setting === "from" || setting === "to" ? { along: plan?.along?.part.name ?? "" } : setting === "values" ? { of: plan?.of?.part.name ?? "" } : {};
    setSweep({ ...owner, [setting]: setting === "values" ? box.value.replace(/[µμ]/g, "u").replace(/[ΩΩ%]/g, "") : tidyValue(box.value) }, `sweep:${setting}`);
  });
  box.addEventListener("blur", () => {
    history.endGroup();
    render();
  });
  box.addEventListener("keydown", (e) => (e.key === "Enter" || e.key === "Escape") && box.blur());
}
element("reroll").addEventListener("click", () => setSweep({ seed: (sweepOf(history.present.analysis).seed + 1) % 2 ** 32 }, "seed"));
mathsButton.addEventListener("click", () => {
  if (live.running) {
    stopLive();
    following = true;
  }
  mathsArea.hidden = !mathsArea.hidden;
  render();
});
stopBox.addEventListener("input", () => {
  const stop = tidyValue(stopBox.value);
  showSettingProblem("transient");
  if (!stopProblem(stop)) setAnalysis({ stop }, "stop");
});
for (const box of [fromBox, toBox])
  box.addEventListener("input", () => {
    const from = tidyValue(fromBox.value), to = tidyValue(toBox.value);
    showSettingProblem("ac");
    if (!sweepProblem(from, to)) setAnalysis({ from, to }, "sweep");
  });
for (const box of [stopBox, fromBox, toBox, fundamentalBox]) {
  box.addEventListener("blur", () => {
    history.endGroup();
    render();
  });
  box.addEventListener("keydown", (e) => (e.key === "Enter" || e.key === "Escape") && box.blur());
}
startBox.addEventListener("change", () => setAnalysis({ start: startBox.value as Analysis["start"] }));
csvButton.addEventListener("click", () => {
  if (answer && "played" in answer) download(answer.played.csv(), "csv", "text/csv");
});
titleBox.addEventListener("input", () => edit({ ...history.present, title: titleBox.value }, "title"));
titleBox.addEventListener("blur", () => history.endGroup());
titleBox.addEventListener("keydown", (e) => e.key === "Enter" && titleBox.blur());
small.addEventListener("change", () => editor.setTool("select"));

document.addEventListener("pointerdown", () => delete document.body.dataset.keyboard, true);
document.addEventListener("keydown", (e) => {
  document.body.dataset.keyboard = "";
  const command = e.ctrlKey || e.metaKey;
  if (command && e.key === "Enter") {
    e.preventDefault();
    return run();
  }
  if (e.target instanceof HTMLInputElement || e.target instanceof HTMLSelectElement || e.target instanceof HTMLTextAreaElement || document.querySelector("[popover]:popover-open")) return;
  if (command && !e.altKey && e.key.toLowerCase() === "z") {
    e.preventDefault();
    return e.shiftKey ? redo() : undo();
  }
  if (command && !e.altKey && e.key.toLowerCase() === "y") {
    e.preventDefault();
    return redo();
  }
  if (command && !e.altKey && !e.shiftKey) {
    const letter = e.key.toLowerCase();
    if (letter === "a" && editor.canDraw()) {
      e.preventDefault();
      return editor.selectAll();
    }
    // Text that is selected on the page is what the reader wants to copy.
    const wanted = editor.chosen !== undefined && String(getSelection()) === "";
    if ((letter === "c" || letter === "x") && wanted) {
      e.preventDefault();
      return copy(letter === "x");
    }
    if (letter === "d" && editor.chosen) {
      e.preventDefault();
      return duplicate();
    }
  }
  if (!command && !e.altKey && e.key.toLowerCase() === "j" && editor.canDraw()) {
    e.preventDefault();
    return importArea.showPopover();
  }
  if (!command && !e.altKey && editor.key(e)) e.preventDefault();
});
document.addEventListener("paste", (e) => {
  if (e.target instanceof HTMLInputElement || e.target instanceof HTMLTextAreaElement || document.querySelector("[popover]:popover-open")) return;
  const text = kept ?? e.clipboardData?.getData("text/plain") ?? "";
  if (text === "") return;
  e.preventDefault();
  paste(text, editor.pointer);
});

// ---- Examples, files and links

const examples = element<HTMLElement>("examples");
for (const { drawing, live: runs } of EXAMPLES) {
  const button = make("button", { type: "button", textContent: drawing.title });
  button.addEventListener("click", () => {
    examples.hidePopover();
    open(drawing, true);
    if (runs && !live.running) startLive();
    render();
    save();
  });
  examples.append(button);
}
element("blank").addEventListener("click", () => {
  examples.hidePopover();
  open(EMPTY, false);
  save();
});

const share = element<HTMLElement>("share");
const linkBox = element<HTMLInputElement>("link");
const copyButton = element<HTMLButtonElement>("copy");
const licence = element<HTMLElement>("licence");
const shareNote = element<HTMLElement>("share-note");
share.addEventListener("beforetoggle", (e) => {
  if ((e as ToggleEvent).newState !== "open") return;
  copyButton.textContent = "Copy link";
  linkBox.value = "";
  void toLink(history.present).then((code) => {
    const link = `${location.origin}${location.pathname}#c=${code}${live.running ? "&live" : ""}`;
    const fits = link.length <= MAX_LINK;
    linkBox.value = fits ? link : "";
    linkBox.disabled = copyButton.disabled = !fits;
    const models = modelsInUse(history.present);
    licence.hidden = models.length === 0;
    licence.textContent = `This circuit holds the model of ${models.map((m) => m.name).join(" and ")}. If a manufacturer wrote it, its licence may not let you pass it on. Check that before you share a link or a file.${models.map((m) => (m.notice ? ` ${m.name}: ${m.notice}` : "")).join("")}`;
    shareNote.textContent = fits
      ? "The whole circuit is in the link. Nothing is uploaded."
      : `This circuit is too large for a link${models.length > 0 ? ", because its models are in it" : ""}. Download it instead.`;
  });
});
copyButton.addEventListener("click", async () => {
  try {
    await navigator.clipboard.writeText(linkBox.value);
    copyButton.textContent = "Copied";
  } catch {
    linkBox.select();
    shareNote.textContent = "Copying is blocked here. The link is selected, so copy it with the keyboard.";
  }
});

function download(text: string | Blob, extension: string, type: string): void {
  const name = history.present.title.replace(/[^\p{L}\p{N}]+/gu, "-").replace(/^-|-$/g, "").toLowerCase() || "circuit";
  const link = make("a", { href: URL.createObjectURL(new Blob([text], { type })), download: `${name}.${extension}` });
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 1000);
}
element("download").addEventListener("click", () => download(serialise(history.present), "komvos.json", "application/json"));
element("download-netlist").addEventListener("click", () => {
  const title = history.present.title.replace(/[^\p{L}\p{N} .,()-]/gu, "");
  // With a time chosen by the solver, only the solver knows it.
  const { type, stop, start, from, to } = history.present.analysis;
  const seconds = parseValue(stop) ?? (answer && "played" in answer ? chosenStop(answer.played) : undefined) ?? 0;
  const plan = planSweep(history.present);
  const extra = type === "ac" ? [`.ac dec 20 ${sweepEnds(from, to).join(" ")}`] : type === "transient" && seconds > 0
    ? [`.tran ${Number((seconds / 100).toPrecision(12))} ${seconds}${start === "zero" ? " uic" : ""}`, ...(wantsSpectrum(history.present.analysis) && planSpectrum(history.present).frequency ? [`.four ${planSpectrum(history.present).frequency}`] : [])] : [];
  const notes = modelsInUse(history.present).flatMap((m) => [...(m.notice ? [`* ${m.name}: ${m.notice}`] : []), ...m.missing.map((what) => `* ${m.name} is approximate: ${what}`)]);
  download(`* ${title}\n${notes.map((line) => `${line.replace(/\s+/g, " ")}\n`).join("")}${toNetlist(forSweep(history.present, plan), undefined, [...extra, ...plan?.lines ?? []])}`, "cir", "text/plain");
});

// ---- Parts from model files

const importArea = element<HTMLElement>("import");
/** Made when first needed, and apart from the others: a strange file must not disturb a run. */
let reader: Solver | undefined;
async function ask<T>(question: (reader: Solver) => Promise<T>): Promise<T> {
  reader ??= new Solver();
  const mine = reader, timer = setTimeout(() => mine.cancel(), 20_000);
  try {
    return await question(mine);
  } catch (error) {
    throw error instanceof Cancelled ? new Error("it takes too long. Try with only the model that you need") : error;
  } finally {
    clearTimeout(timer);
  }
}
new Importer(importArea, {
  read: (text) => ask((mine) => mine.readModels(text)),
  place(value, model) {
    importArea.hidePopover();
    editor.importing = { value, model };
    editor.setTool("SUB");
  },
  present: () => modelsInUse(history.present).map((model) => ({ model, value: history.present.parts.find((p) => modelOf(history.present, p) === model)!.value })),
});
importArea.addEventListener("toggle", (e) => { if ((e as ToggleEvent).newState === "open") importArea.querySelector<HTMLElement>("button")?.focus(); });

// ---- Pictures

const pictureChoice = element<HTMLElement>("picture-what");
const curvesOnShow = (): boolean => !lower.hidden && (!plotArea.hidden || !liveArea.hidden);
share.addEventListener("beforetoggle", () => { pictureChoice.hidden = !curvesOnShow(); });

/** The drawing and the curves as they are now, on white paper. */
function picture(): Picture {
  const what = pictureChoice.querySelector<HTMLInputElement>("input:checked")!.value, curves = curvesOnShow() && what !== "drawing";
  const played = answer && "played" in answer && following ? answer.played : undefined;
  const when = live.running ? `Values at ${engineering(scope.moment, "s", 4)}` : played && history.present.analysis.type !== "dc" ? `Values at ${place(played)}` : "";
  return pictureOf({
    ...((!curves || what !== "curves") && { drawing: { image: editor.picture(), note: [when, shortfalls(history.present).length > 0 && "Approximate: a model lacks something that its file asks for"].filter((t) => t).join(". ") } }),
    ...(curves && { curves: liveArea.hidden ? plot.picture() : scope.picture() }),
  });
}
const savePicture = async (kind: "png" | "svg"): Promise<void> => {
  share.hidePopover();
  try {
    const made = picture();
    if (kind === "svg") download(await toSvg(made, history.present.title), "svg", "image/svg+xml");
    else download(await toPng(made), "png", "image/png");
  } catch {
    hint = "This browser could not make the picture.";
    render();
  }
};
element("picture-png").addEventListener("click", () => void savePicture("png"));
element("picture-svg").addEventListener("click", () => void savePicture("svg"));
element("picture-print").addEventListener("click", () => {
  share.hidePopover();
  print();
});
// The same page for whoever prints from the browser's own menu.
const paper = element<HTMLElement>("paper");
addEventListener("beforeprint", () => {
  if (history.present.parts.length > 0) paper.replaceChildren(make("h1", { textContent: history.present.title }), picture().root);
});
addEventListener("afterprint", () => paper.replaceChildren());

const filePicker = element<HTMLInputElement>("file");
element("open-file").addEventListener("click", () => filePicker.click());
filePicker.addEventListener("change", async () => {
  const file = filePicker.files?.[0];
  filePicker.value = "";
  if (!file) return;
  share.hidePopover();
  try {
    open(parseFile(await file.text()), true);
    save();
  } catch (error) {
    refuse(error);
  }
});

function refuse(error: unknown): void {
  hint = error instanceof BadFile ? error.message : "This circuit could not be opened.";
  render();
}

async function openLink(): Promise<void> {
  const [, code, running] = /^#c=([\w-]+)(&live)?$/.exec(location.hash) ?? [];
  if (!code) return;
  try {
    // Not saved until it is edited, so looking at a link does not replace your
    // own circuit. Undo goes back to that one.
    open(await fromLink(code), true);
    if (running && !live.running) {
      startLive();
      render();
    }
  } catch (error) {
    refuse(error);
  }
}
window.addEventListener("hashchange", () => void openLink());

function restore(): Drawing | undefined {
  try {
    // Tabs share the saved circuit, so it may be another tab's.
    const saved = sessionStorage.getItem(RELOAD_KEY) ?? localStorage.getItem(STORAGE_KEY);
    sessionStorage.removeItem(RELOAD_KEY);
    return saved === null ? undefined : parseFile(saved);
  } catch {
    return undefined;
  }
}
const saved = restore();
// Starting points are not edits, so there is nothing to undo.
history.present = normalise(saved ?? EXAMPLES[1]!.drawing);
following = history.present.parts.length > 0;
render();
editor.fit();
void openLink();

offerInstall(element<HTMLButtonElement>("install"));
void startOffline({
  ready: () => { element<HTMLElement>("offline").hidden = false; },
  update: (load) => {
    const button = document.createElement("button");
    button.type = "button";
    button.textContent = "Load it";
    button.addEventListener("click", () => {
      try {
        // A circuit from a link is still in the address, and opens from there.
        if (!location.hash) sessionStorage.setItem(RELOAD_KEY, serialise(history.present));
      } catch {
        hint = "This circuit could not be kept. Download it first (Share), then close and open Komvos.";
        return render();
      }
      button.disabled = true;
      load();
    });
    element("update").replaceChildren("A new version is ready. Your circuit stays.", button);
  },
});
