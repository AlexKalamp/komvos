import { engineering } from "./format";
import type { DcResult } from "./protocol";
import { Cancelled, Solver } from "./solver";
import "./style.css";

const circuits = import.meta.glob<string>("../../validation/{circuits,errors}/*.cir", {
  query: "?raw", import: "default", eager: true,
});

function element<T extends HTMLElement>(id: string): T {
  const found = document.getElementById(id);
  if (!found) throw new Error(`missing element #${id}`);
  return found as T;
}
const examples = element<HTMLSelectElement>("examples");
const netlist = element<HTMLTextAreaElement>("netlist");
const run = element<HTMLButtonElement>("run");
const cancel = element<HTMLButtonElement>("cancel");
const output = element<HTMLElement>("output");

const solver = new Solver();

// Everything is added as text, never as HTML: netlists may come from others.
function make(tag: string, text = "", className = ""): HTMLElement {
  const node = document.createElement(tag);
  node.textContent = text;
  if (className) node.className = className;
  return node;
}

function table(caption: string, rows: [string, string][]): HTMLElement {
  const node = make("table");
  node.append(make("caption", caption));
  const body = make("tbody");
  for (const [name, value] of rows) {
    const row = make("tr");
    const heading = make("th", name);
    heading.setAttribute("scope", "row");
    row.append(heading, make("td", value));
    body.append(row);
  }
  node.append(body);
  return node;
}

function showStatus(status: string, text: string = status): void {
  output.replaceChildren(make("p", text, `status ${status}`));
}

function show(r: DcResult, milliseconds: number): void {
  showStatus(r.status, { solved: "Solved", warning: "Solved, with a warning", failed: "Failed: no result" }[r.status]);
  if (r.diagnostics.length > 0) {
    const list = make("ul", "", "diagnostics");
    for (const d of r.diagnostics) list.append(make("li", (d.line > 0 ? `Line ${d.line}: ` : "") + d.message));
    output.append(list);
  }
  if (r.status === "failed") return;
  output.append(
    table("Node voltages", r.nodes.map((name, i) => [name, engineering(r.voltages[i]!, "V")])),
    table("Part currents", r.parts.map((name, i) => [name, engineering(r.currents[i]!, "A")])),
    make("p", "Current is positive when it enters a part at its first node, so a source that delivers power " +
      "shows a negative current.", "note"),
    make("p", `${r.unknowns} unknowns, solved in ${milliseconds.toFixed(1)} ms. Worst current imbalance at a node ` +
      `${r.kclError.toExponential(1)} A, estimated relative error ${r.estimatedError.toExponential(1)}.`, "note"),
  );
}

function setRunning(running: boolean): void {
  cancel.disabled = !running;
  output.setAttribute("aria-busy", String(running));
}

let latest = 0;
async function solve(): Promise<void> {
  const mine = ++latest;
  setRunning(true);
  showStatus("running", "Running");
  try {
    const { result, milliseconds } = await solver.solve(netlist.value);
    show(result, milliseconds);
  } catch (error) {
    if (mine !== latest) return; // replaced by a newer run
    if (error instanceof Cancelled) showStatus("cancelled", "Cancelled");
    else showStatus("failed", `The solver stopped: ${error instanceof Error ? error.message : String(error)}`);
  }
  setRunning(false);
}

const groups = { circuits: "Circuits", errors: "Circuits with mistakes" };
for (const [folder, label] of Object.entries(groups)) {
  const group = document.createElement("optgroup");
  group.label = label;
  for (const path of Object.keys(circuits).filter((p) => p.includes(`/${folder}/`)).sort())
    group.append(new Option(path.split("/").pop()!.replace(".cir", ""), path));
  examples.append(group);
}
function loadExample(): void {
  netlist.value = circuits[examples.value] ?? "";
  void solve();
}

examples.addEventListener("change", loadExample);
run.addEventListener("click", () => void solve());
cancel.addEventListener("click", () => solver.cancel());
netlist.addEventListener("keydown", (event) => {
  if (event.key === "Enter" && (event.ctrlKey || event.metaKey)) void solve();
});
loadExample();
