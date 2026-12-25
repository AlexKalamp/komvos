import "@fontsource/barlow/latin-400.css";
import "@fontsource/barlow/latin-500.css";
import "@fontsource/barlow/latin-600.css";
import "./style.css";
import { type Analysis, type Drawing, EMPTY, normalise } from "./circuit/drawing";
import { setValue } from "./circuit/edit";
import { EXAMPLES } from "./circuit/examples";
import { BadFile, fromLink, parseFile, serialise, stopProblem, sweepEnds, sweepProblem, toLink } from "./circuit/file";
import { History } from "./circuit/history";
import { drawnPart, drawnParts, findNets, toNetlist } from "./circuit/netlist";
import { hasModel, parseValue, tidyValue } from "./circuit/value";
import { engineering } from "./format";
import { type DcResult, type Job, isAc, isTransient } from "./protocol";
import { offerInstall, startOffline } from "./offline";
import { Cancelled, Solver } from "./solver";
import { Editor, type Selection, type Tool } from "./ui/editor";
import { type Explained, Maths } from "./ui/maths";
import { Panel, make } from "./ui/panel";
import { Plot } from "./ui/plot";
import { type Played, Readings, Recording, Sweep, dcMoment } from "./ui/results";

function element<T extends Element>(id: string): T {
  const found = document.getElementById(id);
  if (!found) throw new Error(`missing element #${id}`);
  return found as unknown as T;
}

const STORAGE_KEY = "komvos.circuit";
/** What this tab shows, while it loads a new version of the site. */
const RELOAD_KEY = "komvos.reload";
/** Longer links break in some mail and chat programs. */
const MAX_LINK = 8000;

const titleBox = element<HTMLInputElement>("title");
const runButton = element<HTMLButtonElement>("run");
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
const csvButton = element<HTMLButtonElement>("csv");
const small = matchMedia("(max-width: 640px)");

// ---- State

const history = new History(EMPTY);
let preview: Drawing | undefined;
let selection: Selection;
/** True after Run: results then follow every edit. */
let live = false;
/** The latest answer and the exact job it belongs to. */
let answer: { key: string } & ({ dc: DcResult } | { played: Recording | Sweep } | { problem: string }) | undefined;
let solving: string | undefined;
let slow = false;
let hint = "";

/** The equations on show, and what they belong to. */
let explained: { key: string } & ({ about: Explained } | { problem: string }) | undefined;
let explaining = false;
/** Made when first needed. Separate, so that looking at the maths never
 *  interrupts the main run. */
let explainer: Solver | undefined;

const solver = new Solver();
const maths = new Maths(mathsArea);

const editor = new Editor(element<SVGSVGElement>("canvas"), () => !small.matches, {
  edit,
  select(next) {
    selection = next;
    hint = "";
    render();
  },
  toolChanged(tool) {
    for (const button of document.querySelectorAll<HTMLButtonElement>("[data-tool-button]"))
      button.setAttribute("aria-pressed", String(button.dataset.toolButton === tool));
    hint = "";
    render();
  },
  hint(text) {
    hint = text;
    render();
  },
  preview(next) {
    preview = next;
    render();
  },
  editValue: () => panel.focusValue(),
});

const panel = new Panel(element("panel"), {
  value(name, change) {
    const part = history.present.parts.find((p) => p.name === name);
    if (part) edit(setValue(history.present, name, change(part.value)), `value:${name}`);
  },
  valueDone() {
    history.endGroup();
    render();
  },
  rotate: () => editor.rotate(),
  remove: () => editor.remove(),
});

const plot = new Plot(element<SVGSVGElement>("waves"), element("legend"), element("cursor"), {
  // The drawing shows the moment under the cursor. Once per frame is enough.
  moved() {
    if (moving) return;
    moving = true;
    requestAnimationFrame(() => {
      moving = false;
      render();
    });
  },
});
let moving = false;

function edit(next: Drawing, group?: string): void {
  history.push(next, group);
  changed();
}

/** Call after any change to history.present. */
function changed(): void {
  hint = "";
  if (selection && "wires" in selection) selection = undefined; // wires are renumbered by edits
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
  live = run;
  plot.reset();
  editor.setTool("select");
  render();
  editor.fit();
}

// ---- Solving

function jobFor(d: Drawing, netlist: string): Job {
  const { type, stop, start, from, to } = d.analysis;
  if (type === "dc") return { netlist };
  if (type === "ac") {
    const [low, high] = sweepEnds(from, to);
    return { netlist, ac: { start: low, stop: high } };
  }
  return { netlist, transient: { stop: parseValue(stop) ?? 0, steady: start === "steady" } };
}

function solve(job: Job, key: string): void {
  solving = key;
  // Only mention it if it takes long enough to notice.
  const timer = setTimeout(() => {
    slow = true;
    render();
  }, 300);
  solver.solve(job).then(
    (result) => {
      answer = isTransient(result) ? { key, played: new Recording(result, job.netlist) } : isAc(result) ? { key, played: new Sweep(result, job.netlist) } : { key, dc: result };
    },
    (error: unknown) => {
      if (error instanceof Cancelled) live = false;
      else answer = { key, problem: `The solver stopped: ${error instanceof Error ? error.message : String(error)}` };
    },
  ).finally(() => {
    clearTimeout(timer);
    slow = false;
    solving = undefined;
    render(); // solves again if the circuit changed meanwhile
  });
}

function explain(job: Job, key: string, value: number, at: string): void {
  explaining = true;
  explainer ??= new Solver();
  explainer.explain(job, value).then(
    (equations) => {
      explained = equations.status === "failed" ? { key, problem: "There are no equations to show here." }
        : { key, about: { equations, mode: job.ac ? "ac" : job.transient ? "transient" : "dc", at } };
    },
    (error: unknown) => { explained = { key, problem: `The solver stopped: ${error instanceof Error ? error.message : String(error)}` }; },
  ).finally(() => {
    explaining = false;
    render(); // asks again if the cursor moved on meanwhile
  });
}

const FRIENDLY: Record<string, string> = {
  "no-ground": "The circuit has no ground. Add one and wire it to the point you want to call 0 V.",
  "no-ac-source": "No source has an AC amplitude, so there is no signal to follow. Click the source that is the input and give it one, such as 1.",
};

// ---- Showing

function render(): void {
  const drawing = preview ?? history.present;
  const nets = findNets(drawing);
  const job = jobFor(drawing, toNetlist(drawing, nets));
  const jobKey = JSON.stringify(job);
  const hasParts = drawing.parts.some((p) => p.kind !== "G");
  if (live && hasParts && !solving && answer?.key !== jobKey) solve(job, jobKey);

  // An answer is shown only for the exact circuit it was worked out for.
  const current = live && hasParts && answer?.key === jobKey ? answer : undefined;
  const played = current && "played" in current ? current.played : undefined;
  const result = played?.result ?? (current && "dc" in current ? current.dc : undefined);
  const failed = result?.status === "failed" ? result : undefined;
  showAnalysis(drawing.analysis, failed ? undefined : played, solving !== undefined && !slow);
  const moment = !result || failed ? undefined : played ? played.at(plot.position) : dcMoment(result as DcResult);
  const readings = moment && new Readings(moment, nets);

  showMaths(job, jobKey, result && !failed ? { played } : undefined, selection && "part" in selection ? selection.part : undefined);

  const selectedPart = selection && "part" in selection ? selection.part : undefined;
  const part = drawing.parts.find((p) => p.name === selectedPart);
  if (!preview) editor.setBase(drawing);
  editor.show({
    drawing, nets, readings,
    selectedPart: part?.name,
    selectedWires: new Set(selection && "wires" in selection && !preview ? selection.wires : []),
    badParts: new Set(failed?.diagnostics.flatMap((d) => d.parts.map(drawnPart))),
    // For a source loop the sources say it all: colouring its nodes would
    // paint most of the drawing.
    badNets: new Set(failed?.diagnostics.filter((d) => d.code === "floating-node").flatMap((d) => d.nodes)),
  });

  if (part) panel.showPart(part, readings?.part(part), played && !failed ? `at ${played.view.describe(plot.position)}` : undefined, drawing.analysis.type === "ac");
  else if (selection && "wires" in selection) panel.showWire();
  else if (editor.tool === "wire")
    panel.showText("New wire", "Click a pin to start and another to finish.", "Click empty grid to add a corner. Esc cancels.");
  else if (editor.tool !== "select")
    panel.showText("New part", "Click the grid to place it.", "Space rotates it. Esc stops placing.");
  else if (small.matches) panel.showText("Circuit", "Tap a part to see its readings. To draw, open this page on a larger screen.");
  else panel.showText("Circuit", "Click a part to see and change its value.", "Drag a part to move it. Drag the background to look around.");

  const lines: string[] = [];
  status.className = "";
  if (hint) lines.push(hint);
  else if (!hasParts) lines.push("Choose a part, then click the grid to place it. Or open an example.");
  else if (slow) lines.push("Running");
  else if (current && "problem" in current) {
    status.className = "bad";
    lines.push(current.problem);
  } else if (failed) {
    status.className = "bad";
    for (const d of failed.diagnostics) lines.push(FRIENDLY[d.code] ?? drawnParts(d.message[0]!.toUpperCase() + d.message.slice(1)) + ".");
  } else if (result?.status === "warning") {
    status.className = "warn";
    lines.push(`Solved, but take care: ${result.diagnostics.map((d) => drawnParts(d.message)).join("; ")}.`);
  } else if (played) lines.push(`${played.summary} Currents balance at every node.` +
      (played instanceof Sweep && drawing.parts.some((p) => hasModel(p.kind))
        ? " Diodes, transistors and op-amps count as straight lines here, so read the sizes as gains, not as voltages the circuit can reach." : ""));
  else if (result) lines.push("Solved. Currents balance at every node.");
  else if (!live) lines.push("Press Run to see voltages and currents.");
  // While a quick solve is under way, leave the last message alone.
  if (lines.length > 0 && lines.join("\n") !== [...status.children].map((c) => c.textContent).join("\n"))
    status.replaceChildren(...lines.map((textContent) => make("p", { textContent })));

  runButton.textContent = slow ? "Cancel" : "Run";
  runButton.disabled = !hasParts;
  undoButton.disabled = !history.canUndo;
  redoButton.disabled = !history.canRedo;
  if (document.activeElement !== titleBox) titleBox.value = drawing.title;
  document.title = drawing.title ? `${drawing.title} | Komvos` : "Komvos";
  showScale(readings);
}

/** pending: a new answer is due any moment, so keep the old curves, faded. */
function showAnalysis({ type, stop, start, from, to }: Analysis, played: Played | undefined, pending: boolean): void {
  for (const button of document.querySelectorAll<HTMLButtonElement>("[data-analysis]"))
    button.setAttribute("aria-pressed", String(button.dataset.analysis === type));
  const visible = type !== "dc";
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
  if (!visible || played || !pending) plot.show(visible ? played?.view : undefined);
  if (played instanceof Recording) stopBox.placeholder = `${engineering(played.result.stop, "s", 4)} (chosen for you)`;
  else if (!pending) stopBox.placeholder = "chosen for you";
}

function showSettingProblem(type: Analysis["type"]): void {
  const problem = type === "ac" ? sweepProblem(tidyValue(fromBox.value), tidyValue(toBox.value)) : stopProblem(tidyValue(stopBox.value));
  stopNote.textContent = problem ?? "";
  for (const box of [stopBox, fromBox, toBox]) box.setAttribute("aria-invalid", String(problem !== undefined));
}

/** solved: there is an answer on show for this job. */
function showMaths(job: Job, jobKey: string, solved: { played: Played | undefined } | undefined, part: string | undefined): void {
  if (mathsArea.hidden) return;
  if (!solved) {
    // A new answer is due any moment, so keep the old equations, faded.
    mathsArea.classList.toggle("pending", solving !== undefined);
    if (solving === undefined) maths.showText("Once the circuit is solved, its equations appear here.");
    return;
  }
  const { played } = solved;
  const value = played ? played.value(plot.position) : 0;
  const key = `${value} ${jobKey}`;
  if (explained?.key !== key && !explaining) explain(job, key, value, played?.view.describe(plot.position) ?? "");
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
  live = true;
  if (answer && "problem" in answer) answer = undefined; // try again
  render();
};
const undo = (): void => { history.undo(); changed(); };
const redo = (): void => { history.redo(); changed(); };
runButton.addEventListener("click", run);
undoButton.addEventListener("click", undo);
redoButton.addEventListener("click", redo);
element("fit").addEventListener("click", () => editor.fit());
element("zoom-in").addEventListener("click", () => editor.zoom(1.25));
element("zoom-out").addEventListener("click", () => editor.zoom(0.8));
for (const button of document.querySelectorAll<HTMLButtonElement>("[data-tool-button]"))
  button.addEventListener("click", () => editor.setTool(button.dataset.toolButton as Tool));
const setAnalysis = (change: Partial<Analysis>, group?: string): void =>
  edit({ ...history.present, analysis: { ...history.present.analysis, ...change } }, group);
for (const button of document.querySelectorAll<HTMLButtonElement>("[data-analysis]"))
  button.addEventListener("click", () => {
    const type = button.dataset.analysis as Analysis["type"];
    if (type !== history.present.analysis.type) setAnalysis({ type });
  });
mathsButton.addEventListener("click", () => {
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
for (const box of [stopBox, fromBox, toBox]) {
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
  if (e.target instanceof HTMLInputElement || e.target instanceof HTMLSelectElement || document.querySelector("[popover]:popover-open")) return;
  if (command && !e.altKey && e.key.toLowerCase() === "z") {
    e.preventDefault();
    return e.shiftKey ? redo() : undo();
  }
  if (command && !e.altKey && e.key.toLowerCase() === "y") {
    e.preventDefault();
    return redo();
  }
  if (!command && !e.altKey && editor.key(e)) e.preventDefault();
});

// ---- Examples, files and links

const examples = element<HTMLElement>("examples");
for (const { drawing } of EXAMPLES) {
  const button = make("button", { type: "button", textContent: drawing.title });
  button.addEventListener("click", () => {
    examples.hidePopover();
    open(drawing, true);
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
const shareNote = element<HTMLElement>("share-note");
share.addEventListener("beforetoggle", (e) => {
  if ((e as ToggleEvent).newState !== "open") return;
  copyButton.textContent = "Copy link";
  linkBox.value = "";
  void toLink(history.present).then((code) => {
    const link = `${location.origin}${location.pathname}#c=${code}`;
    const fits = link.length <= MAX_LINK;
    linkBox.value = fits ? link : "";
    linkBox.disabled = copyButton.disabled = !fits;
    shareNote.textContent = fits
      ? "The whole circuit is in the link. Nothing is uploaded."
      : "This circuit is too large for a link. Download it instead.";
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

function download(text: string, extension: string, type: string): void {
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
  const seconds = parseValue(stop) ?? (answer && "played" in answer && answer.played instanceof Recording ? answer.played.result.stop : 0);
  const extra = type === "ac" ? [`.ac dec 20 ${sweepEnds(from, to).join(" ")}`] : type === "transient" && seconds > 0
    ? [`.tran ${Number((seconds / 100).toPrecision(12))} ${seconds}${start === "zero" ? " uic" : ""}`] : [];
  download(`* ${title}\n${toNetlist(history.present, undefined, extra)}`, "cir", "text/plain");
});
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
  const code = /^#c=([\w-]+)$/.exec(location.hash)?.[1];
  if (!code) return;
  try {
    // Not saved until it is edited, so looking at a link does not replace your
    // own circuit. Undo goes back to that one.
    open(await fromLink(code), true);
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
live = history.present.parts.length > 0;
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
