// Undo and redo. A step holds only what changed, so hundreds of them stay
// small, and they can be kept with the project for the next time it is opened.
//
// A step is a list of changes, each one of
//   { p: [path], o: old, n: new }        a value; o or n is missing when it wasn't there
//   { p: [path], i, r: [...], a: [...] } entries of a list: at i, r were replaced by a
const same = (a, b) => a === b || (typeof a === "object" && typeof b === "object" && JSON.stringify(a) === JSON.stringify(b));
// Selection and numbering of keyframes are not worth an undo step.
const noise = (p, k) => p[1] === "curves" && (k === "id" || k === "s" || k === "sl" || k === "sr");
const plain = x => x !== null && typeof x === "object";

// The differences between two values as a list: {p: path, o: old, n: new}, or removed and added items of a list.
export function diff(a, b, p = [], out = []) {
  if (a === b) return out;
  if (!plain(a) || !plain(b) || Array.isArray(a) !== Array.isArray(b)) { out.push({ p, o: a, n: b }); return out; }
  if (Array.isArray(a)) {
    if (a.length === b.length && !(a.length <= 4 && a.every(x => !plain(x)))) { a.forEach((x, i) => diff(x, b[i], [...p, i], out)); return out; }
    if (a.length === b.length) { if (!same(a, b)) out.push({ p, o: a, n: b }); return out; }
    const eq = (x, y) => !diff(x, y, [...p, 0]).length;
    let i = 0, j = 0;
    const m = Math.min(a.length, b.length);
    while (i < m && eq(a[i], b[i])) i++;
    while (j < m - i && eq(a[a.length - 1 - j], b[b.length - 1 - j])) j++;
    out.push({ p, i, r: a.slice(i, a.length - j), a: b.slice(i, b.length - j) });
    return out;
  }
  for (const k of new Set([...Object.keys(a), ...Object.keys(b)])) {
    if (noise(p, k)) continue;
    if (!(k in a) || a[k] === undefined) { if (b[k] !== undefined) out.push({ p: [...p, k], n: b[k] }); }
    else if (!(k in b) || b[k] === undefined) out.push({ p: [...p, k], o: a[k] });
    else diff(a[k], b[k], [...p, k], out);
  }
  return out;
}
// Changes doc. back: from the new state to the old one.
export function apply(doc, step, back) {
  for (const c of back ? [...step].reverse() : step) {
    let at = doc;
    const path = "i" in c ? c.p : c.p.slice(0, -1);
    for (const k of path) { at = at[k]; if (!plain(at)) throw new Error("This undo step doesn't fit the project any more."); }
    if ("i" in c) {
      const [now, then] = back ? [c.a, c.r] : [c.r, c.a];
      if (!Array.isArray(at) || at.length < c.i + now.length) throw new Error("This undo step doesn't fit the project any more.");
      at.splice(c.i, now.length, ...structuredClone(then));
    } else {
      const k = c.p[c.p.length - 1], v = back ? c.o : c.n;
      if (v === undefined) delete at[k]; else at[k] = structuredClone(v);
    }
  }
}

// The steps to undo and redo. Each holds only what changed.
export class History {
  // limits: () => ({ bytes, steps })
  constructor(limits) { this.limits = limits; this.clear(null); }
  clear(doc) { this.past = []; this.future = []; this.mark = doc ? structuredClone(doc) : null; this.pending = false; }
  get size() { let n = 0; for (const s of this.past) n += s.size; for (const s of this.future) n += s.size; return n; }
  // Turns what has changed since the last call into a step.
  flush(doc) {
    if (!this.mark) { this.mark = structuredClone(doc); return; }
    const d = diff(this.mark, doc);
    if (d.length) { this.push(d); this.mark = structuredClone(doc); }
    this.pending = false;
  }
  push(changes) {
    this.past.push({ changes: structuredClone(changes), size: JSON.stringify(changes).length });
    this.trim();
  }
  trim() {
    const { bytes, steps } = this.limits();
    let n = this.size;
    // The oldest go first; one step always stays.
    while (this.past.length > 1 && (n > bytes || this.past.length > steps)) n -= this.past.shift().size;
  }
  // Before an edit. `before` is the state when it began, if that was earlier.
  begin(doc, before) { this.flush(before || doc); this.pending = true; this.future = []; }
  // Takes over changes that aren't an edit, such as the name of a finished bake.
  adopt(doc) { this.mark = structuredClone(doc); }
  // The same for changes that fn makes while an edit may be going on: that edit stays one step.
  quietly(doc, fn) {
    const before = structuredClone(doc);
    fn();
    if (!this.mark) return this.adopt(doc);
    try { const next = structuredClone(this.mark); apply(next, diff(before, doc)); this.mark = next; } catch (e) { this.flush(before); this.adopt(doc); }
  }
  step(doc, back) {
    this.flush(doc);
    const from = back ? this.past : this.future, to = back ? this.future : this.past, s = from.pop();
    if (!s) return null;
    const next = structuredClone(doc);
    apply(next, s.changes, back);
    to.push(s);
    this.mark = structuredClone(next);
    return next;
  }
  // What is kept for the next time. An edit may be going on, such as a drag, so this leaves it open.
  save(doc) {
    const now = this.mark ? diff(this.mark, doc) : [];
    return { v: 1, past: [...this.past.map(s => s.changes), ...(now.length ? [structuredClone(now)] : [])], future: this.future.map(s => s.changes) };
  }
  // Uses a saved history if it really belongs to this document.
  load(doc, h) {
    this.clear(doc);
    if (!h || h.v !== 1 || !Array.isArray(h.past) || !Array.isArray(h.future)) return false;
    try {
      const last = h.past[h.past.length - 1], test = structuredClone(doc);
      if (last) for (const c of last) if (!("i" in c)) { let at = doc; for (const k of c.p) at = at?.[k]; if (!same(at, c.n)) return false; }
      for (const s of [...h.past].reverse()) apply(test, s, true);
      const ahead = structuredClone(doc);
      for (const s of [...h.future].reverse()) apply(ahead, s, false);
    } catch (e) { return false; }
    const wrap = l => l.map(changes => ({ changes, size: JSON.stringify(changes).length }));
    this.past = wrap(h.past); this.future = wrap(h.future);
    this.trim();
    return true;
  }
}
