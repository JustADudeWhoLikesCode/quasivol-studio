// The controls of the side panel: drop-down panels made of rows, and one maker
// for every kind of row (number, choice, color, file and so on).
//
// What a row's description may hold besides its label, get and set:
//   adv   only shown while the panel's "Advanced" box is ticked
//   when  hides the row while it doesn't apply, such as the settings of another choice
//   off   greys the row out while something else has switched it off
//   late  a number that counts once it is typed to its end, not at every digit
//   none  the value that means "not used". The row gets a checkbox that switches
//         between it and the last value (`some`, the first time)
//   keyState, keyClick  a diamond for keyframes: how it stands, and what a click does
import { S, h, tip, on, refresh, num, clamp, edit, pick, saveState, complain, baseName, bind } from "./core.js";
import { pref } from "./prefs.js";
import { HINTS, PANEL_HINTS } from "./hints.js";
import { learn } from "./changes.js";

let count = 0;
const advanced = title => pref("allAdvanced") || !!(S.settings.advanced || {})[title];

// What a setting does: its own text, or the one in hints.js, or what the program says about it.
const hintOf = (panel, o) => o.hint || HINTS[`${panel}/${o.label}`] || HINTS[o.label] || o.about || "";

const plain = title => title.replace(/ \d+$/, "");  // "Lightning 2" is explained like "Lightning"

// A part of the side panel: a heading that opens and closes, with rows below.
export class Panel {
  // toggle: { get, set } puts a checkbox into the heading that switches the whole panel.
  // inside: more panels, below the rows.
  // now: { key, rows } adds rows that are made anew whenever key() gives something else.
  // tools: [sign, what it does, function, when it can be used] are small buttons in the heading. about: a short text there. after: something below the panels inside.
  constructor(title, rows, { open = true, help, id, key = title, when, toggle, now, inside = [], tools = [], about, after } = {}) {
    this.title = title; this.inside = inside; this.when = when; this.key = key; this.toggle = toggle && bind(toggle);
    this.rows = rows.filter(Boolean); this.says = about;
    this.tools = tools.map(([sign, what, go, usable = () => true]) => Object.assign(h("button", { type: "button", "aria-label": what, title: what, onclick: e => { e.preventDefault(); e.stopPropagation(); go(); } }, sign), { usable }));
    this.now = now; this.fixed = this.rows;
    this.explain(this.rows);
    this.body = h("div", { class: "rows" }, this.rows.map(r => r.el));
    const hasAdv = this.rows.some(r => r.adv);
    this.tick = hasAdv ? h("input", { type: "checkbox", checked: advanced(key), onchange: () => { saveState({ advanced: { ...S.settings.advanced, [key]: this.tick.checked } }); refresh(); } }) : null;
    this.main = toggle ? h("input", { type: "checkbox", "aria-label": "Use " + title, title: "Switches all of this on or off. The settings are kept.", onclick: e => e.stopPropagation(), onchange: () => { this.toggle.set(this.main.checked); if (this.main.checked) this.el.open = true; } }) : null;
    this.el = h("details", { class: "panel", open, id }, this.head = h("summary", {}, this.main, h("span", {}, title), about ? this.about = h("small", {}) : null, tools.length ? h("span", { class: "tools" }, this.tools) : null),
      hasAdv ? h("label", { class: "advtick", title: "Show every setting of this panel" }, this.tick, " Advanced") : null,
      help ? h("p", { class: "note" }, help) : null, this.body, inside.length ? h("div", { class: "inside" }, inside.map(p => p.el), after) : null);
    tip(this.head, PANEL_HINTS[plain(title)]);
  }
  explain(rows) {
    for (const r of rows) {
      if (r.label) tip(r.el, hintOf(plain(this.title), r), r.label);
      learn(r);
      for (const [el, b] of r.list || []) tip(el, hintOf(plain(this.title), b));
    }
  }
  refresh() {
    if (this.now && this.shown !== this.now.key()) {
      this.shown = this.now.key();
      const more = this.now.rows();
      this.explain(more);
      this.rows = [...this.fixed, ...more];
      this.body.replaceChildren(...this.rows.map(r => r.el));
    }
    if (this.when) this.el.classList.toggle("hidden", !this.when());
    if (this.about) this.about.textContent = this.says();
    for (const b of this.tools) b.disabled = !b.usable();
    const all = this.tick ? this.tick.checked = advanced(this.key) : true;
    if (this.tick) this.tick.disabled = pref("allAdvanced");
    const used = !this.toggle || !!this.toggle.get();
    if (this.main) { this.main.checked = used; this.el.classList.toggle("unused", !used); }
    for (const r of this.rows) {
      const show = (all || !(typeof r.adv === "function" ? r.adv() : r.adv)) && (!r.when || r.when());
      r.el.classList.toggle("hidden", !show);
      if (!show) continue;
      if (r.refresh) r.refresh();
      if (!r.free) dim(r, !used);
    }
    for (const p of this.inside) p.refresh();
  }
}
// All panels of a list, also those inside others.
export const allPanels = list => list.flatMap(p => [p, ...allPanels(p.inside)]);
// Greys out what is switched off: the whole row, or all but its own checkbox.
function dim(r, unused) {
  const blocked = unused || !!r.off?.(), idle = blocked || (!!r.isOn && !r.isOn());
  r.el.classList.toggle("off-row", idle);
  for (const c of r.el.querySelectorAll("input, select, button, textarea")) {
    if (c === r.gate) c.disabled = blocked;
    else if (idle) { if (!c.disabled) { c.disabled = true; c.dataset.dimmed = "1"; } }
    else if (c.dataset.dimmed) { delete c.dataset.dimmed; c.disabled = false; }
  }
  if (r.gate) r.gate.checked = !r.isOn || r.isOn();
}
// ---------- settings with a checkbox ----------
// The value a setting had before it was switched off is kept in the project.
const kept = () => S.doc.fractal.kept ||= {};
const appKept = {};  // the same for settings of the app itself
// Settings that hold the value for "off" because somebody typed or dragged them there. Only the
// checkbox switches a setting off: on the way to 0.02 a 0 is typed, and that must not end it.
const typed = new Set();
on("loaded", () => typed.clear());
function switchable(o) {
  if (o.none === undefined) return o;
  const { get, set, none, some } = o, key = o.names || o.label, is = () => String(get()) !== String(none), isOn = () => is() || typed.has(key), app = key.startsWith("app.");
  return { ...o, isOn, set: (...a) => { if (isOn()) typed.add(key); set(...a); }, get: () => isOn() ? get() : (app ? appKept : S.doc.fractal.kept)?.[key] ?? some,
    flip: on => (app ? (_, f) => f() : edit)(null, () => { const k = app ? appKept : kept(); if (on) { const v = k[key] ?? some; delete k[key]; set(v); } else { typed.delete(key); k[key] = get(); set(none); } }) };
}
// Every row starts with the place for its checkbox, so that the names line up.
export function gateOf(o) {
  if (!o.flip) return h("span", { class: "gate" });
  const b = h("input", { type: "checkbox", class: "gate", "aria-label": "Use " + o.label, title: "Use this setting or leave it out. Its value is kept." });
  b.onchange = () => o.flip(b.checked);
  return b;
}
const row = (o, control, refresh) => {
  const id = "c" + ++count, label = h("label", { for: id }, o.label), gate = gateOf(o);
  const input = control.matches?.("input, select, textarea") ? control : control.querySelector?.("[data-main]") || control;
  input.id = id;
  return { ...o, gate: o.flip ? gate : null, el: h("div", { class: "row" + (o.wide ? " wide" : "") }, gate, label, control, o.hint && o.show ? h("p", { class: "hint" }, o.hint) : null), refresh };
};
// ---------- the diamond for keyframes ----------
// What a click on it does, by the state of the setting. The colors are Blender's.
const KEY_SAYS = { "": "Click to add a keyframe at this frame, so that the value can move.", moves: "Moves, without a keyframe at this frame. Click to add one.", key: "Yellow: there is a keyframe at this frame. Click to remove it.",
  loose: "Orange: changed, but not kept yet. Click to keep it as a keyframe; on another frame it is gone.", formula: "Moves by a formula. Click to turn it into keyframes." };
export function paintKey(dia, state, ...boxes) {
  for (const b of [dia, ...boxes]) b.dataset.key = state;
  dia.textContent = state === "formula" ? "⇢◆" : state === "key" || state === "loose" ? "◆" : "◇";
  dia.setAttribute("aria-label", KEY_SAYS[state]); tip(dia, KEY_SAYS[state]);
}
const diamond = o => o.keyState ? h("button", { type: "button", class: "dia", onclick: () => o.keyClick() }) : null;

const idle = e => e !== document.activeElement;
const same = (el, v) => { if (idle(el) && el.value !== v) el.value = v; };

// A number, with a slider when it has a usual range. Typed values may go past the slider.
export function number(o) {
  o = bind(switchable(o));
  const step = o.step || 0.01, digits = o.digits ?? (step >= 1 ? 0 : 4);
  const box = h("input", { type: "number", step: "any", "data-main": "" });
  const bar = o.max !== undefined && o.slider !== false ? h("input", { type: "range", min: o.min ?? 0, max: o.max, step, "aria-label": o.label + " slider" }) : null;
  const apply = v => {
    if (!Number.isFinite(v)) return;
    if (o.whole) v = Math.round(v);
    o.set(clamp(v, o.hardMin ?? o.min ?? -Infinity, o.hardMax ?? Infinity));
  };
  box.oninput = () => !o.late && box.value !== "" && apply(+box.value);
  box.onchange = () => { if (o.late && box.value !== "") apply(+box.value); box.value = num(o.get(), digits); };
  box.onkeydown = e => { if (e.key === "ArrowUp" || e.key === "ArrowDown") { e.preventDefault(); apply(+(o.get() + (e.key === "ArrowUp" ? 1 : -1) * step * (e.shiftKey ? 10 : 1)).toFixed(6)); box.value = num(o.get(), digits); } };
  if (bar) bar.oninput = () => apply(+bar.value);
  const dia = diamond(o);
  return row(o, h("div", { class: "numrow" + (bar ? "" : " nobar") }, bar, box, o.unit ? h("span", { class: "unit" }, o.unit) : null, dia), () => {
    if (dia) paintKey(dia, o.keyState(), box);
    const v = o.get();
    same(box, num(v, digits));
    if (bar && idle(bar)) bar.value = v;
  });
}
// Three numbers: X, Y and Z.
export function vector(o) {
  o = bind(o);
  const boxes = ["X", "Y", "Z"].map((a, i) => {
    const b = h("input", { type: "number", step: "any", "aria-label": o.label + " " + a });
    b.oninput = () => { if (b.value !== "" && Number.isFinite(+b.value)) { const v = [...o.get()]; v[i] = +b.value; o.set(v, i); } };
    b.onkeydown = e => { if (e.key === "ArrowUp" || e.key === "ArrowDown") { e.preventDefault(); const v = [...o.get()]; v[i] = +(v[i] + (e.key === "ArrowUp" ? 1 : -1) * (o.step || 0.1) * (e.shiftKey ? 10 : 1)).toFixed(6); o.set(v, i); b.value = num(v[i], 4); } };
    return b;
  });
  const dia = diamond(o);
  return row(o, h("div", { class: "vec" + (dia ? " keyed" : ""), role: "group", "aria-label": o.label }, boxes.map((b, i) => h("span", { class: "ax" + i }, b)), dia), () => { if (dia) paintKey(dia, o.keyState(), ...boxes); o.get().forEach((v, i) => same(boxes[i], num(v, Math.abs(v) >= 100 ? 1 : Math.abs(v) >= 10 ? 2 : 3))); });
}
// A list to choose from.
export function select(o) {
  o = bind(switchable(o));
  const s = h("select", {}), fill = () => {
    // With a checkbox, "off" isn't a choice as well.
    const list = (typeof o.options === "function" ? o.options() : o.options).filter(([v]) => !o.flip || String(v) !== String(o.none)), key = JSON.stringify(list);
    if (s.dataset.key !== key) { s.dataset.key = key; s.replaceChildren(...list.map(([v, t]) => new Option(t, v))); }
  };
  s.onchange = () => o.set(s.value);
  return row(o, s, () => { fill(); s.value = String(o.get()); });
}
export function check(o) {
  o = bind(o);
  const b = h("input", { type: "checkbox" }), id = "c" + ++count;
  b.id = id;
  b.onchange = () => o.set(b.checked);
  return { ...o, el: h("div", { class: "row check" }, b, h("label", { for: id }, o.label), o.hint && o.show ? h("p", { class: "hint" }, o.hint) : null), refresh: () => { b.checked = !!o.get(); } };
}
export function text(o) {
  o = bind(switchable(o));
  const b = h("input", { type: "text", placeholder: o.placeholder || "", spellcheck: false });
  b.onchange = () => o.set(b.value.trim());
  return row(o, b, () => { same(b, o.get() || ""); if (o.ghost) b.placeholder = o.ghost(); });
}
// A file or folder: the button opens the system's file window.
export function path(o) {
  o = bind(o);
  const b = h("input", { type: "text", placeholder: o.placeholder || "Not chosen", spellcheck: false, "data-main": "" });
  b.onchange = () => o.set(b.value.trim());
  const go = h("button", { type: "button", onclick: async () => { try { const p = await pick({ mode: o.mode || "open", title: o.label, types: o.types || [], start: o.get() || (o.start ? o.start() : ""), name: o.name ? o.name() : "" }); if (p) o.set(p); } catch (e) { complain(e); } } }, "Choose…");
  const r = row({ ...o, wide: true }, h("div", { class: "pathrow" }, b, go), () => { same(b, o.get() || ""); r.el.dataset.more = o.get() || ""; b.scrollLeft = 1e6; });
  return r;
}
// Colors are linear in the project and sRGB on screen.
export const toHex = c => "#" + c.slice(0, 3).map(x => { x = clamp(x, 0, 1); return Math.round(255 * (x <= 0.0031308 ? 12.92 * x : 1.055 * x ** (1 / 2.4) - 0.055)).toString(16).padStart(2, "0"); }).join("");
export const fromHex = t => [1, 3, 5].map(i => { const x = parseInt(t.slice(i, i + 2), 16) / 255; return +(x <= 0.04045 ? x / 12.92 : ((x + 0.055) / 1.055) ** 2.4).toFixed(6); });
// A color, picked or typed as #rrggbb or as three numbers.
export function color(o) {
  o = bind({ ...o, isColor: true });
  const b = h("input", { type: "color", "data-main": "" }), t = h("input", { type: "text", class: "hex", spellcheck: false, "aria-label": o.label + " as a code", title: "The color as a code, such as #ff8800. You can also type three numbers from 0 to 1." });
  b.oninput = () => o.set(fromHex(b.value));
  t.onchange = () => {
    const s = t.value.trim(), hex = /^#?([0-9a-f]{3}|[0-9a-f]{6})$/i.exec(s), three = s.split(/[\s,]+/).map(Number);
    if (hex) o.set(fromHex("#" + (hex[1].length === 3 ? [...hex[1]].map(c => c + c).join("") : hex[1]).toLowerCase()));
    else if (three.length === 3 && three.every(x => Number.isFinite(x) && x >= 0)) o.set(three);
    t.blur(); refresh();
  };
  return row(o, h("div", { class: "colorrow" }, b, t), () => { b.value = toHex(o.get()); if (idle(t)) t.value = o.get().every(x => x <= 1) ? b.value : o.get().map(x => num(x, 2)).join(" "); });
}
export const note = (t, o = {}) => { ({ t, ...o } = bind({ t, ...o })); const el = h("p", { class: "note" + (o.how ? " " + o.how : "") }); return { ...o, el, refresh: () => { el.textContent = typeof t === "function" ? t() : t; } }; };
export const custom = (el, refresh, o = {}) => ({ ...bind({ ...o, refresh }), el });
export const buttons = (list, o = {}) => {
  list = list.map(bind); o = bind(o);
  const els = list.map(b => h("button", { type: "button", class: b.how || "", onclick: () => Promise.resolve(b.do()).catch(complain) }, b.label));
  return { ...o, list: els.map((el, i) => [el, list[i]]), el: h("div", { class: "btns" + (o.pairs ? " pairs" : "") }, els), refresh: () => list.forEach((b, i) => { if (b.when) els[i].classList.toggle("hidden", !b.when()); if (b.off) els[i].disabled = b.off(); if (b.text) els[i].textContent = b.text(); }) };
};
// The card with an estimate, kept in S[at] together with the project and the settings it was made for.
// lines: (its data, line, whether there are several files) => its rows. more: what follows them.
export function estimateCard({ at, settings, again, lines, more = () => [] }) {
  const el = h("div", { class: "estimate" }), line = (name, value, hint) => [h("dt", { title: hint }, name), h("dd", { title: hint }, value)];
  let shown = null;
  return custom(el, () => {
    const e = S[at]?.project === S.project ? S[at] : null, old = !!e && e.of !== settings(), key = e && JSON.stringify([e.data, e.log, old]);
    el.classList.toggle("hidden", !e);
    if (!e || key === shown) return;
    shown = key;
    el.className = "estimate" + (old ? " old" : "");
    const head = h("div", { class: "jobhead" }, h("b", {}, old ? "Estimate for the settings before" : "Estimate"), old ? h("button", { type: "button", title: "Estimates again with the settings you have now.", onclick: again }, "Again") : null,
      h("button", { type: "button", "aria-label": "Close the estimate", title: "Close the estimate", onclick: () => { S[at] = null; shown = null; refresh(); } }, "✕"));
    const rows = lines(e.data, line, e.data.frames > 1).flat().filter(Boolean);
    el.replaceChildren(head, ...(rows.length ? [h("dl", {}, rows)] : []), ...more(e));
  });
}
// Shortcut for a field of an object in the project: field(() => doc.scene.render, "samples", number, {...})
export function field(object, key, make, o) {
  return make({ ...o, get: () => { const v = object(); return v ? v[key] : 0; }, set: v => edit(o.label + key, () => { object()[key] = v; if (o.after) o.after(v); }, o.structure) });
}
export { baseName };
