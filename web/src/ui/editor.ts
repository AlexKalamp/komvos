// The drawing area: turns pointer and keyboard actions into edits.
import { type Drawing, type Kind, type Part, type Point, type Wire, connects, key, onWire, pins, same } from "../circuit/drawing";
import { DEFAULTS, addPart, addWires, isFree, nextName, nextNet, removePart, removeWires, replacePart, wireRun } from "../circuit/edit";
import { type Group, groupOf, groupWithin, moveGroup, removeGroup, spanOf, toggled, turnGroup, wiresOf } from "../circuit/group";
import { type Model, addModel, mainPin, readPlaced, writePlaced } from "../circuit/imported";
import { route } from "../circuit/route";
import { type Clip, type ClipName, instrumentsOf, isClip, isInstrument, nearestPin, probesOf } from "../live/instruments";
import { numberOf } from "../circuit/value";
import { type Scene, STEP, clipMark, drawScene, svg, symbol } from "./draw";

export type Tool = "select" | "wire" | Kind;
export type Selection = { part: string } | { wires: readonly number[] } | { group: Group } | undefined;

export interface EditorEvents {
  edit(next: Drawing): void;
  select(selection: Selection): void;
  toolChanged(tool: Tool): void;
  hint(text: string): void;
  /** The drawing as it would be if the current drag ended now, and where the dragged group is in it. */
  preview(next: Drawing | undefined, group?: Group): void;
  editValue(): void;
  /** A click on a switch, while the circuit runs. */
  flip(part: string): void;
  /** The slider of a potentiometer is being dragged while the circuit runs. percent: undefined at the end. */
  slide(part: string, percent: number | undefined): void;
  /** Clip something to a pin of a part, or take it off. */
  clip(name: ClipName, place: Clip | undefined): void;
}

const hasCurrent = ({ kind, ...part }: Part): boolean => (kind !== "SUB" || mainPin({ kind, ...part }) !== undefined) && kind !== "G" && kind !== "N" && kind !== "O" && kind !== "U" && kind !== "TIMER";

/** Makes one drawing the same as another, and keeps every element that can stay. */
function follow(old: Element, next: Element): void {
  for (const { name } of [...old.attributes]) if (!next.hasAttribute(name)) old.removeAttribute(name);
  for (const { name, value } of next.attributes) if (old.getAttribute(name) !== value) old.setAttribute(name, value);
  const mine = [...old.childNodes];
  [...next.childNodes].forEach((node, i) => {
    const now = mine[i];
    if (!now) old.append(node);
    else if (now.nodeName !== node.nodeName) now.replaceWith(node);
    else if (now instanceof Element) follow(now, node as Element);
    else if (now.nodeValue !== node.nodeValue) now.nodeValue = node.nodeValue;
  });
  for (const extra of mine.slice(next.childNodes.length)) extra.remove();
}

export class Editor {
  #tool: Tool = "select";
  #rotation = Object.fromEntries(Object.entries(DEFAULTS).map(([kind, { rot }]) => [kind, rot])) as Record<Kind, number>;
  /** The grid point under the pointer, or moved with the arrow keys. */
  #cursor: Point | undefined;
  #wire: { fixed: Wire[]; from: Point } | undefined;
  #drag:
    | { kind: "pan"; x: number; y: number; cx: number; cy: number; moved: boolean }
    | { kind: "part"; part: Part; grab: Point; next?: Drawing }
    | { kind: "slide"; part: Part; x: number; y: number; from: number }
    | { kind: "clip"; name: ClipName; moved: boolean }
    | { kind: "group"; group: Group; grab: Point; on: Selection; next?: { drawing: Drawing; group: Group } }
    /** A box that selects what is in it. from: a corner, in units of the drawing. */
    | { kind: "box"; from: Point; x: number; y: number; before: Group | undefined; moved: boolean }
    /** A click that is dealt with already. */
    | { kind: "done" }
    | undefined;
  /** The circuit is running, so its switches and sliders can be worked. */
  live = false;
  /** Whether the instrument tools clip on, rather than place a part. */
  clipOn = true;
  /** What the clip tool puts down next. */
  #clipNext: ClipName = "probe-0";
  /** What the tool for imported parts places. */
  importing: { value: string; model: Model } | undefined;
  #view = { cx: 0, cy: 0, scale: 1 };
  #scene: Scene | undefined;
  /** Several parts and wires that are chosen together, set by the page on every change. */
  #group: Group | undefined;
  /** Where the pointer last was over the drawing: a copy is pasted there. */
  #pointer: Point | undefined;
  /** While focus returns to an element that was redrawn. Nobody chose it anew. */
  #refocusing = false;
  readonly #content = svg("g");
  readonly #overlay = svg("g", { "pointer-events": "none" });
  readonly #dots = svg("rect", { fill: "url(#grid)" });

  constructor(readonly root: SVGSVGElement, readonly canDraw: () => boolean, readonly events: EditorEvents) {
    root.append(
      svg("defs", {}, svg("pattern", { id: "grid", width: STEP, height: STEP, patternUnits: "userSpaceOnUse", x: -STEP / 2, y: -STEP / 2 },
        svg("circle", { cx: STEP / 2, cy: STEP / 2, r: 1, class: "grid" }))),
      this.#dots, this.#content, this.#overlay);
    root.addEventListener("pointerdown", (e) => this.#down(e));
    // The middle button would start scrolling the page.
    root.addEventListener("mousedown", (e) => e.button === 1 && e.preventDefault());
    root.addEventListener("pointermove", (e) => this.#move(e));
    root.addEventListener("pointerup", (e) => this.#up(e));
    root.addEventListener("pointercancel", () => this.#cancelDrag());
    root.addEventListener("pointerleave", () => {
      this.#pointer = undefined;
      if (!this.#drag) this.#setCursor(undefined);
    });
    root.addEventListener("dblclick", (e) => this.#tool === "select" && this.#partAt(e) && !(this.live && this.#partAt(e)!.kind === "S") && this.events.editValue());
    root.addEventListener("focusin", (e) => {
      const name = (e.target as Element).closest<SVGElement>("[data-part]")?.dataset.part;
      if (name && this.#tool === "select" && !this.#drag && !this.#refocusing && name !== this.#scene?.selectedPart) this.events.select({ part: name });
    });
    root.addEventListener("wheel", (e) => {
      e.preventDefault();
      // Pinching a trackpad arrives as a wheel event with ctrlKey set.
      if (e.ctrlKey || e.metaKey) this.zoom(Math.exp(-e.deltaY / 200), e);
      else this.#lookAt(this.#view.cx + e.deltaX / this.#view.scale, this.#view.cy + e.deltaY / this.#view.scale);
    }, { passive: false });
    new ResizeObserver(() => this.#applyView()).observe(root);
  }

  get tool(): Tool { return this.#tool; }

  setTool(tool: Tool): void {
    this.#tool = tool;
    this.#wire = undefined;
    if (this.clipping) this.#clipNext = tool === "U" ? "red" : tool === "A" ? "clamp" : this.#freeChannel() ?? "probe-3";
    if (tool !== "select") this.events.select(undefined);
    this.root.dataset.tool = tool;
    this.events.toolChanged(tool);
    this.#drawOverlay();
  }

  /** The tool in hand clips something on. */
  get clipping(): boolean { return this.clipOn && this.#tool !== "select" && this.#tool !== "wire" && isInstrument(this.#tool); }
  get clipNext(): ClipName { return this.#clipNext; }

  /** Moves one certain channel with the next click. */
  pickClip(name: ClipName): void {
    this.setTool(name === "clamp" ? "A" : name === "red" || name === "black" ? "U" : "O");
    this.#clipNext = name;
    // On a phone the drawing may have scrolled away.
    this.root.parentElement!.scrollIntoView({ block: "nearest" });
    this.events.toolChanged(this.#tool);
  }

  #freeChannel(): ClipName | undefined {
    const scene = this.#scene, free = scene ? probesOf(scene.drawing, scene.nets).indexOf(undefined) : 0;
    return free < 0 ? undefined : `probe-${free as 0 | 1 | 2 | 3}`;
  }

  show(scene: Scene): void {
    this.#scene = scene;
    // Redrawing replaces the focused element, so give focus back.
    const focused = this.root.contains(document.activeElement)
      ? (document.activeElement as SVGElement).dataset.part : undefined;
    const drawn = drawScene(scene), before = this.#content.firstElementChild;
    // While the circuit runs this happens many times a second. New elements each time would lose
    // clicks and focus, so change the ones that are there.
    if (this.live && before) follow(before, drawn);
    else this.#content.replaceChildren(drawn);
    this.#refocusing = true;
    if (focused !== undefined && (document.activeElement as SVGElement).dataset.part !== focused)
      (this.#content.querySelector<SVGElement>(`[data-part="${focused}"]`) ?? this.root).focus({ preventScroll: true });
    this.#refocusing = false;
    this.#drawOverlay();
  }

  // ---- View

  /** The circuit without what only helps to edit it, such as the selection. */
  picture(): SVGElement {
    const scene = this.#scene!;
    return drawScene({ ...scene, selectedPart: undefined, selectedWires: new Set(), group: new Set(), lit: undefined });
  }

  /** Brings a group into view, if part of it is outside. */
  reveal(group: Group): void {
    const d = this.#scene?.drawing;
    if (!d) return;
    const { from, to } = spanOf(d.parts.filter((p) => group.parts.includes(p.name)), group.wires), { width, height } = this.root.getBoundingClientRect(), { cx, cy, scale } = this.#view;
    const inside = (low: number, high: number, middle: number, size: number) => low * STEP > middle - size / 2 / scale && high * STEP < middle + size / 2 / scale;
    if (inside(from[0], to[0], cx, width) && inside(from[1], to[1], cy, height)) return;
    if ((to[0] - from[0] + 4) * STEP * scale > width || (to[1] - from[1] + 4) * STEP * scale > height) this.fit();
    else this.#lookAt((from[0] + to[0]) * STEP / 2, (from[1] + to[1]) * STEP / 2);
  }


  fit(): void {
    const d = this.#scene?.drawing;
    const points = d ? [...d.parts.flatMap((p): Point[] => [...pins(p), [p.x, p.y]]), ...d.wires.flatMap(([a, b, c, e]): Point[] => [[a, b], [c, e]])] : [];
    if (points.length === 0) {
      this.#view = { cx: 0, cy: 0, scale: 1 };
      return this.#applyView();
    }
    const xs = points.map((p) => p[0] * STEP), ys = points.map((p) => p[1] * STEP);
    // Room for labels at the sides, and for one that sticks out further.
    const labels = [...this.#content.querySelectorAll<SVGGElement>(".label")].map((label) => {
      const { x, width } = label.getBBox(), moved = label.transform.baseVal.consolidate()?.matrix.e ?? 0;
      return [x + moved, x + moved + width] as const;
    });
    const x1 = Math.min(Math.min(...xs) - 100, ...labels.map(([left]) => left - 12)), x2 = Math.max(Math.max(...xs) + 100, ...labels.map(([, right]) => right + 12));
    // Labels stand above the highest part, and a ground sign below the lowest.
    const [y1, y2] = [Math.min(...ys) - 42, Math.max(...ys) + 26];
    const { width, height } = this.root.getBoundingClientRect();
    // Room for the buttons above and below.
    const scale = Math.min(1.5, width / (x2 - x1), Math.max(60, height - 96) / (y2 - y1));
    this.#view = { cx: (x1 + x2) / 2, cy: (y1 + y2) / 2, scale: Math.max(0.2, scale) };
    this.#applyView();
  }

  zoom(factor: number, at?: { clientX: number; clientY: number }): void {
    const scale = Math.min(4, Math.max(0.2, this.#view.scale * factor));
    if (at) {
      // Keep the point under the pointer still.
      const box = this.root.getBoundingClientRect();
      const dx = at.clientX - box.x - box.width / 2, dy = at.clientY - box.y - box.height / 2;
      this.#view.cx += dx / this.#view.scale - dx / scale;
      this.#view.cy += dy / this.#view.scale - dy / scale;
    }
    this.#view.scale = scale;
    this.#applyView();
  }

  #lookAt(cx: number, cy: number): void {
    this.#view.cx = cx;
    this.#view.cy = cy;
    this.#applyView();
  }

  #applyView(): void {
    const { width, height } = this.root.getBoundingClientRect();
    if (width === 0 || height === 0) return;
    const w = width / this.#view.scale, h = height / this.#view.scale;
    const x = this.#view.cx - w / 2, y = this.#view.cy - h / 2;
    this.root.setAttribute("viewBox", `${x} ${y} ${w} ${h}`);
    for (const [name, value] of Object.entries({ x, y, width: w, height: h })) this.#dots.setAttribute(name, String(value));
  }

  /** In units of the drawing. */
  #placeOf(e: { clientX: number; clientY: number }): Point {
    const box = this.root.getBoundingClientRect();
    return [(e.clientX - box.x - box.width / 2) / this.#view.scale + this.#view.cx, (e.clientY - box.y - box.height / 2) / this.#view.scale + this.#view.cy];
  }
  #gridPoint(e: { clientX: number; clientY: number }): Point {
    const [x, y] = this.#placeOf(e);
    return [Math.round(x / STEP), Math.round(y / STEP)];
  }
  /** The grid point under the pointer, if it is over the drawing. */
  get pointer(): Point | undefined { return this.#pointer; }

  // ---- Pointer

  #partAt(e: Event): Part | undefined {
    const name = (e.target as Element).closest<SVGElement>("[data-part]")?.dataset.part;
    return this.#scene?.drawing.parts.find((p) => p.name === name);
  }

  #down(e: PointerEvent): void {
    const scene = this.#scene;
    if (!scene || e.button > 1 || this.#drag) return;
    const point = this.#gridPoint(e);
    if (this.#tool !== "select" && e.button === 0) {
      e.preventDefault();
      this.root.focus({ preventScroll: true });
      this.#setCursor(point);
      return this.#act(point, this.#partAt(e));
    }
    this.root.setPointerCapture(e.pointerId);
    const clip = (e.target as Element).closest<SVGElement>("[data-clip]")?.dataset.clip;
    if (clip !== undefined && isClip(clip) && e.button === 0) return void (this.#drag = { kind: "clip", name: clip, moved: false });
    const part = this.#partAt(e);
    const wire = (e.target as Element).closest<SVGElement>("[data-wire]")?.dataset.wire;
    const on: Selection = part ? { part: part.name } : wire !== undefined ? { wires: wireRun(scene.drawing, Number(wire)) } : undefined;
    if (e.button === 0 && this.canDraw() && on) {
      if (e.shiftKey) {
        this.#drag = { kind: "done" };
        return this.#choose(toggled(scene.drawing, this.#chosenNow() ?? { parts: [], wires: [] }, on));
      }
      const group = this.#group;
      const member = group && ("part" in on ? group.parts.includes(on.part) : on.wires.some((i) => scene.selectedWires.has(i)));
      if (member && !(this.live && part?.kind === "K")) return void (this.#drag = { kind: "group", group, grab: point, on });
    }
    if (part && this.live && part.kind === "K" && e.button === 0) {
      this.#drag = { kind: "slide", part, x: e.clientX, y: e.clientY, from: numberOf("K", part.value, "POS") ?? 50 };
      this.events.select({ part: part.name });
    } else if (part && e.button === 0) {
      this.#drag = { kind: "part", part, grab: point };
      this.events.select({ part: part.name });
    } else if (wire !== undefined && e.button === 0) {
      this.events.select({ wires: wireRun(scene.drawing, Number(wire)) });
    } else {
      // A finger moves the drawing. A mouse has a wheel for that.
      if (e.button === 0 && e.pointerType !== "touch" && this.canDraw())
        return void (this.#drag = { kind: "box", from: this.#placeOf(e), x: e.clientX, y: e.clientY, before: e.shiftKey ? this.#chosenNow() : undefined, moved: false });
      this.#drag = { kind: "pan", x: e.clientX, y: e.clientY, cx: this.#view.cx, cy: this.#view.cy, moved: false };
    }
  }

  /** What is selected, as a group. */
  #chosenNow(): Group | undefined {
    const scene = this.#scene;
    if (!scene) return undefined;
    if (this.#group) return this.#group;
    if (scene.selectedPart !== undefined) return groupOf(scene.drawing, [scene.selectedPart]);
    return scene.selectedWires.size > 0 && scene.lit === undefined ? groupOf(scene.drawing, [], [...scene.selectedWires]) : undefined;
  }

  /** Selects a group. One part alone is a part. */
  #choose(group: Group): void {
    const { parts, wires } = group;
    this.events.select(parts.length + wires.length === 0 ? undefined : parts.length === 1 && wires.length === 0 ? { part: parts[0]! } : { group });
  }

  selectAll(): void {
    const d = this.#scene?.drawing;
    if (!d || !this.canDraw()) return;
    if (this.#tool !== "select") this.setTool("select");
    this.#choose(groupOf(d, d.parts.map((p) => p.name), d.wires.map((_, i) => i)));
  }

  /** What Copy would take. */
  get chosen(): Group | undefined { return this.#tool === "select" && this.canDraw() ? this.#chosenNow() : undefined; }

  #boxTo(drag: { from: Point; before: Group | undefined }, e: PointerEvent): void {
    const d = this.#scene!.drawing, [x1, y1] = drag.from, [x2, y2] = this.#placeOf(e);
    this.#overlay.replaceChildren(svg("rect", { class: "box", x: Math.min(x1, x2), y: Math.min(y1, y2), width: Math.abs(x2 - x1), height: Math.abs(y2 - y1) }));
    const found = groupWithin(d, [x1 / STEP, y1 / STEP], [x2 / STEP, y2 / STEP]), { before } = drag;
    const next = before ? groupOf(d, [...before.parts, ...found.parts], [...new Set([...wiresOf(d, before), ...wiresOf(d, found)])]) : found;
    const now = this.#chosenNow() ?? { parts: [], wires: [] };
    if (JSON.stringify([next.parts, next.wires]) !== JSON.stringify([now.parts, now.wires])) this.#choose(next);
  }

  #move(e: PointerEvent): void {
    const drag = this.#drag;
    this.#pointer = this.#gridPoint(e);
    if (drag?.kind === "done") return;
    if (drag?.kind === "box") {
      if (Math.hypot(e.clientX - drag.x, e.clientY - drag.y) > 3) drag.moved = true;
      if (drag.moved) this.#boxTo(drag, e);
      return;
    }
    if (drag?.kind === "pan") {
      const dx = e.clientX - drag.x, dy = e.clientY - drag.y;
      if (Math.hypot(dx, dy) > 3) drag.moved = true;
      if (drag.moved) this.#lookAt(drag.cx - dx / this.#view.scale, drag.cy - dy / this.#view.scale);
      return;
    }
    if (drag?.kind === "slide") {
      const angle = (drag.part.rot * Math.PI) / 2, [dx, dy] = [e.clientX - drag.x, e.clientY - drag.y];
      // The slider's way is 60 units long, and 100 % is at the first end.
      const along = (dx * Math.cos(angle) + dy * Math.sin(angle)) / this.#view.scale;
      return this.events.slide(drag.part.name, Math.round(Math.min(100, Math.max(0, drag.from - along / 0.6))));
    }
    const point = this.#gridPoint(e);
    if (drag?.kind === "clip") {
      drag.moved = true;
      return this.#setCursor(point);
    }
    if (drag?.kind === "part") {
      if (this.canDraw()) this.#dragTo(drag, point);
      return;
    }
    if (drag?.kind === "group") {
      const base = this.#dragBase;
      if (!base || (this.#cursor && same(this.#cursor, point))) return;
      this.#cursor = point;
      const by: Point = [point[0] - drag.grab[0], point[1] - drag.grab[1]], next = by[0] === 0 && by[1] === 0 ? undefined : moveGroup(base, drag.group, by);
      if (next) drag.next = next;
      else if (by[0] === 0 && by[1] === 0) delete drag.next;
      else return; // no room here, so it waits where it last fitted
      return this.events.preview(next?.drawing, next?.group);
    }
    if (this.#tool !== "select") this.#setCursor(point);
  }

  #dragTo(drag: { part: Part; grab: Point; next?: Drawing }, [x, y]: Point): void {
    const moved = { ...drag.part, x: drag.part.x + x - drag.grab[0], y: drag.part.y + y - drag.grab[1] };
    if (this.#cursor && same(this.#cursor, [moved.x, moved.y])) return;
    this.#cursor = [moved.x, moved.y];
    const base = this.#dragBase;
    if (!base || !isFree(base, moved)) return;
    const still = moved.x === drag.part.x && moved.y === drag.part.y;
    if (still) delete drag.next;
    else drag.next = replacePart(base, moved);
    this.events.preview(drag.next);
  }

  /** The drawing without any preview, set by the page on every change. */
  #dragBase: Drawing | undefined;
  setBase(d: Drawing, group: Group | undefined): void {
    this.#dragBase = d;
    this.#group = group;
  }

  #up(e: PointerEvent): void {
    const drag = this.#drag;
    this.#drag = undefined;
    if (drag?.kind === "clip" && drag.moved) this.events.clip(drag.name, this.#clipPlace(drag.name, this.#gridPoint(e)));
    if (drag?.kind === "slide") this.events.slide(drag.part.name, undefined);
    if (drag?.kind === "part" && this.live && drag.part.kind === "S" && !drag.next && same(this.#gridPoint(e), drag.grab)) this.events.flip(drag.part.name);
    this.#cursor = this.#tool === "select" ? undefined : this.#gridPoint(e);
    if (drag?.kind === "clip") this.#drawOverlay();
    if (drag?.kind === "pan" && !drag.moved) this.events.select(undefined);
    if (drag?.kind === "box") {
      if (!drag.moved && !drag.before) this.events.select(undefined);
      this.#drawOverlay();
    }
    if (drag?.kind === "group") {
      const { next } = drag;
      this.events.preview(undefined);
      if (next) this.#changeGroup(next);
      else this.events.select(drag.on); // a click inside a group picks one out of it
      if (this.live && drag.on && "part" in drag.on && !next && this.#scene?.drawing.parts.find((p) => p.name === (drag.on as { part: string }).part)?.kind === "S") this.events.flip(drag.on.part);
    }
    if (drag?.kind === "part" && drag.next) {
      this.events.preview(undefined);
      this.events.edit(drag.next);
    }
  }

  /** Where a clip would hold on if it were let go here. */
  #clipPlace(name: ClipName, at: Point, part?: Part): Clip | undefined {
    const scene = this.#scene;
    if (!scene) return undefined;
    const { drawing, nets } = scene;
    if (name === "clamp") {
      const near = (p: Part) => Math.abs(p.x - at[0]) + Math.abs(p.y - at[1]);
      const found = part ?? drawing.parts.filter((p) => near(p) <= 2).sort((a, b) => near(a) - near(b))[0];
      return found && hasCurrent(found) ? { part: found.name, pin: 0 } : undefined;
    }
    const wire = drawing.wires.find((w) => onWire(at, w));
    const net = nets.at.get(key(at)) ?? (wire && nets.at.get(key([wire[0], wire[1]])));
    if (net !== undefined) return nearestPin(drawing, (p, pin) => p.kind !== "O" && p.kind !== "U" && nets.at.get(key(pin)) === net, at);
    return part && part.kind !== "O" && part.kind !== "U" ? nearestPin(drawing, (p) => p === part, at) : undefined;
  }

  #placeClip(at: Point, part?: Part): void {
    const name = this.#clipNext, place = this.#clipPlace(name, at, part);
    if (!place) return this.events.hint(name === "clamp" ? "Click the part whose current you want." : "Click a wire or a pin.");
    this.events.clip(name, place);
    if (name === "red" && !instrumentsOf(this.#scene!.drawing).black) this.#clipNext = "black";
    else {
      const free = name.startsWith("probe") ? this.#freeChannel() : undefined;
      if (free === undefined) return this.setTool("select");
      this.#clipNext = free;
    }
    this.events.toolChanged(this.#tool);
  }

  #cancelDrag(): void {
    if (this.#drag?.kind === "part" || this.#drag?.kind === "group") this.events.preview(undefined);
    this.#drag = undefined;
    this.#cursor = undefined;
    this.#drawOverlay();
  }

  #setCursor(point: Point | undefined): void {
    if (point === this.#cursor || (point && this.#cursor && same(point, this.#cursor))) return;
    this.#cursor = point;
    this.#drawOverlay();
  }

  // ---- Placing and wiring

  #ghost(at: Point): Part | undefined {
    const d = this.#scene?.drawing;
    if (!d || this.#tool === "select" || this.#tool === "wire" || this.clipping) return undefined;
    const kind = this.#tool;
    if (kind === "SUB" && !this.importing) return undefined;
    return { kind, name: nextName(d, kind), x: at[0], y: at[1], rot: this.#rotation[kind], value: kind === "SUB" ? this.importing!.value : kind === "N" ? nextNet(d) : DEFAULTS[kind].value };
  }

  #act(at: Point, on?: Part): void {
    const d = this.#scene?.drawing;
    if (!d) return;
    if (this.clipping) return this.#placeClip(at, on);
    const part = this.#ghost(at);
    if (part) {
      if (!isFree(d, part)) return this.events.hint("There is already a part here.");
      if (part.kind === "SUB") {
        const { drawing, name } = addModel(d, this.importing!.model);
        this.events.edit(addPart(drawing, { ...part, value: writePlaced({ ...readPlaced(part.value)!, model: name }) }));
      } else this.events.edit(addPart(d, part));
      if (part.kind !== "N") return;
      // A label says nothing before it has its name, so that comes next.
      this.setTool("select");
      this.events.select({ part: part.name });
      return this.events.editValue();
    }
    if (this.#tool !== "wire") return;
    if (!this.#wire) {
      this.#wire = { fixed: [], from: at };
      return this.#drawOverlay();
    }
    if (same(this.#wire.from, at)) return this.#finishWire(this.#wire.fixed); // clicked twice: leave it open
    const fixed = [...this.#wire.fixed, ...this.#nextWires(at)];
    if (connects(d, at)) return this.#finishWire(fixed);
    this.#wire = { fixed, from: at };
    this.#drawOverlay();
  }

  #nextWires(to: Point): Wire[] {
    const d = this.#scene!.drawing, from = this.#wire!.from;
    const last = this.#wire!.fixed.at(-1);
    // Continue at right angles to the last stretch; otherwise the long way first.
    const horizontal = last ? last[0] === last[2] : Math.abs(to[0] - from[0]) >= Math.abs(to[1] - from[1]);
    return route({ ...d, wires: [...d.wires, ...this.#wire!.fixed] }, from, to, horizontal);
  }

  #finishWire(wires: Wire[]): void {
    this.#wire = undefined;
    if (wires.length > 0) this.events.edit(addWires(this.#scene!.drawing, wires));
    else this.#drawOverlay();
  }

  #drawOverlay(): void {
    if (this.#drag?.kind === "box") return; // the box itself is there
    const at = this.#cursor;
    this.#overlay.replaceChildren();
    const scene = this.#scene;
    if (!scene) return;
    const ring = (p: Point) => this.#overlay.append(svg("circle", { class: "ring", cx: p[0] * STEP, cy: p[1] * STEP, r: 10 }));
    if (this.#wire) {
      const path = (w: Wire) => `M${w[0] * STEP} ${w[1] * STEP}L${w[2] * STEP} ${w[3] * STEP}`;
      this.#overlay.append(svg("path", { class: "drawn", d: this.#wire.fixed.map(path).join("") }));
      if (at) this.#overlay.append(svg("path", { class: "drawn next", d: this.#nextWires(at).map(path).join("") }));
      this.#overlay.append(svg("circle", { class: "start", cx: this.#wire.from[0] * STEP, cy: this.#wire.from[1] * STEP, r: 4.6 }));
    }
    const clip = this.#drag?.kind === "clip" ? this.#drag.name : this.clipping ? this.#clipNext : undefined;
    if (at && clip) {
      if (this.#clipPlace(clip, at)) ring(at);
      this.#overlay.append(svg("g", { class: "ghost" }, clipMark({ name: clip, at })));
    }
    if (!at || this.#drag || clip) return;
    const ghost = this.#ghost(at);
    if (ghost) {
      this.#overlay.append(svg("g", { class: "ghost" }, symbol(ghost, pins(ghost).map(() => "var(--low)"), "var(--low)", "fade-ghost")));
      for (const p of pins(ghost)) if (connects(scene.drawing, p)) ring(p);
    } else if (this.#tool === "wire") {
      if (connects(scene.drawing, at)) ring(at);
      else this.#overlay.append(svg("circle", { class: "start", cx: at[0] * STEP, cy: at[1] * STEP, r: 3 }));
    }
  }

  // ---- Keyboard

  /** Handles a key pressed anywhere but in a text box. Returns true if used. */
  key(e: KeyboardEvent): boolean {
    const scene = this.#scene;
    if (!scene) return false;
    const inside = this.root.contains(document.activeElement);
    const selected = scene.drawing.parts.find((p) => p.name === scene.selectedPart);
    if (e.key === "Escape") {
      if (this.#drag) this.#cancelDrag();
      else if (this.#wire) {
        this.#wire = undefined;
        this.#drawOverlay();
      } else if (this.#tool !== "select") this.setTool("select");
      else this.events.select(undefined);
      return true;
    }
    if (this.#drag) return false;
    const onButton = document.activeElement instanceof HTMLButtonElement;
    if (this.live && selected?.kind === "S" && e.key === " " && !onButton) return this.events.flip(selected.name), true;
    if (!this.canDraw()) return false;

    const tools: Record<string, Tool> = { w: "wire", r: "R", c: "C", l: "L", v: "V", i: "I", d: "D", q: "Q", m: "M", p: "P", x: "X", z: "Z", e: "E", b: "B", s: "S", k: "K", t: "T", o: "O", u: "U", a: "A", g: "G", f: "N",
      1: "NOT", 2: "AND", 3: "OR", 4: "NAND", 5: "NOR", 6: "XOR", 7: "SCHMITT", 8: "DFF", 9: "JKFF", 0: "COUNTER", n: "TIMER" };
    const tool = tools[e.key.toLowerCase()];
    if (tool) {
      this.setTool(tool);
      return true;
    }
    if (e.key === " " && !onButton) {
      if (this.#tool !== "select" && this.#tool !== "wire") {
        this.#rotation[this.#tool] = (this.#rotation[this.#tool] + 1) % 4;
        this.#drawOverlay();
        return true;
      }
      if (selected || this.#group) return this.rotate(), true;
    }
    if (e.key === "Delete" || e.key === "Backspace") return this.remove(), true;

    const arrows: Record<string, Point> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
    const arrow = arrows[e.key];
    if (arrow && this.#tool !== "select" && (inside || !onButton)) {
      const from: Point = this.#cursor ?? [Math.round(this.#view.cx / STEP), Math.round(this.#view.cy / STEP)];
      this.#setCursor([from[0] + arrow[0], from[1] + arrow[1]]);
      return true;
    }
    if (arrow && selected && inside) {
      const moved = { ...selected, x: selected.x + arrow[0], y: selected.y + arrow[1] };
      if (isFree(scene.drawing, moved)) this.events.edit(replacePart(scene.drawing, moved));
      return true;
    }
    if (arrow && this.#group && inside) {
      const next = moveGroup(scene.drawing, this.#group, arrow);
      if (next) this.#changeGroup(next);
      return true;
    }
    if (e.key === "Enter" && !onButton) {
      if (this.#tool !== "select" && this.#cursor) return this.#act(this.#cursor), true;
      if (selected && inside) return this.events.editValue(), true;
    }
    return false;
  }

  /** Edits renumber wires and end a selection, so the group is selected again. */
  #changeGroup({ drawing, group }: { drawing: Drawing; group: Group }): void {
    this.events.edit(drawing);
    this.events.select({ group });
  }

  rotate(): void {
    const d = this.#scene?.drawing;
    if (d && this.#group) {
      const next = turnGroup(d, this.#group);
      return next ? this.#changeGroup(next) : this.events.hint("There is no room to turn this here. Move it first.");
    }
    const part = d?.parts.find((p) => p.name === this.#scene?.selectedPart);
    if (d && part && part.kind !== "G") this.events.edit(replacePart(d, { ...part, rot: (part.rot + 1) % 4 }));
  }

  remove(): void {
    const scene = this.#scene;
    if (!scene) return;
    if (this.#group) {
      const less = removeGroup(scene.drawing, this.#group);
      this.events.select(undefined);
      this.events.edit(less);
    } else if (scene.selectedPart !== undefined) this.events.edit(removePart(scene.drawing, scene.selectedPart));
    else if (scene.selectedWires.size > 0) this.events.edit(removeWires(scene.drawing, [...scene.selectedWires]));
  }
}
