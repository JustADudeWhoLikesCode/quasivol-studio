// A small code editor: a transparent text box above the same text in color.
// So typing, selecting, undo and reading aloud are the browser's own.
import { h, clamp } from "./core.js";
import { pieces, COMMENT } from "./highlight.js";

const TAB = 4, MOST = 150000;  // longer texts stay without color, so that typing stays quick
const lineAt = (t, i) => { let n = 1; for (let k = t.indexOf("\n"); k >= 0 && k < i; k = t.indexOf("\n", k + 1)) n++; return n; };
export const startOf = (t, line) => { let i = 0; while (--line > 0) { const k = t.indexOf("\n", i); if (k < 0) return i; i = k + 1; } return i; };

// A text field with colors, line numbers and marks behind it. The browser's own field does the typing.
export class Editor {
  constructor(text, language, { input = () => {}, moved = () => {} } = {}) {
    Object.assign(this, { language, input, moved, mark: null, lines: 0, leave: false });
    this.paint = h("pre", { class: "paint", "aria-hidden": "true" });
    this.numbers = h("pre", { class: "numbers", "aria-hidden": "true" });
    this.here = h("div", { class: "band here" }); this.wrong = h("div", { class: "band wrong hidden" });
    this.box = h("textarea", { wrap: "off", spellcheck: false, autocapitalize: "off", "aria-label": "Code", value: text });
    this.box.setAttribute("autocorrect", "off"); this.box.setAttribute("autocomplete", "off");
    this.el = h("div", { class: "codearea" }, this.numbers, h("div", { class: "sheet" }, this.here, this.wrong, this.paint, this.box));
    this.box.oninput = () => { this.draw(); this.input(); };
    this.box.onkeydown = e => this.key(e);
    for (const e of ["keyup", "pointerup", "focus", "select"]) this.box.addEventListener(e, () => this.caret());
    // The empty part below the text belongs to it as well.
    this.el.addEventListener("pointerdown", e => { if (e.target === this.el) { e.preventDefault(); this.box.focus({ preventScroll: true }); this.select(this.text.length); } });
    this.draw();
  }
  get text() { return this.box.value; }
  get from() { return this.box.selectionStart; }
  get to() { return this.box.selectionEnd; }
  get line() { return lineAt(this.text, this.from); }
  get column() { return this.from - this.text.lastIndexOf("\n", this.from - 1); }
  // Replaces everything, without a step to undo: for a file that was read again.
  load(text) { this.box.value = text; this.draw(); }

  draw() {
    const t = this.text, n = t.split("\n").length;
    // Elements, never HTML text: the code may come from anywhere.
    this.paint.replaceChildren(...(t.length > MOST ? [t] : pieces(t, this.language).map(([k, s]) => k ? h("span", { class: "c-" + k }, s) : s)), "\n ");
    if (n !== this.lines) {
      if (this.mark && this.lines && this.line <= this.mark + Math.max(0, n - this.lines)) this.mark = Math.max(1, this.mark + n - this.lines);
      this.lines = n;
      this.numbers.textContent = Array.from({ length: n }, (_, i) => i + 1).join("\n") + "\n ";
    }
    this.bands();
  }
  bands() {
    this.here.style.setProperty("--line", this.line - 1);
    this.wrong.classList.toggle("hidden", !this.mark);
    if (this.mark) this.wrong.style.setProperty("--line", this.mark - 1);
  }
  caret() { this.bands(); this.moved(); }
  setMark(line) { this.mark = line ? clamp(line, 1, this.lines) : null; this.bands(); }
  select(a, b = a) { this.box.setSelectionRange(a, b); this.show(); this.caret(); }
  // Scrolls until the start of the selection can be seen.
  show() {
    const css = getComputedStyle(this.paint), high = parseFloat(css.lineHeight), y = (this.line - 1) * high, e = this.el;
    if (!high || !e.clientHeight) return;
    if (y < e.scrollTop + high) e.scrollTop = y - high * 3; else if (y > e.scrollTop + e.clientHeight - high * 3) e.scrollTop = y - e.clientHeight / 2;
    const row = this.text.slice(this.from - this.column + 1, this.from).replace(/\t/g, " ".repeat(TAB)), x = row.length * parseFloat(css.fontSize) * 0.602, wide = e.clientWidth - this.numbers.offsetWidth;
    if (x < e.scrollLeft + 20) e.scrollLeft = Math.max(0, x - 60); else if (x > e.scrollLeft + wide - 30) e.scrollLeft = x - wide * 0.7;
  }
  go(line) { const a = startOf(this.text, clamp(line, 1, this.lines)), b = this.text.indexOf("\n", a); this.box.focus({ preventScroll: true }); this.select(a, b < 0 ? this.text.length : b); }
  // Changes a part of the text as if it had been typed, so the browser can undo it.
  put(a, b, text, sa = a + text.length, sb = sa) {
    this.box.focus({ preventScroll: true });
    this.box.setSelectionRange(a, b);
    const want = this.text.slice(0, a) + text + this.text.slice(b);
    if (want !== this.text) {
      try { document.execCommand(text ? "insertText" : "delete", false, text || undefined); } catch { /* below */ }
      if (this.text !== want) { this.box.value = want; this.box.oninput(); }
    }
    this.select(sa, sb);
  }
  // The whole lines of the selection.
  block() {
    const t = this.text, a = t.lastIndexOf("\n", this.from - 1) + 1;
    let b = t.indexOf("\n", Math.max(this.to > this.from && t[this.to - 1] === "\n" ? this.to - 1 : this.to, a));
    if (b < 0) b = t.length;
    return [a, b, t.slice(a, b).split("\n")];
  }
  indent(out) {
    const [a, b, l] = this.block(), first = l[0], next = l.map(s => out ? s.replace(/^(\t| {1,4})/, "") : s.trim() || l.length === 1 ? " ".repeat(TAB) + s : s), text = next.join("\n"), d = next[0].length - first.length;
    if (this.from === this.to) this.put(a, b, text, Math.max(a, this.from + d)); else this.put(a, b, text, a, a + text.length);
  }
  comment() {
    const sign = COMMENT[this.language], [a, b, l] = this.block(), full = l.filter(s => s.trim()), off = full.length && full.every(s => s.trimStart().startsWith(sign));
    const deep = Math.min(...full.map(s => s.length - s.trimStart().length)), one = this.from === this.to, f = this.from;
    const next = l.map(s => !s.trim() ? s : off ? s.replace(new RegExp(`^(\\s*)${sign}\\s?`), "$1") : s.slice(0, deep) + sign + " " + s.slice(deep)), text = next.join("\n");
    if (full.length) this.put(a, b, text, one ? Math.max(a, f + next[0].length - l[0].length) : a, one ? undefined : a + text.length);
  }
  move(by) {
    const t = this.text, [a, b] = this.block(), f = this.from - a, g = this.to - a, me = t.slice(a, b);
    if (by < 0 ? a === 0 : b === t.length) return;
    if (by < 0) { const s = t.lastIndexOf("\n", a - 2) + 1; this.put(s, b, me + "\n" + t.slice(s, a - 1), s + f, s + g); }
    else { const n = t.indexOf("\n", b + 1), e = n < 0 ? t.length : n, other = t.slice(b + 1, e); this.put(a, e, other + "\n" + me, a + other.length + 1 + f, a + other.length + 1 + g); }
  }
  duplicate() { const [a, b] = this.block(), me = this.text.slice(a, b), f = this.from, g = this.to; this.put(b, b, "\n" + me, f + me.length + 1, g + me.length + 1); }
  insert(text) { const a = this.from; this.put(a, this.to, text); }
  key(e) {
    if (e.isComposing) return;
    const plain = !e.ctrlKey && !e.metaKey && !e.altKey;
    // Esc, then Tab leaves the editor, for people who work without a mouse.
    if (e.key === "Escape") { this.leave = true; return; }
    if (e.key === "Tab" && plain) {
      if (this.leave) return void (this.leave = false);
      e.preventDefault();
      if (e.shiftKey || this.text.slice(this.from, this.to).includes("\n")) this.indent(e.shiftKey);
      else this.insert(" ".repeat(TAB - (this.column - 1) % TAB));
    } else if (e.key === "Enter" && plain && !e.shiftKey) {
      e.preventDefault();
      const row = this.text.slice(this.text.lastIndexOf("\n", this.from - 1) + 1, this.from), lead = /^[ \t]*/.exec(row)[0], opens = { python: /[:([{]\s*(#.*)?$/, cpp: /[{([]\s*(\/\/.*)?$/, lean: /(:=|\b(do|then|else|where|with|by)|=>)\s*$/ }[this.language].test(row);
      const more = opens ? " ".repeat(this.language === "python" ? TAB : 2) : "", next = this.text[this.to], a = this.from;
      if (opens && /[{([]\s*$/.test(row) && next && "})]".includes(next)) this.put(a, this.to, `\n${lead}${more}\n${lead}`, a + 1 + lead.length + more.length);
      else this.insert("\n" + lead + more);
    } else if (e.key === "}" && plain && this.from === this.to && this.language === "cpp") {
      const a = this.text.lastIndexOf("\n", this.from - 1) + 1, row = this.text.slice(a, this.from);
      if (/^ {2,}$/.test(row)) { e.preventDefault(); this.put(a, this.from, row.slice(2) + "}"); }
    }
    if (!["Shift", "Control", "Alt", "Meta"].includes(e.key)) this.leave = false;
  }
}
