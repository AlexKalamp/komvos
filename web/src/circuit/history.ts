import type { Drawing } from "./drawing";

/** Undo and redo. Drawings share their unchanged parts, so keeping them is cheap. */
export class History {
  #past: Drawing[] = [];
  #future: Drawing[] = [];
  #group: string | undefined;

  constructor(public present: Drawing) {}

  /** Changes with the same group, such as letters typed in one box, undo together. */
  push(next: Drawing, group?: string): void {
    if (group === undefined || group !== this.#group) this.#past.push(this.present);
    if (this.#past.length > 200) this.#past.shift();
    this.#group = group;
    this.#future = [];
    this.present = next;
  }
  /** The next change starts a new undo step. */
  endGroup(): void { this.#group = undefined; }
  get canUndo(): boolean { return this.#past.length > 0; }
  get canRedo(): boolean { return this.#future.length > 0; }
  undo(): void { this.#step(this.#past, this.#future); }
  redo(): void { this.#step(this.#future, this.#past); }

  #step(from: Drawing[], to: Drawing[]): void {
    const next = from.pop();
    if (!next) return;
    to.push(this.present);
    this.present = next;
    this.#group = undefined;
  }
}
