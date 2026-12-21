// Autosave: layout.save about half a second after the last change, and at once before a send (docs/EDITOR.md,
// "Saving"). One save at a time; a change made while a save is on its way is saved right after it, never dropped.

export interface SaverOptions<D> {
  save: (doc: D) => Promise<D>;
  /** After each successful save: what the app stored, and the document that was sent. */
  saved: (stored: D, sent: D) => void;
  failed: (error: unknown) => void;
  delayMs?: number;
}

export class Saver<D> {
  private pending: D | null = null;
  private timer: ReturnType<typeof setTimeout> | null = null;
  private running: Promise<void> | null = null;
  private readonly delay: number;

  constructor(private readonly opts: SaverOptions<D>) {
    this.delay = opts.delayMs ?? 500;
  }

  /** A change: the document is saved after the delay (restarted by every further change). */
  changed(doc: D) {
    this.pending = doc;
    if (this.timer) clearTimeout(this.timer);
    this.timer = setTimeout(() => {
      this.timer = null;
      void this.run();
    }, this.delay);
  }

  /** True while something is not stored yet. */
  get dirty(): boolean {
    return this.pending !== null || this.running !== null;
  }

  /** Saves what is pending now and resolves once everything is stored (or the last save failed). */
  async flush(): Promise<boolean> {
    if (this.timer) {
      clearTimeout(this.timer);
      this.timer = null;
    }
    let ok = true;
    while (this.pending !== null || this.running) {
      if (this.running) await this.running;
      else ok = await this.run();
      if (!ok) return false;
    }
    return ok;
  }

  /** Forgets what is pending (the document was replaced, e.g. by a pull). A save on its way still finishes. */
  drop() {
    if (this.timer) clearTimeout(this.timer);
    this.timer = null;
    this.pending = null;
  }

  private lastOk = true;

  private run(): Promise<boolean> {
    if (this.running) return this.running.then(() => this.lastOk);
    const doc = this.pending;
    if (doc === null) return Promise.resolve(true);
    this.pending = null;
    this.running = (async () => {
      try {
        const stored = await this.opts.save(doc);
        this.lastOk = true;
        this.opts.saved(stored, doc);
      } catch (e) {
        this.lastOk = false;
        // Keep the document: it is saved again with the next change or flush.
        if (this.pending === null) this.pending = doc;
        this.opts.failed(e);
      }
    })();
    return this.running.then(() => {
      this.running = null;
      // A change arrived meanwhile and its timer has already run out: save it now.
      if (this.lastOk && this.pending !== null && !this.timer) void this.run();
      return this.lastOk;
    });
  }
}
