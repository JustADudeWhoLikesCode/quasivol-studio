// The graph editor for animated settings. Mouse and keys work as in Blender.
import { KEY_COLOR, S, $, h, tip, edit, emit, touch, refresh, remember, snapshot, restore } from "./core.js";
import { calcHandles, compile, tidy, EASES, MODES, nextKeyId, curveText, simplifyCurve } from "./curves.js";
import { entry, provide, hintFor } from "./shortcuts.js";
import { pref, setPref } from "./prefs.js";
import { HINTS, PARTS } from "./hints.js";
import { hidden, toggle } from "./layout.js";
import { A, C, hasMesh, CHANS, CHANNELS, nameOf, inFolders, folderOf, isAnim, editable, bakeChannel, frameRange, ctxAt, chanText, valueAt, isMoving, shownChans, eachSel, changed, commitCurve, selectNone, putKey, startCurve, setAnimated, insertKeys, deleteSelected, setFrame, round4 } from "./channels.js";

function setMode(mode) { remember(); eachSel(k => { k.mode = mode; }); changed(); }
function setEase(e) { remember(); eachSel(k => { k.ease = e; }); changed(); }
function setHandles(t) { remember(); eachSel(k => { if (k.s || k.sl) k.tl = t; if (k.s || k.sr) k.tr = t; if (t === "aligned") alignFrom(k, "r"); }); changed(); }
function setExtend(x) { remember(); for (const key of editable()) if (key === A.ch || C()[key].keys.some(k => k.s)) C()[key].extend = x; changed(); }
function alignFrom(k, side) {  // keep the two handles in one line
  const a = side === "r" ? k.r : k.l, b = side === "r" ? k.l : k.r, d = a[0] - k.f;
  if (Math.abs(d) > 1e-9) b[1] = k.v + (a[1] - k.v) / d * (b[0] - k.f);
}
let clipboard = null;
function copyKeys() {
  const out = {}; let f0 = Infinity;
  eachSel((k, c, key) => { if (k.s) { (out[key] = out[key] || []).push(structuredClone(k)); f0 = Math.min(f0, k.f); } });
  if (f0 < Infinity) clipboard = { out, f0 };
}
// Pastes keyframes, the first one at the current frame.
function pasteKeys() {
  if (!clipboard) return;
  remember(); selectNone();
  for (const [key, list] of Object.entries(clipboard.out)) {
    if ((!C()[key] && isMoving(key)) || A.locked.has(key)) continue;
    const c = C()[key] || (C()[key] = { keys: [], extend: "hold" }), d = S.frame - clipboard.f0;
    for (const k of list) c.keys.push({ ...structuredClone(k), id: nextKeyId(), f: k.f + d, l: [k.l[0] + d, k.l[1]], r: [k.r[0] + d, k.r[1]], s: true });
  }
  changed();
}
function duplicateKeys() {
  const made = [];
  eachSel((k, c) => { if (k.s) made.push([c, { ...structuredClone(k), id: nextKeyId() }]); });
  if (!made.length) return false;
  selectNone();
  for (const [c, k] of made) { k.s = true; c.keys.push(k); }
  return true;
}
const shift = (k, df, dv) => { k.f += df; k.v += dv; k.l[0] += df; k.r[0] += df; k.l[1] += dv; k.r[1] += dv; };
// Moves the selected keyframes to whole frames, whole seconds, the cursor and so on.
function snapKeys(how) {
  remember();
  const fps = frameRange && S.doc.scene.timeline.fps || 24;
  eachSel((k, c, key) => {
    if (how === "flat") { k.l[1] = k.r[1] = k.v; k.tl = k.tr = "aligned"; return; }
    if (how === "value") return shift(k, 0, (G.cursor - G.nm[key][1]) / G.nm[key][0] - k.v);
    shift(k, (how === "frame" ? Math.round(k.f) : how === "second" ? Math.round((k.f - frameRange()[0]) / fps) * fps + frameRange()[0] : S.frame) - k.f, 0);
  });
  changed();
}
// Mirrors the selected keyframes at the current frame, at zero or at the cursor.
function mirrorKeys(how) {
  remember();
  eachSel((k, c, key) => {
    const turn = p => how === "frame" ? [2 * S.frame - p[0], p[1]] : how === "zero" ? [p[0], -p[1]] : [p[0], (2 * G.cursor - toN(key, p[1]) - G.nm[key][1]) / G.nm[key][0]];
    [k.f, k.v] = turn([k.f, k.v]); k.l = turn(k.l); k.r = turn(k.r);
    if (how === "frame") { [k.l, k.r] = [k.r, k.l]; [k.tl, k.tr] = [k.tr, k.tl]; }
  });
  changed();
}
function smoothKeys() {
  remember();
  for (const key of editable()) {
    const K = C()[key].keys, v = K.map(k => k.v);
    K.forEach((k, i) => { if (k.s && i && i < K.length - 1) shift(k, 0, (v[i - 1] + 2 * v[i] + v[i + 1]) / 4 - k.v); });
  }
  changed();
}
// Keyframes the curve goes through anyway.
function cleanKeys() {
  remember();
  for (const key of editable()) {
    const c = C()[key], range = Math.max(...c.keys.map(k => k.v)) - Math.min(...c.keys.map(k => k.v)), near = Math.max(range * 1e-4, 1e-6);
    for (const k of c.keys.filter(k => k.s)) {
      const i = c.keys.indexOf(k), p = c.keys[i - 1], n = c.keys[i + 1];
      if (!p || !n || c.keys.length < 3) continue;
      const without = structuredClone(c); without.keys.splice(i, 1); calcHandles(without);
      const a = compile(curveText(c)).fn, b = compile(curveText(without)).fn;
      let same = true;
      for (let j = 0; j <= 16 && same; j++) { const f = p.f + (n.f - p.f) * j / 16; same = Math.abs(a({ frame: f }) - b({ frame: f })) <= near; }
      if (same) { c.keys = without.keys; }
    }
  }
  changed();
}
function simplifyKeys(percent) {
  remember();
  for (const key of editable()) if (C()[key].keys.some(k => k.s)) C()[key] = simplifyCurve(C()[key], percent / 100);
  changed();
}
// A keyframe on every frame between the first and the last selected one.
function sampleKeys() {
  remember();
  for (const key of editable()) {
    const c = C()[key], on = c.keys.filter(k => k.s), fn = compile(curveText(c)).fn;
    if (on.length < 2) continue;
    const a = Math.ceil(on[0].f), b = Math.floor(on[on.length - 1].f), made = [];
    for (let f = a; f <= b && made.length < 20000; f++) made.push({ ...structuredClone(on[0]), id: nextKeyId(), f, v: fn({ frame: f }), mode: "linear", l: [f, 0], r: [f, 0], tl: "auto_clamped", tr: "auto_clamped", s: true });
    c.keys = [...c.keys.filter(k => k.f < a || k.f > b), ...made];
  }
  changed();
}
function jumpToSelected() {
  let n = 0, f = 0;
  eachSel(k => { n++; f += k.f; });
  if (n) setFrame(f / n, true);
}

// ---------- selecting ----------
const allKeys = fn => { for (const key of editable()) C()[key].keys.forEach((k, i, K) => fn(k, i, K, key)); };
const pickKeys = test => { allKeys((k, i, K, key) => { k.s = !!test(k, i, K, key); k.sl = k.sr = false; }); refresh(); };
function growSelection(by) {
  const on = new Set();
  allKeys((k, i, K) => { if (by > 0 ? k.s || K[i - 1]?.s || K[i + 1]?.s : k.s && K[i - 1]?.s && K[i + 1]?.s) on.add(k); });
  pickKeys(k => on.has(k));
}
function selectColumn() {
  const on = new Set();
  allKeys(k => { if (k.s) on.add(tidy(k.f, 3)); });
  if (!on.size) on.add(tidy(S.frame, 3));
  pickKeys(k => on.has(tidy(k.f, 3)));
}
function selectCurve() {
  const hit = pick(G.mx, G.my), key = hit ? hit.key : A.ch;
  if (hit) A.ch = key;
  pickKeys((k, i, K, x) => x === key || k.s);
}
const selectedChans = () => { const l = editable().filter(k => C()[k].keys.some(q => q.s || q.sl || q.sr)); return l.length ? l : [A.ch]; };

export const G = { x0: -4, x1: 124, y0: 0, y1: 9, L: 50, T: 22, w: 0, h: 0, norm: false, op: null, pivot: "center", cursor: 0, near: false, radius: 20, circle: 28, nm: {}, mx: 0, my: 0, dirty: true, layer: document.createElement("canvas") };
const snaps = () => pref("keySnap") !== !!G.ctrl;
const gX = f => G.L + (f - G.x0) / (G.x1 - G.x0) * (G.w - G.L), gF = x => G.x0 + (x - G.L) / (G.w - G.L) * (G.x1 - G.x0);
const gY = n => G.T + (G.y1 - n) / (G.y1 - G.y0) * (G.h - G.T), gN = y => G.y1 - (y - G.T) / (G.h - G.T) * (G.y1 - G.y0);
function refreshNorm() {  // Normalize: each curve's own range becomes -1..1
  for (const key of shownChans()) {
    let lo = Infinity, hi = -Infinity;
    if (C()[key]) for (const k of C()[key].keys) { lo = Math.min(lo, k.v); hi = Math.max(hi, k.v); }
    else { const [a, b] = frameRange(), st = Math.max(1, (b - a) / 200); for (let f = a; f <= b; f += st) { const v = valueAt(key, f); lo = Math.min(lo, v); hi = Math.max(hi, v); } }
    G.nm[key] = !G.norm ? [1, 0] : hi - lo < 1e-9 ? [1, -lo] : [2 / (hi - lo), -(hi + lo) / (hi - lo)];
  }
}
const toN = (key, v) => v * G.nm[key][0] + G.nm[key][1];
const vY = (key, v) => gY(toN(key, v));
function zoom(sx, sy, f = (G.x0 + G.x1) / 2, n = (G.y0 + G.y1) / 2) {
  const w = (G.x1 - G.x0) * sx, v = (G.y1 - G.y0) * sy;
  if (w > 0.5 && w < 1e6) { G.x0 = f + (G.x0 - f) * sx; G.x1 = f + (G.x1 - f) * sx; }
  if (v > 1e-7 && v < 1e9) { G.y0 = n + (G.y0 - n) * sy; G.y1 = n + (G.y1 - n) * sy; }
  G.dirty = true; drawGraph();
}
function showFrame() { const d = S.frame - (G.x0 + G.x1) / 2; G.x0 += d; G.x1 += d; G.dirty = true; drawGraph(); }

// Shows all curves, or only the selected keyframes.
export function fitView(selected) {
  if (!S.doc) return;
  refreshNorm();
  let a = Infinity, b = -Infinity, lo = Infinity, hi = -Infinity;
  const add = (key, f, v) => { a = Math.min(a, f); b = Math.max(b, f); lo = Math.min(lo, toN(key, v)); hi = Math.max(hi, toN(key, v)); };
  for (const key of shownChans()) {
    if (C()[key]) for (const k of C()[key].keys) { if (!selected || k.s) add(key, k.f, k.v); }
    else if (!selected) { const [p, q] = frameRange(), st = Math.max(1, (q - p) / 100); for (let f = p; f <= q; f += st) add(key, f, valueAt(key, f)); }
  }
  if (!selected) { const [p, q] = frameRange(); a = Math.min(a, p); b = Math.max(b, q); }
  if (!(b >= a)) return;
  if (!(hi >= lo)) { lo = 0; hi = 10; }
  const px = Math.max((b - a) * 0.04, 2), py = Math.max((hi - lo) * 0.12, G.norm ? 0.1 : (hi - lo) < 1e-9 ? 1 : 0);
  Object.assign(G, { x0: a - px, x1: b + px, y0: lo - py, y1: hi + py });
  refreshGraph();
}
function niceStep(span, px, min) {
  const raw = span * min / Math.max(px, 1), p = 10 ** Math.floor(Math.log10(raw));
  return [1, 2, 5, 10].map(m => m * p).find(s => s >= raw);
}
// Draws the curves, which are kept as a picture, and on top what moves: the current frame and the cursor.
function drawGraph() {
  if (!G.w) return;
  const dpr = window.devicePixelRatio || 1, c = $("gc").getContext("2d");
  if (G.dirty) { G.dirty = false; drawCurves(G.layer.getContext("2d"), dpr); }
  c.setTransform(1, 0, 0, 1, 0, 0); c.drawImage(G.layer, 0, 0); c.setTransform(dpr, 0, 0, dpr, 0, 0);
  const x = gX(S.frame);
  if (x >= G.L - 1) {
    c.fillStyle = "#32cd32"; c.fillRect(x - 1, G.T, 2, G.h);
    const s = String(S.frame), w = Math.max(26, s.length * 8 + 10);
    c.beginPath(); c.rect(x - w / 2, 2, w, 18); c.fill();
    c.fillStyle = "#fff"; c.font = "12px 'Ubuntu Mono', monospace"; c.textAlign = "center"; c.textBaseline = "middle"; c.fillText(s, x, 11.5);
  }
  if (G.pivot === "cursor") { const y = gY(G.cursor); if (y > G.T) { c.fillStyle = "rgba(125,255,90,.75)"; c.fillRect(G.L, y - 0.5, G.w, 1); } }
  if (G.op && G.op.type === "circle") { c.strokeStyle = "#fff"; c.beginPath(); c.arc(G.mx, G.my, G.circle, 0, 7); c.stroke(); }
  if (G.near && G.op && G.op.orig) { c.strokeStyle = "rgba(255,255,255,.4)"; c.beginPath(); c.arc(G.op.cx + (G.op.type === "move" ? G.op.vx - G.op.sx : 0), G.op.cy, G.radius / (G.x1 - G.x0) * (G.w - G.L), 0, 7); c.stroke(); }
  if (G.op && G.op.type === "box") {
    const o = G.op; c.strokeStyle = "#fff"; c.setLineDash([4, 3]); c.strokeRect(Math.min(o.sx, G.mx), Math.min(o.sy, G.my), Math.abs(G.mx - o.sx), Math.abs(G.my - o.sy)); c.setLineDash([]);
  }
}
// Draws the grid, the curves, their keyframes and handles.
function drawCurves(c, dpr) {
  const { w, h, L, T } = G;
  c.setTransform(dpr, 0, 0, dpr, 0, 0);
  c.fillStyle = "#0d110d"; c.fillRect(0, 0, w, h);
  const [a, b] = frameRange();
  c.fillStyle = "#141913"; c.fillRect(Math.max(L, gX(a)), T, Math.max(0, gX(b) - Math.max(L, gX(a))), h);
  c.font = "11px 'Ubuntu Mono', monospace"; c.textBaseline = "middle"; c.lineWidth = 1;
  const sx = Math.max(1, niceStep(G.x1 - G.x0, w - L, 62)), sy = niceStep(G.y1 - G.y0, h - T, 34);
  for (let f = Math.ceil(G.x0 / sx) * sx; f <= G.x1; f += sx) { c.fillStyle = "#1f271f"; c.fillRect(Math.round(gX(f)), T, 1, h); }
  for (let n = Math.ceil(G.y0 / sy) * sy; n <= G.y1; n += sy) { c.fillStyle = Math.abs(n) < sy / 1e3 ? "#435443" : "#1f271f"; c.fillRect(L, Math.round(gY(n)), w, 1); }
  c.save(); c.beginPath(); c.rect(L, T, w - L, h - T); c.clip();
  const list = shownChans().sort((p, q) => (p === A.ch) - (q === A.ch));
  for (const key of list) {
    const e = compile(chanText(key)), ctx = ctxAt(0), col = CHANNELS[key].color;
    const ext = ctx.end > ctx.start ? ctx.end - ctx.start : 1, step = Math.min(2, Math.max(0.25, 900 / w));
    c.strokeStyle = col; c.lineWidth = key === A.ch ? 2.2 : 1.4; c.setLineDash(C()[key] ? [] : [6, 4]); c.beginPath();
    const at = f => vY(key, e.fn({ ...ctx, frame: f, t: (f - ctx.start) / ext, time: (f - ctx.start) / ctx.fps }));
    const stops = new Set();
    for (let x = L; x <= w; x += step) stops.add(gF(x));
    if (C()[key]) for (const k of C()[key].keys) { stops.add(k.f); if (k.mode === "constant") stops.add(k.f - 1e-6); }
    // Outside the first and last keyframe the curve is an extrapolation: fainter.
    const K = C()[key]?.keys, order = [...stops].sort((p, q) => p - q), z = K && K[K.length - 1].f;
    for (const part of K ? [f => f <= K[0].f, f => f >= K[0].f && f <= z, f => f >= z] : [() => true]) {
      let first = true;
      c.beginPath(); c.globalAlpha = (K && (!part((K[0].f + z) / 2) || K.length < 2) ? 0.45 : 1) * (A.locked.has(key) ? 0.6 : 1);
      for (const f of order) { if (!part(f)) continue; const y = at(f); if (!Number.isFinite(y)) { first = true; continue; } c[first ? "moveTo" : "lineTo"](gX(f), Math.max(-1e4, Math.min(1e4, y))); first = false; }
      c.stroke();
    }
    c.globalAlpha = 1; c.setLineDash([]);
  }
  for (const key of list) if (C()[key]) for (const k of C()[key].keys) {
    const x = gX(k.f), y = vY(key, k.v), i = C()[key].keys.indexOf(k), prev = C()[key].keys[i - 1];
    if ((k.s || k.sl || k.sr || pref("allHandles")) && !A.locked.has(key)) {
      const hs = [];
      if (!prev || prev.mode === "bezier") hs.push([k.l, k.sl, k.tl]);
      if (k.mode === "bezier") hs.push([k.r, k.sr, k.tr]);
      for (const [p, on, t] of hs) {
        c.strokeStyle = { free: "#9db09d", aligned: "#c98ad8", vector: "#7fbf6a" }[t] || "#e0b64c"; c.lineWidth = 1.2;
        c.beginPath(); c.moveTo(x, y); c.lineTo(gX(p[0]), vY(key, p[1])); c.stroke();
        c.beginPath(); c.arc(gX(p[0]), vY(key, p[1]), 3.6, 0, 7); c.fillStyle = on ? "#fff" : "#0d110d"; c.fill(); c.stroke();
      }
    }
    c.beginPath(); c.moveTo(x, y - 5.5); c.lineTo(x + 5.5, y); c.lineTo(x, y + 5.5); c.lineTo(x - 5.5, y); c.closePath();
    c.fillStyle = A.locked.has(key) ? "#697a69" : k.s ? KEY_COLOR : "#e8e8e3"; c.fill(); c.strokeStyle = "#000"; c.lineWidth = 1; c.stroke();
  }
  c.restore();
  c.fillStyle = "#101410"; c.fillRect(0, 0, w, T); c.fillRect(0, 0, L, h);
  c.fillStyle = "#a2b4a2"; c.textAlign = "center";
  for (let f = Math.ceil(G.x0 / sx) * sx; f <= G.x1; f += sx) if (gX(f) > L + 8) c.fillText(tidy(f, 2), gX(f), T / 2);
  c.textAlign = "right";
  for (let n = Math.ceil(G.y0 / sy) * sy; n <= G.y1; n += sy) if (gY(n) > T + 8) c.fillText(tidy(n, 4), L - 6, gY(n));
}
// Draws the whole editor anew.
export function refreshGraph() {
  if (!G.op || G.op.type === "box" || G.op.type === "pan" || G.op.type === "scrub") refreshNorm();
  else for (const k of shownChans()) if (!G.nm[k]) G.nm[k] = [1, 0];
  G.dirty = true; drawGraph(); refreshKeyPanel(); drawChannels();
  $("g_snap").setAttribute("aria-pressed", pref("keySnap")); $("g_norm").setAttribute("aria-pressed", G.norm); $("g_near").setAttribute("aria-pressed", G.near);
  const ready = graphReady();
  $("g_tip").textContent = !ready ? "" : G.op && G.op.hint ? G.op.hint : G.stack ? G.stack : shownChans().length ? "" : `All curves are hidden. ${hintFor("graph", "channel.show")} shows them.`;
  $("g_start").classList.toggle("hidden", ready);
  for (const id of ["gm_view", "gm_select", "gm_channel", "gm_key", "g_near", "g_snap", "g_norm", "g_fit"]) $(id).disabled = !ready;
  if (!ready) drawStart();
}
// Is there anything to edit?
export const graphReady = () => isAnim() && CHANS.some(isMoving);

// ---------- nothing moves yet ----------
const start = { key: "", kind: "" };
// Where a first curve could go, so that something is to be seen at once.
function goal(key) {
  const c = CHANNELS[key], v = round4(valueAt(key)), far = (c.max - c.min) * 0.25;
  if (c.unit === "°") return v + 360;
  if (key === "julia_mix") return v < 0.5 ? 1 : 0;
  const step = Math.max(c.step, far > 2 ? 1 : 0);
  return +(Math.round((v + far <= c.max ? v + far : v - far) / step) * step).toFixed(4);
}
const byFolder = (keys, on) => inFolders(keys).map(([name, list]) => h("optgroup", { label: name }, list.map(k => new Option(CHANNELS[k].label, k, false, k === on))));
// What the empty editor says, with a button to begin.
function drawStart() {
  const box = $("g_start"), off = CHANS.some(isMoving), key = CHANNELS[A.ch] ? A.ch : "power", state = [off, key, off ? "" : round4(valueAt(key)), S.project, hasMesh()].join();
  if (start.kind === state || (!off && box.contains(document.activeElement) && start.key === key)) return;
  start.kind = state; start.key = key;
  if (off) return box.replaceChildren(h("b", {}, "The animation is switched off"), h("p", { class: "note" }, "The curves are still there."),
    h("button", { type: "button", class: "primary", onclick: () => { edit(null, () => setAnimated(true), true); requestAnimationFrame(() => fitView()); } }, "Switch it on"));
  const field = (label, value) => h("input", { type: "number", step: "any", value, title: label === "First value" ? "The value at the first frame" : "The value at the last frame", "aria-label": label }), from = field("First value", round4(valueAt(key))), to = field("Last value", goal(key));
  const which = h("select", { "aria-label": "Setting", title: "The setting that should move", onchange: e => { A.ch = e.target.value; start.kind = ""; e.target.blur(); refresh(); } }, byFolder(CHANS.filter(k => !CHANNELS[k].mesh || hasMesh()), key));
  const go = () => {
    if (from.value === "" || to.value === "") return;
    startCurve(key, +from.value, +to.value);
    requestAnimationFrame(() => fitView()); $("graph").focus({ preventScroll: true });
  };
  for (const i of [from, to]) i.onkeydown = e => { if (e.key === "Enter") go(); };
  box.replaceChildren(h("b", {}, "Make a setting move"), h("div", { class: "line" }, which, "from", from, "to", to, CHANNELS[key].unit || "", h("button", { type: "button", class: "primary", title: "Adds a keyframe with each value, at the first and at the last frame", onclick: go }, "Make it move")),
    h("p", { class: "note" }, "This draws a curve over all frames that you can bend. Or press the ◇ beside any setting to add a keyframe yourself."));
}

// ---------- picking and transforms ----------
function pick(x, y) {
  let best = null, bd = 9;
  const test = (px, py, hit) => { const d = Math.hypot(px - x, py - y); if (d < bd) { bd = d; best = hit; } };
  const list = editable().sort((p, q) => (p === A.ch) - (q === A.ch));
  for (const key of list) C()[key].keys.forEach((k, i) => {
    const prev = C()[key].keys[i - 1];
    test(gX(k.f), vY(key, k.v) + 0.01, { key, k, part: "s" });
    if (!(k.s || k.sl || k.sr || pref("allHandles"))) return;
    if (!prev || prev.mode === "bezier") test(gX(k.l[0]), vY(key, k.l[1]), { key, k, part: "sl" });
    if (k.mode === "bezier") test(gX(k.r[0]), vY(key, k.r[1]), { key, k, part: "sr" });
  });
  if (best) return best;
  for (const key of shownChans()) if (Math.abs(vY(key, valueAt(key, gF(x))) - y) < 7) best = { key, part: "curve" };
  return best;
}
// The keyframes that lie on top of each other at a place, nearest first.
function stack(x, y) {
  const near = [];
  for (const key of editable()) for (const k of C()[key].keys) { const d = Math.hypot(gX(k.f) - x, vY(key, k.v) - y); if (d < 9) near.push([d, { key, k, part: "s" }]); }
  return near.sort((p, q) => p[0] - q[0]).map(n => n[1]);
}
const nothingSelected = () => { let n = 0; eachSel(() => n++); return !n; };
// Starts moving, turning or scaling keyframes, a selection box or a shift of the view.
function beginOp(type, extra = {}) {
  if (["move", "scale", "rotate"].includes(type)) {
    if (nothingSelected()) return;
    extra.before = extra.before || snapshot();
    extra.orig = structuredClone(C());
    let a = Infinity, b = -Infinity, lo = Infinity, hi = -Infinity;
    eachSel((k, c, key) => { a = Math.min(a, k.f); b = Math.max(b, k.f); const n = toN(key, k.v); lo = Math.min(lo, n); hi = Math.max(hi, n); });
    extra.cx = gX((a + b) / 2); extra.cy = gY((lo + hi) / 2);
    if (G.pivot === "cursor" && type !== "move") { extra.cx = gX(S.frame); extra.cy = gY(G.cursor); }
  }
  G.op = { type, sx: G.mx, sy: G.my, lock: "", num: "", ...extra };
  // Where the mouse counts as being: with Shift held it moves ten times slower.
  G.op.vx = G.mx; G.op.vy = G.my;
  if (extra.orig) applyOp();
}
// Follows the mouse, or the number that was typed, during such a movement.
function applyOp() {
  const o = G.op, num = o.num === "" || o.num === "-" || o.num === "." ? null : Number(o.num);
  const fpp = (G.x1 - G.x0) / (G.w - G.L), npp = (G.y1 - G.y0) / (G.h - G.T);
  let map;
  if (o.type === "move") {
    let df = o.lock === "y" ? 0 : (o.vx - o.sx) * fpp, dn = o.lock === "x" ? 0 : -(o.vy - o.sy) * npp, dv = null;
    if (num !== null) { if (o.lock === "y") { df = 0; dv = num; } else { df = num; dn = 0; } }
    map = (key, f, v) => [f + df, v + (dv !== null ? dv : dn / G.nm[key][0])];
    o.hint = `Move  ${tidy(snaps() ? Math.round(df) : df, 2)} frames, ${tidy(dv !== null ? dv : dn, 3)} ${G.norm && dv === null ? "(normalized)" : ""}`;
  } else if (o.type === "scale") {
    const r0 = Math.max(Math.hypot(o.sx - o.cx, o.sy - o.cy), 8), s = num !== null ? num : Math.hypot(o.vx - o.cx, o.vy - o.cy) / r0;
    const cf = gF(o.cx), cn = gN(o.cy), sf = o.lock === "y" ? 1 : s, sv = o.lock === "x" ? 1 : s;
    map = (key, f, v) => [cf + (f - cf) * sf, ((cn + (toN(key, v) - cn) * sv) - G.nm[key][1]) / G.nm[key][0]];
    o.hint = `Scale  ${tidy(s, 3)}`;
  } else {
    const A = num !== null ? num * Math.PI / 180 : Math.atan2(o.vy - o.cy, o.vx - o.cx) - Math.atan2(o.sy - o.cy, o.sx - o.cx), ca = Math.cos(A), sa = Math.sin(A);
    map = (key, f, v) => { const x = gX(f) - o.cx, y = vY(key, v) - o.cy; return [gF(o.cx + x * ca - y * sa), (gN(o.cy + x * sa + y * ca) - G.nm[key][1]) / G.nm[key][0]]; };
    o.hint = `Rotate  ${tidy(A * 180 / Math.PI, 1)}°`;
  }
  if (o.lock) o.hint += `  (${o.lock === "x" ? "frames" : "value"} only)`;
  if (o.num) o.hint += `  [${o.num}]`;
  if (G.near) o.hint += `  Proportional: ${tidy(G.radius, 1)} frames (scroll to change)`;
  const moved = [];
  for (const key of Object.keys(o.orig)) {
    const src = o.orig[key];
    const chosen = src.keys.filter(k => k.s);
    if (!src.keys.some(k => k.s || k.sl || k.sr) || A.hidden.has(key) || A.locked.has(key)) continue;
    const c = structuredClone(src);
    for (const k of c.keys) {
      if (!k.s && G.near && chosen.length && !(k.sl || k.sr)) {
        // Proportional: neighbors follow, less the farther away they are.
        const d = Math.min(...chosen.map(x => Math.abs(x.f - k.f))) / G.radius, w = d < 1 ? (1 - d) ** 2 * (1 + 2 * d) : 0;
        if (w) { const [f, v] = map(key, k.f, k.v), nf = snaps() ? Math.round(k.f + (f - k.f) * w) : k.f + (f - k.f) * w; shift(k, nf - k.f, (v - k.v) * w); }
      } else if (k.s && G.pivot === "each" && o.type !== "move") {
        for (const h of ["l", "r"]) { const m = map(key, ...k[h]), z = map(key, k.f, k.v); k[h] = [k.f + m[0] - z[0], k.v + m[1] - z[1]]; }
        if (k.l[0] > k.r[0]) [k.l, k.r] = [k.r, k.l];
        k.l[0] = Math.min(k.l[0], k.f); k.r[0] = Math.max(k.r[0], k.f);
        if (k.tl !== "free") k.tl = "aligned"; if (k.tr !== "free") k.tr = "aligned";
      } else if (k.s) {
        const [f, v] = map(key, k.f, k.v), nf = snaps() ? Math.round(f) : +f.toFixed(3), nv = o.type === "move" && Math.abs(v - k.v) < 1e-12 ? k.v : +v.toFixed(5);
        const l = map(key, ...k.l), r = map(key, ...k.r);
        k.l = [l[0] + nf - f, l[1] + nv - v]; k.r = [r[0] + nf - f, r[1] + nv - v];
        if (k.l[0] > k.r[0]) [k.l, k.r] = [k.r, k.l];
        k.f = nf; k.v = nv;
      } else for (const [flag, h, t, ot] of [["sl", "l", "tl", "tr"], ["sr", "r", "tr", "tl"]]) {
        if (!k[flag]) continue;
        if (k[t].startsWith("auto")) { k[t] = "aligned"; if (k[ot].startsWith("auto")) k[ot] = "aligned"; }
        else if (k[t] === "vector") k[t] = "free";
        const p = map(key, ...k[h]);
        k[h] = [h === "l" ? Math.min(p[0], k.f) : Math.max(p[0], k.f), p[1]];
        if (k[ot] === "aligned" && k[t] === "aligned") alignFrom(k, h);
      }
    }
    C()[key] = c; moved.push(key);
  }
  for (const key of moved) commitCurve(key);
  touch();
}
// Ends it. ok: keep the result; otherwise everything goes back.
function endOp(ok) {
  const o = G.op; G.op = null;
  if (!o) return;
  if (o.orig) {
    if (!ok) { if (o.undoTo) return restore(o.undoTo); for (const k of Object.keys(o.orig)) C()[k] = o.orig[k]; changed(); return; }
    remember(o.undoTo || o.before);
    changed();
  } else if (o.type === "box") {
    const [x0, x1] = [o.sx, G.mx].sort((p, q) => p - q), [y0, y1] = [o.sy, G.my].sort((p, q) => p - q);
    if (!o.add && !o.less) selectNone();
    if (x1 - x0 > 3 || y1 - y0 > 3)
      for (const key of editable()) for (const k of C()[key].keys) {
        const x = gX(k.f), y = vY(key, k.v);
        if (x >= x0 && x <= x1 && y >= y0 && y <= y1) { k.s = !o.less; if (o.less) k.sl = k.sr = false; else A.ch = key; }
      }
    refresh();
  } else refresh();
}
// items: entry(...) or { label, keys, do, on, off }, "-" for a line. Opens at the mouse, or below a button.
function menu(title, items, button) {
  closeMenu();
  const back = () => $("graph").focus({ preventScroll: true });
  const m = h("div", { id: "menu", role: "menu" }, title ? h("b", {}, title) : null, items.map(i => i === "-" ? h("hr") : i.title ? h("b", {}, i.title) : h("button", { type: "button", role: "menuitem", disabled: i.off, title: i.hint || HINTS[i.label], onclick: () => { closeMenu(); back(); i.do(); } }, h("span", {}, (i.on === undefined ? "" : i.on ? "✓ " : "\u2003") + i.label), i.keys ? h("kbd", {}, i.keys) : null)));
  document.body.append(m);
  m.onkeydown = e => {
    const l = [...m.querySelectorAll("button:not(:disabled)")], k = l.indexOf(document.activeElement);
    if (e.key === "ArrowDown") l[(k + 1) % l.length].focus(); else if (e.key === "ArrowUp") l[(k - 1 + l.length) % l.length].focus();
    else if (e.key === "Escape") { closeMenu(); back(); }
    // As in Blender, a letter picks the next entry that starts with it.
    else if (/^[a-z]$/i.test(e.key) && !e.metaKey && !e.ctrlKey) [...l.slice(k + 1), ...l.slice(0, k + 1)].find(b => b.textContent.trim()[0]?.toLowerCase() === e.key.toLowerCase())?.focus();
    else return;
    e.preventDefault(); e.stopPropagation();
  };
  const r = (button || $("graph")).getBoundingClientRect(), x = button ? r.left : r.left + G.mx, y = button ? r.bottom + 4 : r.top + G.my;
  m.style.maxHeight = innerHeight - 16 + "px";
  m.style.left = Math.max(8, Math.min(x, innerWidth - m.offsetWidth - 8)) + "px";
  m.style.top = Math.max(8, Math.min(y, innerHeight - m.offsetHeight - 8)) + "px";
  m.querySelector("button:not(:disabled)")?.focus({ preventScroll: true });
}
function closeMenu() { const m = $("menu"); if (m) m.remove(); }
const cap = s => s[0].toUpperCase() + s.slice(1).replace("_", " ").replace("-", " ");
const MODE_NAMES = { sine: "Sinusoidal", quad: "Quadratic", cubic: "Cubic", quart: "Quartic", quint: "Quintic", expo: "Exponential", circ: "Circular" };
export const modeName = m => MODE_NAMES[m] || cap(m);
const EASE_OPTS = [["auto", "Automatic easing"], ["in", "Ease in"], ["out", "Ease out"], ["in-out", "Ease in and out"]];
export const HANDLE_OPTS = [["free", "Free"], ["aligned", "Aligned"], ["vector", "Vector"], ["auto", "Automatic"], ["auto_clamped", "Auto clamped"]];
const EXTEND_OPTS = [["hold", "Constant extrapolation"], ["linear", "Linear extrapolation"], ["cycle", "Make cyclic (repeat)"]];
const list = (opts, fn) => opts.map(([v, n]) => ({ label: n, do: () => fn(v) }));
const modeMenu = () => menu("Interpolation", list(MODES.map(m => [m, modeName(m)]), setMode));
const g = (id, more) => entry("graph", id, more), none = () => nothingSelected();
const MENUS = {
  View: () => [g("view.all"), g("view.selected", { off: none() }), g("view.frame"), "-", g("view.in"), g("view.out"), "-", g("view.normalize", { on: G.norm }), g("view.handles", { on: pref("allHandles") }), g("view.channels", { on: !hidden("hideChannels") }), g("view.panel", { on: !hidden("hideKey") })],
  Select: () => [g("select.all"), g("select.none"), g("select.invert"), "-", g("select.box"), g("select.circle"), "-", g("select.column"), g("select.linked"), g("select.before"), g("select.after"), "-", g("select.more"), g("select.less")],
  Channel: () => [g("channel.hide"), g("channel.solo"), g("channel.show"), "-", g("channel.lock", { on: A.locked.has(A.ch) }), g("channel.extend"), g("channel.bake", { off: !(isMoving(A.ch) && !C()[A.ch]) })],
  Key: () => [g("key.insert"), g("key.delete", { off: none() }), g("key.duplicate", { off: none() }), g("key.copy", { off: none() }), g("key.paste", { off: !clipboard }), "-", g("key.move", { off: none() }), g("key.scale", { off: none() }), g("key.rotate", { off: none() }), g("key.snap", { off: none() }), g("key.mirror", { off: none() }), "-", g("key.mode", { off: none() }), g("key.ease", { off: none() }), g("key.handles", { off: none() }), "-", g("key.smooth", { off: none() }), g("key.clean", { off: none() }), g("key.simplify", { off: none() }), g("key.sample", { off: none() }), "-", g("key.jump", { off: none() })],
};
const everything = () => ["Key", "Select", "Channel", "View"].map(k => ({ label: k + " ▸", hint: PARTS["gm_" + k.toLowerCase()], do: () => menu(k, MENUS[k]()) }));
const PIVOTS = [["center", "Middle of the selection"], ["cursor", "Cursor: current frame and value line"], ["each", "Each keyframe by itself (handles only)"]];
const moveWith = type => { if (G.op) endOp(true); beginOp(type); };
const flip = k => setPref(k, !pref(k));
const COMMANDS = {
  "view.all": () => fitView(), "view.selected": () => fitView(true), "view.frame": showFrame, "view.in": () => zoom(0.8, 0.8), "view.out": () => zoom(1.25, 1.25),
  "view.normalize": () => { G.norm = !G.norm; fitView(); refresh(); }, "view.handles": () => { flip("allHandles"); refresh(); }, "view.channels": () => toggle("hideChannels"), "view.panel": () => toggle("hideKey"),
  "select.all": () => { let all = true; allKeys(k => { all &&= !!k.s; }); all ? (selectNone(), refresh()) : pickKeys(() => true); }, "select.none": () => { selectNone(); refresh(); }, "select.invert": () => pickKeys(k => !k.s),
  "select.box": () => { G.op = { type: "boxwait", hint: "Draw a box: Shift adds, Ctrl removes" }; refreshGraph(); }, "select.circle": () => { G.op = { type: "circle", hint: "Paint over keyframes: Shift removes, scroll changes the size, Esc ends" }; refreshGraph(); },
  "select.column": selectColumn, "select.linked": selectCurve, "select.before": () => pickKeys(k => k.f <= S.frame), "select.after": () => pickKeys(k => k.f >= S.frame), "select.more": () => growSelection(1), "select.less": () => growSelection(-1),
  "channel.hide": () => { for (const k of selectedChans()) A.hidden.add(k); refresh(); }, "channel.solo": () => { const on = selectedChans(); for (const k of CHANS) if (isMoving(k) && !on.includes(k)) A.hidden.add(k); refresh(); }, "channel.show": () => { A.hidden.clear(); refresh(); },
  "channel.lock": () => { A.locked.has(A.ch) ? A.locked.delete(A.ch) : A.locked.add(A.ch); refresh(); }, "channel.extend": () => menu("Extrapolation", list(EXTEND_OPTS, setExtend)), "channel.bake": () => { if (isMoving(A.ch) && !C()[A.ch]) bakeChannel(A.ch); },
  "key.insert": () => insertKeys(targets()), "key.delete": deleteSelected, "key.move": () => moveWith("move"), "key.scale": () => moveWith("scale"), "key.rotate": () => moveWith("rotate"),
  "key.duplicate": () => { const before = snapshot(); if (duplicateKeys()) beginOp("move", { undoTo: before }); }, "key.copy": () => { if (!nothingSelected() && !String(getSelection())) copyKeys(); }, "key.paste": pasteKeys,
  "key.mode": modeMenu, "key.ease": () => menu("Easing", list(EASE_OPTS, setEase)), "key.handles": () => menu("Handle type", list(HANDLE_OPTS, setHandles)),
  "key.snap": () => menu("Snap", list([["current", "To the current frame"], ["value", "To the cursor's value"], ["frame", "To the nearest frame"], ["second", "To the nearest second"], ["flat", "Flatten the handles"]], snapKeys)),
  "key.mirror": () => menu("Mirror", list([["frame", "Times, around the current frame"], ["value", "Values, around the cursor's value"], ["zero", "Values, around zero"]], mirrorKeys)),
  "key.smooth": smoothKeys, "key.clean": cleanKeys, "key.simplify": () => menu("Simplify, allowing an error of", list([[0.5, "0.5%"], [1, "1%"], [3, "3%"], [5, "5%"], [10, "10%"]], simplifyKeys)), "key.sample": sampleKeys, "key.jump": jumpToSelected,
  "tool.pivot": () => menu("Pivot for scaling and rotating", PIVOTS.map(([v, n]) => ({ label: n, on: G.pivot === v, do: () => { G.pivot = v; refresh(); } }))), "tool.proportional": () => { G.near = !G.near; refresh(); }, "tool.snap": () => flip("keySnap"),
};
// The channel list, in folders: click picks a curve, double-click selects its keyframes.
function drawChannels() {
  const box = $("chanlist"), all = CHANS.filter(isMoving), rest = CHANS.filter(k => !isMoving(k) && (!CHANNELS[k].mesh || hasMesh()));
  const key = JSON.stringify([all.map(k => [k, !!C()[k], A.hidden.has(k), A.locked.has(k), !!C()[k]?.keys.some(q => q.s)]), A.ch, [...A.closed], rest.length, isAnim()]);
  if (box.dataset.key !== key) {
    box.dataset.key = key;
    const button = (set, keys, name, what, icons, on) => h("button", { type: "button", title: what, "aria-label": `${on ? "Lock" : "Show"} ${name}`, "aria-pressed": on ? keys.every(k => set.has(k)) : !keys.every(k => set.has(k)), onclick: e => { e.stopPropagation(); const every = keys.every(k => set.has(k)); for (const k of keys) every ? set.delete(k) : set.add(k); refresh(); } }, chanIcon(icons[+keys.every(k => set.has(k))]));
    const tools = (keys, name, many) => [button(A.locked, keys, name, many ? "Locks or unlocks everything in this folder" : "Lock: the curve can be seen but not changed", ["open", "locked"], true), button(A.hidden, keys, name, many ? "Shows or hides everything in this folder. It keeps moving." : "Show or hide this curve. It keeps moving.", ["shown", "hidden"], false)];
    const row = k => { const n = CHANNELS[k]; return h("div", { class: "chanrow" + (A.ch === k ? " on" : "") + (A.hidden.has(k) ? " off" : ""), role: "option", "aria-selected": A.ch === k, tabIndex: 0, title: "Click to choose this curve. Double-click selects all its keyframes.", onclick: () => { A.ch = k; refresh(); }, ondblclick: () => { A.ch = k; if (!A.locked.has(k)) pickKeys((q, i, K, x) => x === k); }, onkeydown: e => { if (e.key === "Enter") { A.ch = k; refresh(); } } },
      h("i", { style: { background: n.color } }), h("span", { class: "grow" }, n.label), h("span", { class: "unit", "data-value": k }), C()[k] ? null : h("span", { class: "unit", title: "A formula moves this setting" }, "ƒ"), ...tools([k], nameOf(k))); };
    const folder = ([name, keys]) => {
      const shut = A.closed.has(name), turn = () => { shut ? A.closed.delete(name) : A.closed.add(name); refresh(); };
      return [h("div", { class: "chanrow folder" + (keys.every(k => A.hidden.has(k)) ? " off" : ""), role: "button", tabIndex: 0, "aria-expanded": !shut, title: "Click to open or close this folder. Double-click selects all keyframes in it.", onclick: turn, ondblclick: () => pickKeys((q, i, K, x) => keys.includes(x) && !A.locked.has(x)), onkeydown: e => { if (e.key === "Enter" && e.target === e.currentTarget) turn(); } },
        h("span", { class: "fold" }, shut ? "▸" : "▾"), h("span", { class: "grow" }, name), shut ? h("span", { class: "unit" }, String(keys.length)) : null, ...tools(keys, name, true)), ...(shut ? [] : keys.map(row))];
    };
    const more = h("select", { class: "chanadd", "aria-label": "Make another value move", title: "Gives another value a first curve over all frames, which you can then bend.", onchange: e => { const k = e.target.value; e.target.blur(); if (!k) return; A.closed.delete(folderOf(k)); startCurve(k, round4(valueAt(k)), goal(k)); requestAnimationFrame(() => fitView()); } }, new Option("+ Move another value…", ""), byFolder(rest));
    box.replaceChildren(...inFolders(all).flatMap(folder), ...(all.length ? [] : [h("p", { class: "note" }, "Settings that move are listed here.")]), ...(all.length && isAnim() && rest.length ? [more] : []));
  }
  for (const v of box.querySelectorAll("[data-value]")) v.textContent = tidy(valueAt(v.dataset.value), 2);
}
const CHAN_ICONS = { locked: '<rect x="3.500" y="7" width="9" height="6.500" rx="1" fill="currentColor"/><path d="M5.500 7V5a2.500 2.500 0 0 1 5 0v2"/>', open: '<rect x="3.500" y="7" width="9" height="6.500" rx="1"/><path d="M5.500 7V4.500a2.500 2.500 0 0 1 4.900-.700"/>',
  shown: '<path d="M1.500 8C4 4 12 4 14.500 8 12 12 4 12 1.500 8z"/><circle cx="8" cy="8" r="1.800"/>', hidden: '<path d="M1.500 7c2.500 3.600 10.500 3.600 13 0M4 9.600 3 11.500M8 10.200v2.200M12 9.600l1 1.900"/>' };
const chanIcon = k => { const e = h("span", { class: "ico", "aria-hidden": "true" }); e.innerHTML = `<svg viewBox="0 0 16 16" width="14" height="14" fill="none" stroke="currentColor" stroke-width="1.3" stroke-linejoin="round" stroke-linecap="round">${CHAN_ICONS[k]}</svg>`; return e; };

// Connects the editor's menus, buttons and mouse.
export function initGraph() {
  provide("graph", COMMANDS);
  for (const k of Object.keys(MENUS)) $("gm_" + k.toLowerCase()).onclick = e => menu("", MENUS[k](), e.currentTarget);
  $("g_snap").onclick = COMMANDS["tool.snap"]; $("g_norm").onclick = COMMANDS["view.normalize"]; $("g_near").onclick = COMMANDS["tool.proportional"]; $("g_fit").onclick = () => fitView();
  const g = $("graph"), cv = $("gc");
  const at = e => { const r = cv.getBoundingClientRect(), z = r.width / (cv.offsetWidth || 1) || 1; G.mx = (e.clientX - r.left) / z; G.my = (e.clientY - r.top) / z; G.ctrl = !!G.op?.orig && (e.ctrlKey || e.metaKey); };
  const paint = e => { allKeys((k, i, K, key) => { if (Math.hypot(gX(k.f) - G.mx, vY(key, k.v) - G.my) <= G.circle) { k.s = !e.shiftKey; if (e.shiftKey) k.sl = k.sr = false; } }); refresh(); };
  new ResizeObserver(() => {
    const d = window.devicePixelRatio || 1; G.w = g.clientWidth; G.h = g.clientHeight;
    for (const c of [cv, G.layer]) { c.width = Math.round(G.w * d); c.height = Math.round(G.h * d); }
    if (!S.doc) return;
    if (!G.fitted && G.w) { G.fitted = true; fitView(); } else refreshGraph();
  }).observe(g);
  cv.oncontextmenu = e => e.preventDefault();
  cv.onpointerdown = e => {
    closeMenu(); at(e); g.focus({ preventScroll: true }); G.engaged = true;
    if (G.op?.type === "boxwait" && e.button === 0) { G.op = null; cv.setPointerCapture(e.pointerId); return beginOp("box", { drag: true, add: e.shiftKey, less: e.ctrlKey || e.metaKey }); }
    if (G.op?.type === "circle" && e.button === 0) { cv.setPointerCapture(e.pointerId); G.op.down = true; return paint(e); }
    if (G.op) { endOp(e.button === 0); return; }
    cv.setPointerCapture(e.pointerId);
    if (e.button === 1 || (e.button === 0 && e.altKey)) { e.preventDefault(); return beginOp(e.ctrlKey ? "zoom" : "pan", { v: [G.x0, G.x1, G.y0, G.y1], drag: true }); }
    if (e.button === 2 && e.shiftKey) { G.cursor = gN(G.my); setFrame(gF(G.mx), true); return refresh(); }
    if (e.button === 2 && (e.ctrlKey || e.metaKey)) return addAtMouse();
    if (e.button === 2) return menu("Keyframes", [entry("graph", "key.insert"), entry("graph", "key.duplicate"), entry("graph", "key.delete"), "-", entry("graph", "key.mode"), entry("graph", "key.ease"), entry("graph", "key.handles"), entry("graph", "channel.extend"), "-", entry("graph", "key.snap"), entry("graph", "key.mirror"), "-", ...everything()]);
    if (G.my < G.T || G.mx < G.L) { emit("pause"); beginOp("scrub", { drag: true }); return setFrame(gF(G.mx), true); }
    if (e.ctrlKey || e.metaKey) return addAtMouse();
    G.stack = "";
    let hit = pick(G.mx, G.my), next = null;
    if (!hit) return beginOp("box", { drag: true, add: e.shiftKey });
    if (hit.part === "s" && !e.shiftKey) {
      // Of several in the same place, the selected one is dragged, and a click goes on to the next one.
      const here = stack(G.mx, G.my), i = here.findIndex(h => h.k.s);
      let n = 0; eachSel(() => n++);
      if (here.length > 1) G.stack = `${here.length} keyframes lie here. Click again for the next one.`;
      if (n === 1 && i >= 0 && here.length > 1) { hit = here[i]; next = here[(i + 1) % here.length]; }
    }
    A.ch = hit.key;
    if (hit.part === "curve") { if (!e.shiftKey) selectNone(); return refresh(); }
    const was = hit.k[hit.part];
    if (e.shiftKey) hit.k[hit.part] = !was;
    else if (!was) { selectNone(); hit.k[hit.part] = true; if (hit.part !== "s") hit.k.s = false; }
    refresh();
    if (hit.k[hit.part]) G.press = { x: G.mx, y: G.my, only: was && !e.shiftKey ? next || hit : null };
  };
  cv.onpointermove = e => {
    const px = G.mx, py = G.my;
    at(e);
    if (G.op?.orig) { const s = e.shiftKey ? 0.1 : 1; G.op.vx += (G.mx - px) * s; G.op.vy += (G.my - py) * s; }
    const o = G.op;
    if (G.press && !o && Math.hypot(G.mx - G.press.x, G.my - G.press.y) > 3) { const now = [G.mx, G.my]; [G.mx, G.my] = [G.press.x, G.press.y]; beginOp("move", { drag: true }); [G.mx, G.my] = now; if (G.op) { G.op.vx = G.mx; G.op.vy = G.my; applyOp(); } G.press = null; return; }
    if (!o) return;
    if (o.type === "circle") { if (o.down) paint(e); else drawGraph(); return; }
    if (o.type === "boxwait") return;
    if (o.type === "zoom") {
      const kx = Math.exp((o.sx - G.mx) * 0.006), ky = Math.exp((G.my - o.sy) * 0.006), [a, b, c, d] = o.v, m = (a + b) / 2, n = (c + d) / 2;
      Object.assign(G, { x0: a, x1: b, y0: c, y1: d }); return zoom(kx, ky, m, n);
    }
    if (o.type === "scrub") setFrame(gF(G.mx), true);
    else if (o.type === "pan") {
      const dx = (G.mx - o.sx) * (o.v[1] - o.v[0]) / (G.w - G.L), dy = (G.my - o.sy) * (o.v[3] - o.v[2]) / (G.h - G.T);
      G.x0 = o.v[0] - dx; G.x1 = o.v[1] - dx; G.y0 = o.v[2] + dy; G.y1 = o.v[3] + dy; G.dirty = true; drawGraph();
    } else if (o.type === "box") drawGraph();
    else applyOp();
  };
  cv.onpointerup = e => {
    at(e);
    if (G.press && G.press.only) { const h = G.press.only; selectNone(); A.ch = h.key; h.k[h.part] = true; refresh(); }   // plain click on a selected key keeps just that one
    G.press = null;
    if (G.op?.type === "circle") G.op.down = false;
    if (G.op && G.op.drag) endOp(true);
  };
  cv.onpointercancel = () => { G.press = null; endOp(false); };
  cv.ondblclick = e => { at(e); const h = pick(G.mx, G.my); if (G.my > G.T && G.mx > G.L && (!h || h.part === "curve")) addAtMouse(); };
  g.onpointerleave = () => { if (!G.op) G.engaged = false; };
  cv.addEventListener("wheel", e => {
    if (G.op?.type === "circle") { e.preventDefault(); G.circle = Math.max(6, Math.min(200, G.circle * (e.deltaY > 0 ? 0.9 : 1.11))); return drawGraph(); }
    if (G.op?.orig && G.near) { e.preventDefault(); G.radius = Math.max(1, Math.min(5000, G.radius * (e.deltaY > 0 ? 0.9 : 1.11))); return applyOp(); }
    if (!G.engaged && !e.ctrlKey) return;   // let the page scroll until the graph has been clicked
    e.preventDefault(); at(e);
    const d = e.deltaY || e.deltaX, s = Math.exp(Math.max(-60, Math.min(60, d)) * (e.ctrlKey ? 0.01 : 0.003) * pref("zoomSpeed") / 100);
    zoom(e.shiftKey ? 1 : s, e.altKey ? 1 : s, gF(Math.max(G.mx, G.L)), gN(G.my));
  }, { passive: false });
}
const targets = () => { const s = editable(); return s.length ? s : A.locked.has(A.ch) ? [] : [A.ch]; };
function addAtMouse() {
  if ((isMoving(A.ch) && !C()[A.ch]) || A.locked.has(A.ch)) return;
  remember(); selectNone();
  if (!G.nm[A.ch]) G.nm[A.ch] = [1, 0];
  const f = gF(G.mx), k = putKey(A.ch, snaps() ? Math.round(f) : +f.toFixed(2), round4((gN(G.my) - G.nm[A.ch][1]) / G.nm[A.ch][0]));
  if (k) k.s = true;
  changed();
}

// ---------- keyboard ----------
// Keys while something is going on: moving, circle select and so on.
export function graphModal(e) {
  const k = e.key.toLowerCase(), o = G.op;
  if ($("menu")) return true;
  if (!o || !isAnim()) return false;
  if (o.type === "circle" || o.type === "boxwait") { if (["escape", "enter", "c", "b"].includes(k)) { G.op = null; refresh(); } return true; }
  if (!o.orig) return false;
  if (k === "enter" || k === " ") endOp(true);
  else if (k === "escape") endOp(false);
  else if (k === "x" || k === "y") { o.lock = o.lock === k ? "" : k; applyOp(); }
  else if (/^[\d.]$/.test(k)) { o.num += k; applyOp(); }
  else if (k === "-") { o.num = o.num.startsWith("-") ? o.num.slice(1) : "-" + o.num; applyOp(); }
  else if (k === "backspace") { o.num = o.num.slice(0, -1); applyOp(); }
  else if (k === "o") { G.near = !G.near; applyOp(); }
  else if (["g", "s", "r"].includes(k) && !e.metaKey && !e.ctrlKey) { const t = { g: "move", s: "scale", r: "rotate" }[k]; if (t !== o.type) { const before = o.undoTo || o.before; for (const x of Object.keys(o.orig)) C()[x] = o.orig[x]; const u = o.undoTo; G.op = null; beginOp(t, u ? { undoTo: u } : { before }); } }
  return true;
}

// ---------- active keyframe panel ----------
function activeKey() {
  const c = C()[A.ch];
  return c && !A.hidden.has(A.ch) && !A.locked.has(A.ch) ? c.keys.filter(k => k.s || k.sl || k.sr).pop() : null;
}
// The fields for the keyframe that was selected last.
function refreshKeyPanel() {
  const p = $("keypanel"), k = activeKey();
  if (p.contains(document.activeElement) && document.activeElement.tagName === "INPUT" && G.panelId === (k && k.id)) return;
  G.panelId = k && k.id;
  if (!k) {
    const formula = isMoving(A.ch) && !C()[A.ch];
    p.innerHTML = `<b></b><div class="note">${formula ? "This channel is driven by a formula. Press ⇢◆ beside it to turn it into keyframes." : "Click a keyframe to see and type its exact values."}</div>`;
    p.firstChild.textContent = nameOf(A.ch);
    return;
  }
  const opt = (list, v) => list.map(([x, n]) => `<option value="${x}"${x === v ? " selected" : ""}>${n}</option>`).join("");
  const eased = EASES.includes(k.mode), i = C()[A.ch].keys.indexOf(k), prev = C()[A.ch].keys[i - 1];
  const hl = !prev || prev.mode === "bezier", hr = k.mode === "bezier";
  p.innerHTML = `<b></b><label>Frame</label><input type="number" data-a="f" step="1" value="${tidy(k.f, 3)}"><label>Value</label><input type="number" data-a="v" step="${CHANNELS[A.ch].step}" value="${tidy(k.v)}">
    <label>Interpolation</label><select data-a="mode">${opt(MODES.map(m => [m, modeName(m)]), k.mode)}</select>
    ${eased ? `<label>Easing</label><select data-a="ease">${opt(EASE_OPTS, k.ease)}</select>` : ""}
    ${hl ? `<label>Left handle</label><select data-a="tl">${opt(HANDLE_OPTS, k.tl)}</select><label></label><span style="display:flex;gap:4px"><input type="number" step="any" data-a="l0" value="${tidy(k.l[0], 2)}"><input type="number" step="any" data-a="l1" value="${tidy(k.l[1], 4)}"></span>` : ""}
    ${hr ? `<label>Right handle</label><select data-a="tr">${opt(HANDLE_OPTS, k.tr)}</select><label></label><span style="display:flex;gap:4px"><input type="number" step="any" data-a="r0" value="${tidy(k.r[0], 2)}"><input type="number" step="any" data-a="r1" value="${tidy(k.r[1], 4)}"></span>` : ""}
    <label>Outside</label><select data-a="extend">${opt(EXTEND_OPTS.map(([v, n]) => [v, n.replace(" extrapolation", "")]), C()[A.ch].extend)}</select>`;
  p.firstChild.textContent = nameOf(A.ch);
  let name = "";
  for (const c of p.children) {
    if (c.tagName === "LABEL") name = c.textContent || name;
    if (!name) continue;
    tip(c, HINTS["Keyframe/" + name], name);
    for (const el of c.matches("[data-a]") ? [c] : c.querySelectorAll("[data-a]")) el.setAttribute("aria-label", name + ({ 0: ", frame", 1: ", value" }[el.dataset.a[1]] || ""));
  }
  p.querySelectorAll("[data-a]").forEach(el => { el.onchange = () => editKey(k, el.dataset.a, el.value); });
}
// A value that was typed or chosen in those fields.
function editKey(k, what, val) {
  const n = Number(val);
  if (!["mode", "ease", "tl", "tr", "extend"].includes(what) && (val === "" || !Number.isFinite(n))) return;
  remember();
  if (what === "mode") k.mode = val;
  else if (what === "ease") k.ease = val;
  else if (what === "extend") C()[A.ch].extend = val;
  else if (what === "tl" || what === "tr") { k[what] = val; if (val === "aligned") alignFrom(k, what === "tl" ? "r" : "l"); }
  else if (what === "f") { const d = n - k.f; k.f = n; k.l[0] += d; k.r[0] += d; k.s = true; }
  else if (what === "v") { const d = n - k.v; k.v = n; k.l[1] += d; k.r[1] += d; }
  else {
    const side = what[0], t = "t" + side, ot = side === "l" ? "tr" : "tl";
    if (k[t].startsWith("auto")) { k[t] = "aligned"; if (k[ot].startsWith("auto")) k[ot] = "aligned"; } else if (k[t] === "vector") k[t] = "free";
    k[side][Number(what[1])] = n;
    if (k[ot] === "aligned" && k[t] === "aligned") alignFrom(k, side);
  }
  document.activeElement.blur();
  changed([A.ch]);
}
