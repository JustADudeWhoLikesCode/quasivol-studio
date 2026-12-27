// The row of a setting that can move, on the Fractal page and in the effects.
import { h, edit, refresh, toast } from "./core.js";
import { number, gateOf, paintKey } from "./controls.js";
import { C, A, CHANNELS, get, put, chanText, valueAt, isMoving, isAnim, errorOf, toggleKey, bakeChannel, setValue, setText, round4, within, limitText, leavesLimits, NEUTRAL, isOff, offValue, switchSetting, keyState } from "./channels.js";
import { fitView } from "./graph.js";
import { showEditor } from "./layout.js";

// A setting that can move: slider, number, a diamond for keyframes, and a
// button to type a formula instead.
const CURVE = '<svg viewBox="0 0 16 16" aria-hidden="true"><path d="M1.5 13C6 13 6 3 14.5 3"/></svg>';
// A setting that can move: slider, number, keyframe diamond and a field for a formula.
function movingRow(key, more = {}) {
  const c = CHANNELS[key], id = "ch_" + key;
  const bar = h("input", { type: "range", min: c.min, max: c.max, step: c.step, "aria-label": c.label + " slider" }), box = h("input", { type: "number", step: "any", id }), dia = h("button", { type: "button", class: "dia" });
  const fx = h("button", { type: "button", class: "fx", title: "Type a formula, such as 2 + 10*t or 30*sin(tau*t)" }, "ƒ"), line = h("input", { type: "text", class: "formula hidden", spellcheck: false, "aria-label": c.label + " formula", placeholder: "2 + 10*t" }), bad = h("p", { class: "hint bad hidden" });
  const curve = h("button", { type: "button", class: "fx hidden", title: "Show this curve in the graph editor", "aria-label": "Show this curve in the graph editor", onclick: () => { A.ch = key; A.hidden.delete(key); showEditor("graph"); requestAnimationFrame(() => fitView()); } });
  curve.innerHTML = CURVE;
  let typing = false;
  let asked = null;
  const set = v => { asked = v; if (Number.isFinite(v)) setValue(key, within(key, +v.toFixed(5))); };
  bar.oninput = () => set(+bar.value);
  box.oninput = () => box.value !== "" && set(+box.value);
  box.onchange = () => { box.value = round4(valueAt(key)); if (Number.isFinite(asked) && within(key, asked) !== asked) toast(limitText(key)); asked = null; };
  box.onkeydown = e => { if (e.key === "ArrowUp" || e.key === "ArrowDown") { e.preventDefault(); set(valueAt(key) + (e.key === "ArrowUp" ? 1 : -1) * c.step * (e.shiftKey ? 10 : 1)); box.value = round4(valueAt(key)); } };
  dia.onclick = () => (isMoving(key) && !C()[key] ? bakeChannel(key) : toggleKey(key));
  fx.onclick = () => { typing = !typing; refresh(); if (typing) requestAnimationFrame(() => requestAnimationFrame(() => { line.focus(); line.select(); })); };
  line.onchange = () => edit(null, () => { setText(key, line.value); A.ch = key; });
  line.onkeydown = e => { if (e.key === "Enter") line.blur(); };
  const label = h("label", { for: id }, h("i", { style: { background: c.color } }), c.label);
  label.onclick = () => { A.ch = key; refresh(); };
  const gate = gateOf({ label: c.label, flip: key in NEUTRAL ? on => switchSetting(key, on) : null });
  const el = h("div", { class: "row chan" }, gate, label, h("div", { class: "numrow" }, bar, box, h("span", { class: "unit" }, c.unit || ""), dia, fx, curve), line, bad);
  return { key, label: c.label, hint: c.hint, adv: c.adv, gate: key in NEUTRAL ? gate : null, isOn: () => !isOff(key), ...more, el, refresh() {
    const v = isOff(key) ? offValue(key) : valueAt(key), moving = isMoving(key), formula = moving && !C()[key], e = errorOf(key), state = keyState(key);
    if (box !== document.activeElement) box.value = Number.isFinite(v) ? round4(v) : "";
    if (bar !== document.activeElement) bar.value = Number.isFinite(v) ? v : 0;
    box.disabled = bar.disabled = formula || !!e;
    paintKey(dia, state, box);
    curve.classList.toggle("hidden", !(moving && isAnim()));
    const open = typing || formula || !!e;
    line.classList.toggle("hidden", !open); fx.classList.toggle("on", open);
    if (line !== document.activeElement) line.value = chanText(key);
    const far = e ? null : leavesLimits(key), where = far && moving && isAnim() ? " at frame " + far.frame : "", says = e || (far ? `${limitText(key)} It is ${round4(far.value)}${where}.` : "");
    bad.textContent = says; bad.classList.toggle("hidden", !says);
    label.classList.toggle("active", A.ch === key && isAnim());
  } };
}
// The same setting as a plain number, for the defaults of new projects.
const still = (key, more = {}) => { const c = CHANNELS[key]; return number({ label: c.label, min: c.min, max: c.max, step: c.step, unit: c.unit, adv: c.adv, hint: c.hint, ...more, get: () => +get(key), set: v => edit(null, () => put(key, String(within(key, v)))) }); };
export const channelRow = defaults => (defaults ? still : movingRow);
