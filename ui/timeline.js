// The timeline: the keyframes of the whole project, one row for everything
// that moves, and the range of frames that is played, baked and rendered.
import { KEY_COLOR, S, $, h, on, emit, edit, remember, restore, snapshot, touch, refresh, toast, dropLoose } from "./core.js";
import { A, C, F as fractal, T, CHANS, CHANNELS, nameOf, isAnim, isMoving, hasMesh, meshMoves, frameRange, valueAt, putKey, removeKeys, commitCurve, setFrame, selectNone as noCurveKeys, round4 } from "./channels.js";
import { selected, dropKeys, keyObject, usesOwn } from "./viewport.js";
import { nextKeyId, tidy } from "./curves.js";
import { provide } from "./shortcuts.js";
import { showEditor } from "./layout.js";
import { say, rangeOfKeys } from "./time.js";
import { fitRange } from "./page_config.js";
import { pref } from "./prefs.js";

const ROW = 24, HEAD = 40, BAR = 24;  // heights: a row, the ruler, and where the ruler's range bar starts
const V = { auto: true, x0: 0, x1: 121, top: 0, w: 0, h: 0, row: "all", sel: new Set(), op: null, mx: -1, my: -1, frame: null };
const X = f => 10 + (f - V.x0) / (V.x1 - V.x0) * (V.w - 20), F = x => V.x0 + (x - 10) / (V.w - 20) * (V.x1 - V.x0);
const at = k => k.f ?? k.frame, chosen = k => "f" in k ? !!k.s : V.sel.has(k);

// ---------- what is in it ----------
const things = () => [...S.doc.scene.volumes, ...S.doc.scene.lights].map(o => o.id).concat("camera");
// The rows of the timeline: everything that moves, with its keyframes.
function rows() {
  const out = [];
  if (isAnim()) {
    if (hasMesh() && meshMoves()) out.push({ id: "mesh", kind: "bar", name: "Mesh", color: "#a0b49f", keys: [], says: "moves by itself" });
    for (const k of CHANS) if (isMoving(k)) out.push({ id: "c:" + k, key: k, kind: C()[k] ? "curve" : "bar", name: nameOf(k), color: CHANNELS[k].color, keys: C()[k]?.keys || [], locked: A.locked.has(k), says: "a formula" });
  }
  // Volumes with a file for every frame.
  if (usesOwn() && fractal().baked.animated) out.push({ id: "files", kind: "bar", name: "Volumes", color: "#a0b49f", keys: [], says: "one file per frame" });
  for (const v of S.doc.scene.volumes) if (v.id !== "fractal" && v.path.includes("#")) out.push({ id: "files:" + v.id, kind: "bar", name: v.name, color: "#a0b49f", keys: [], says: "one file per frame" });
  for (const id of things()) {
    const s = selected(id), keys = s?.o.keys || [];
    if (keys.length) out.push({ id: "o:" + id, key: id, kind: "object", name: s.o.name || "Camera", color: s.kind === "light" ? "#ffd36b" : s.kind === "camera" ? "#8fb7ff" : "#7dff5a", keys });
  }
  return out;
}
const free = () => rows().filter(r => !r.locked && r.kind !== "bar");
const timelineReady = () => rows().length > 0;
const each = fn => { for (const r of free()) for (const k of r.keys) fn(k, r); };
const picked = () => { const l = []; each((k, r) => { if (chosen(k)) l.push([k, r]); }); return l; };
function choose(k, yes) { if ("f" in k) { k.s = yes; k.sl = k.sr = false; } else yes ? V.sel.add(k) : V.sel.delete(k); }
const none = () => { noCurveKeys(); V.sel.clear(); };
const pickAll = test => { each((k, r) => choose(k, !!test(k, r))); refresh(); };

// ---------- changing keyframes ----------
// Works on copies, so that a keyframe that is only passed over while dragging isn't lost.
function hold() {
  const list = free().map(r => ({ r, keys: r.keys.map(k => ({ k: structuredClone(k), on: chosen(k) })) })).filter(x => x.keys.some(k => k.on));
  return { list, first: Math.min(...list.flatMap(x => x.keys.filter(k => k.on).map(k => at(k.k)))) };
}
// Puts dragged keyframes `by` frames further, or copies of them.
function place(held, by, copy) {
  if (copy) none(); else V.sel.clear();
  for (const { r, keys } of held.list) {
    const move = k => { const n = structuredClone(k); if ("f" in n) { n.f = +(n.f + by).toFixed(3); n.l[0] += by; n.r[0] += by; n.s = true; if (copy) n.id = nextKeyId(); } else n.frame += by; return n; };
    const moved = keys.filter(k => k.on).map(k => move(k.k)), taken = new Set(moved.map(k => Math.round(at(k) * 1000)));
    // What was on the new place gives way.
    const stay = keys.filter(k => copy || !k.on).map(k => { const n = structuredClone(k.k); if (copy && "f" in n) n.s = false; return n; }).filter(k => !taken.has(Math.round(at(k) * 1000)));
    const all = [...stay, ...moved].sort((a, b) => at(a) - at(b));
    if (r.kind === "curve") { C()[r.key].keys = all; commitCurve(r.key); }
    else { selected(r.key).o.keys = all; for (const k of moved) V.sel.add(k); }
  }
  touch();
}
function nudge(by) { const held = hold(); if (held.list.length) { remember(); place(held, by); } else setFrame(S.frame + by, true); }
function copyHere() {
  const held = hold();
  if (!held.list.length) return toast("Select the keyframes to copy first.");
  const by = S.frame - Math.floor(held.first);
  if (!by) return toast("Go to the frame where the copy should start first.");
  remember(); place(held, by, true);
}
function remove() {
  const list = free().filter(r => r.keys.some(chosen));
  if (!list.length) return toast("Select the keyframes to delete first.");
  remember();
  for (const r of list) if (r.kind === "curve") { removeKeys(r.key, chosen); commitCurve(r.key); } else dropKeys(selected(r.key), chosen);
  V.sel.clear(); touch(true);
}
// A keyframe with the value of right now, in the chosen row or in all.
function insert() {
  const list = free().filter(r => V.row === "all" || r.id === V.row);
  if (!list.length) return toast("Nothing in this row can take a keyframe.");
  remember(); none();
  for (const r of list) {
    if (r.kind === "curve") { const k = putKey(r.key, S.frame, round4(valueAt(r.key))); dropLoose(r.key); if (k) k.s = true; commitCurve(r.key); }
    else { V.sel.add(keyObject(selected(r.key))); }
  }
  touch(true);
}
const limit = key => edit(null, () => { T()[key] = S.frame; if (T().end < T().start) T()[key === "start" ? "end" : "start"] = S.frame; });

// ---------- the view ----------
// Until somebody zooms or moves the view, it shows everything by itself.
function fit(only) {
  const f = []; each(k => { if (!only || chosen(k)) f.push(at(k)); });
  if (!only) f.push(...frameRange());
  if (!f.length) return;
  const a = Math.min(...f), b = Math.max(...f), p = Math.max((b - a) * 0.02, 1);
  V.x0 = a - p; V.x1 = b + p;
}
function fitTimeline(only) { V.auto = !only; fit(only); refresh(); }
function zoom(k, f = Math.min(Math.max(S.frame, V.x0), V.x1)) { const w = (V.x1 - V.x0) * k; if (w < 4 || w > 1e6) return; V.x0 = f + (V.x0 - f) * k; V.x1 = f + (V.x1 - f) * k; V.auto = false; refresh(); }
function scroll(dx, dy) { const d = dx / Math.max(V.w - 20, 1) * (V.x1 - V.x0); if (d) { V.x0 += d; V.x1 += d; V.auto = false; } V.top = Math.max(0, Math.min(V.top + dy, (rows().length + 1) * ROW + HEAD + 6 - V.h)); refresh(); }
// Steps of the ruler in frames that come out as round numbers.
function step(px) {
  const fps = T().fps || 24, need = (V.x1 - V.x0) * px / Math.max(V.w - 20, 1), round = u => { const p = 10 ** Math.floor(Math.log10(need / u)); return [1, 2, 5, 10].map(m => m * p * u).find(s => s >= need * 0.9999); };
  if (T().display === "frames") return Math.max(1, round(1));
  if (T().display === "seconds") return round(fps);
  const r = Math.max(1, Math.round(fps));
  return [1, 2, 5, 10, r, 2 * r, 5 * r, 10 * r, 30 * r, 60 * r, 300 * r, 600 * r, 3600 * r, 36000 * r].find(s => s >= need) || 360000 * r;
}

// ---------- drawing ----------
function diamond(c, x, y, on, color, size = 5.2) {
  c.beginPath(); c.moveTo(x, y - size); c.lineTo(x + size, y); c.lineTo(x, y + size); c.lineTo(x - size, y); c.closePath();
  c.fillStyle = on ? KEY_COLOR : color; c.fill(); c.strokeStyle = "#000"; c.lineWidth = 1; c.stroke();
}
// Draws the ruler, the rows and the current frame.
export function drawTimeline(playing) {
  const list = rows(), ready = list.length > 0;
  $("tl_start").classList.toggle("hidden", ready);
  if (!ready) return drawStart();
  if (V.row !== "all" && !list.some(r => r.id === V.row)) V.row = "all";
  const live = new Set(list.flatMap(r => r.keys)); for (const k of V.sel) if (!live.has(k)) V.sel.delete(k);
  V.top = Math.max(0, Math.min(V.top, (list.length + 1) * ROW + HEAD + 6 - V.h));
  if (V.auto && !V.op) fit();
  // While it plays, the view turns the page.
  if (playing && S.frame !== V.frame && (S.frame > V.x1 || S.frame < V.x0)) { const w = V.x1 - V.x0; V.x0 = S.frame - w * 0.05; V.x1 = V.x0 + w; }
  V.frame = S.frame;
  names(list); status(list);
  const cv = $("tc"), d = devicePixelRatio || 1, { w, h: H } = V, c = cv.getContext("2d"), [a, b] = frameRange();
  if (!w) return;
  c.setTransform(d, 0, 0, d, 0, 0);
  c.fillStyle = "#0d110d"; c.fillRect(0, 0, w, H);
  c.fillStyle = "#141913"; c.fillRect(X(a), HEAD, X(b) - X(a), H);
  const s = step(T().display === "timecode" ? 92 : 58), from = T().display === "frames" ? 0 : a;
  c.fillStyle = "#1f271f"; for (let i = Math.ceil((V.x0 - from) / s); from + i * s <= V.x1; i++) c.fillRect(Math.round(X(from + i * s)), HEAD, 1, H);
  c.save(); c.beginPath(); c.rect(0, HEAD, w, H - HEAD); c.clip();
  const all = new Map(); each(k => { const f = tidy(at(k), 3); all.set(f, all.get(f) || chosen(k)); });
  [{ id: "all", keys: [] }, ...list].forEach((r, i) => {
    const y = HEAD + i * ROW - V.top, m = y + ROW / 2;
    if (y > H || y + ROW < HEAD) return;
    if (r.id === V.row) { c.fillStyle = "rgba(125,255,90,.08)"; c.fillRect(0, y, w, ROW); }
    c.fillStyle = "#1a211a"; c.fillRect(0, y + ROW - 1, w, 1);
    if (r.id === "all") { for (const [f, on] of all) diamond(c, X(+f), m, on, "#93a692", 5.6); return; }
    c.globalAlpha = r.locked ? 0.5 : 1;
    if (r.kind === "bar") {
      c.fillStyle = r.color; c.globalAlpha = 0.28; c.fillRect(X(a), m - 5, Math.max(2, X(b) - X(a)), 10); c.globalAlpha = 1;
      c.fillStyle = "#dfe5df"; c.font = "11px Ubuntu, sans-serif"; c.textAlign = "left"; c.textBaseline = "middle"; c.fillText(r.says, Math.max(8, X(a) + 8), m + 0.5);
    } else {
      const K = r.keys; c.fillStyle = r.color;
      if (K.length > 1) c.fillRect(X(at(K[0])), m - 1, X(at(K[K.length - 1])) - X(at(K[0])), 2);
      for (const k of K) if (!chosen(k)) diamond(c, X(at(k)), m, false, "#eaeeea");
      for (const k of K) if (chosen(k)) diamond(c, X(at(k)), m, true);
    }
    c.globalAlpha = 1;
  });
  if (V.op?.type === "box") { const o = V.op; c.strokeStyle = "#fff"; c.setLineDash([4, 3]); c.strokeRect(Math.min(o.sx, V.mx), Math.min(o.sy, V.my), Math.abs(V.mx - o.sx), Math.abs(V.my - o.sy)); c.setLineDash([]); }
  c.restore();
  // The ruler, and below its numbers the range with an end on each side.
  c.fillStyle = "#101410"; c.fillRect(0, 0, w, HEAD);
  c.font = "11px 'Ubuntu Mono', monospace"; c.textAlign = "center"; c.textBaseline = "middle"; c.fillStyle = "#a2b4a2";
  for (let i = Math.ceil((V.x0 - from) / s); from + i * s <= V.x1; i++) { const f = from + i * s, x = X(f); const t = say(f), m = c.measureText(t).width / 2 + 3; if (x > m && x < w - m) c.fillText(t, x, 12); }
  const css = getComputedStyle(document.documentElement), accent = css.getPropertyValue("--accent"), bright = css.getPropertyValue("--bright");
  c.fillStyle = "#1f271f"; c.fillRect(0, BAR + 2, w, HEAD - BAR - 6);
  c.fillStyle = accent; c.globalAlpha = 0.5; c.fillRect(X(a), BAR + 2, Math.max(1, X(b) - X(a)), HEAD - BAR - 6); c.globalAlpha = 1;
  c.fillStyle = bright; for (const [f, side] of [[a, -1], [b, 1]]) { c.beginPath(); c.roundRect(X(f) - (side < 0 ? 6 : 0), BAR, 6, HEAD - BAR - 2, 0); c.fill(); }
  const x = X(S.frame);
  c.fillStyle = "#32cd32"; c.fillRect(x - 1, BAR - 4, 2, H);
  const t = say(S.frame); c.font = "12px 'Ubuntu Mono', monospace"; const tw = Math.max(26, c.measureText(t).width + 12), tx = Math.max(0, Math.min(x - tw / 2, w - tw));
  if (x > -tw && x < w + tw) { c.beginPath(); c.rect(tx, 3, tw, 18); c.fill(); c.fillStyle = "#fff"; c.fillText(t, tx + tw / 2, 12.5); }
}
// The list of names on the left.
function names(list) {
  const box = $("tl_list"), key = JSON.stringify([list.map(r => [r.id, r.name, r.locked, r.kind]), V.row]);
  box.style.transform = `translateY(${-V.top}px)`;
  if (box.dataset.key === key) return;
  box.dataset.key = key;
  const one = r => h("div", { class: "chanrow" + (V.row === r.id ? " on" : ""), role: "option", "aria-selected": V.row === r.id, tabIndex: 0, title: r.id === "all" ? "The keyframes of all rows together. Moving one here moves everything on that frame." : r.kind === "bar" ? "This moves without keyframes, so there is nothing to drag." : r.kind === "curve" ? "Click to choose this row. Double-click opens its curve in the graph editor." : "Click to choose this row. Double-click selects all its keyframes.",
    onclick: () => activate(r), ondblclick: () => { if (r.kind === "object") pickAll((k, x) => x.id === r.id); else if (r.key) { A.ch = r.key; showEditor("graph"); } }, onkeydown: e => { if (e.key === "Enter" || e.key === " ") { e.preventDefault(); e.stopPropagation(); activate(r); } } },
  h("i", { style: { background: r.color || "transparent" } }), h("span", { class: "grow" }, r.name), r.locked ? h("span", { class: "unit", title: "Locked in the graph editor" }, "locked") : null);
  box.replaceChildren(...[{ id: "all", name: "All keyframes" }, ...list].map(one));
}
function activate(r) {
  V.row = r.id;
  if (r.kind === "curve" || (r.kind === "bar" && r.key)) A.ch = r.key;
  if (r.kind === "object" && S.selection !== r.key) { S.selection = r.key; emit("select"); }
  refresh();
}
function status(list) {
  const p = picked(), f = p.map(([k]) => at(k)), n = list.reduce((s, r) => s + r.keys.length, 0), here = !V.op && V.my >= HEAD ? stacks(V.mx, V.my) : [], i = Math.max(0, current(here)), over = here[i]?.[0];
  $("tl_info").textContent = V.op?.says || (over ? `${over[1].name}, ${T().display === "frames" ? "frame " : ""}${say(at(over[0]))}${"v" in over[0] ? `: ${tidy(over[0].v, 3)}${CHANNELS[over[1].key].unit || ""}` : ""}${here.length > 1 ? ` (${i + 1} of ${here.length} here, click for the next)` : ""}` : p.length ? `${p.length} of ${n} selected, ${T().display === "frames" ? "frame " : ""}${say(Math.min(...f))}${Math.max(...f) > Math.min(...f) ? "–" + say(Math.max(...f)) : ""}` : `${n} keyframe${n === 1 ? "" : "s"}`);
  $("tl_copy").disabled = $("tl_delete").disabled = !p.length; $("tl_range").classList.toggle("hidden", !(r => r && (r[0] !== T().start || r[1] !== T().end))(rangeOfKeys()));
}
let start = "";
function drawStart() {
  const s = selected(), key = [S.project, s?.o.name, S.selection].join();
  if (start === key) return;
  start = key;
  $("tl_start").replaceChildren(h("b", {}, "Nothing moves yet"), h("p", { class: "note" }, "Everything that moves gets a row here, with a diamond for each keyframe: a value at one frame. Between two of them it changes by itself."),
    h("div", { class: "line" }, h("button", { type: "button", class: "primary", title: "Opens the graph editor, where you choose a setting and its first and last value", onclick: () => { emit("page", "fractal"); showEditor("graph", "fractal"); } }, "Make the fractal move"),
      s && h("button", { type: "button", title: "Remembers where it is at this frame. Go to another frame and move it to get a second keyframe.", onclick: () => { edit(null, () => { s.o.keys.push({ frame: S.frame, transform: structuredClone(s.o.transform), value: (s.value && s.o[s.value]) || 0 }); if (T().end <= T().start) T().end = T().start + 119; }, true); toast("Now go to another frame and move it: that makes the next keyframe."); } }, `Keyframe “${s.o.name || "Camera"}” here`)));
}

// ---------- mouse ----------
// The keyframes under the mouse, nearest first, as a list of what one click selects:
// in the row for all, those of a frame together, and after them each one by itself.
function stacks(x, y) {
  const list = rows(), i = Math.floor((y - HEAD + V.top) / ROW), r = i === 0 ? null : list[i - 1], near = [];
  for (const q of i === 0 ? free() : r && !r.locked && r.kind !== "bar" ? [r] : []) for (const k of q.keys) { const d = Math.abs(X(at(k)) - x); if (d < 7) near.push([d, k, q]); }
  near.sort((p, q) => p[0] - q[0]);
  const frames = new Map();
  for (const [, k, q] of near) { const f = tidy(at(k), 3); frames.set(f, [...(frames.get(f) || []), [k, q]]); }
  return [...frames.values()].flatMap(g => g.length > 1 ? [g, ...g.map(one => [one])] : [g]);
}
// Which of them is what is selected now, and nothing else. -1: none.
const current = list => { const n = picked().length; return list.findIndex(g => g.length === n && g.every(([k]) => chosen(k))); };
function hit(x, y) { const l = stacks(x, y); return l[Math.max(0, current(l))] || []; }
const edge = (x, y) => { if (y < BAR - 2 || y > HEAD) return ""; const [a, b] = frameRange(), p = Math.abs(X(a) - 3 - x), q = Math.abs(X(b) + 3 - x); return Math.min(p, q) > 8 ? "" : p < q ? "start" : "end"; };
// Ends a drag. ok: keep the result.
function finish(ok) {
  const o = V.op; V.op = null;
  if (!o) return;
  if (!ok && o.before) return restore(o.before);
  if (o.type === "box" && ok) {
    const [x0, x1] = [o.sx, V.mx].sort((p, q) => p - q), [y0, y1] = [o.sy, V.my].sort((p, q) => p - q), list = rows();
    if (!o.add) none();
    if (x1 - x0 > 3 || y1 - y0 > 3) each((k, r) => { const m = HEAD + (list.findIndex(q => q.id === r.id) + 1.5) * ROW - V.top, x = X(at(k)); if (x >= x0 && x <= x1 && (m >= y0 && m <= y1 || y0 < HEAD + ROW - V.top)) choose(k, true); });
  }
  refresh();
}
export function timelineModal(e) {
  if (!V.op || e.key !== "Escape") return false;
  finish(false); return true;
}
// Connects the timeline's mouse, wheel and buttons.
export function initTimeline() {
  const box = $("tlbox"), cv = $("tc"), pos = e => { const r = cv.getBoundingClientRect(), z = r.width / (cv.offsetWidth || 1) || 1; V.mx = (e.clientX - r.left) / z; V.my = (e.clientY - r.top) / z; };
  new ResizeObserver(() => { const d = devicePixelRatio || 1; V.w = box.clientWidth; V.h = box.clientHeight; cv.width = Math.round(V.w * d); cv.height = Math.round(V.h * d); if (S.doc && V.w) refresh(); }).observe(box);
  cv.oncontextmenu = e => e.preventDefault();
  cv.onpointerdown = e => {
    pos(e); box.focus({ preventScroll: true }); emit("pause");
    if (V.op) return;
    if (e.button === 1 || (e.button === 0 && e.altKey)) { e.preventDefault(); cv.setPointerCapture(e.pointerId); V.op = { type: "pan", x: V.mx, y: V.my }; return; }
    if (e.button) return;
    cv.setPointerCapture(e.pointerId);
    const side = edge(V.mx, V.my);
    if (side) { V.op = { type: "range", side, before: snapshot() }; remember(); return; }
    if (V.my < HEAD) { V.op = { type: "scrub" }; return setFrame(F(V.mx), true); }
    const list = rows(), i = Math.floor((V.my - HEAD + V.top) / ROW), row = i === 0 ? { id: "all" } : list[i - 1], here = stacks(V.mx, V.my), now = current(here), on = here[Math.max(0, now)] || [];
    if (row && row.id !== V.row) activate(row);
    if (!on.length) { V.op = { type: "box", sx: V.mx, sy: V.my, add: e.shiftKey }; return; }
    const had = on.every(([k]) => chosen(k));
    if (e.shiftKey) { for (const [k] of on) choose(k, !had); refresh(); if (had) return; }
    else if (!had) { none(); for (const [k] of on) choose(k, true); refresh(); }
    // Clicked again without dragging: the next one that lies in the same place.
    V.op = { type: "press", sx: V.mx, only: had && !e.shiftKey ? (now < 0 ? on : here[(now + 1) % here.length]).map(([k]) => k) : null };
  };
  cv.onpointermove = e => {
    const px = V.mx, py = V.my; pos(e);
    const o = V.op;
    if (!o) { cv.style.cursor = edge(V.mx, V.my) ? "ew-resize" : V.my < HEAD ? "col-resize" : hit(V.mx, V.my).length ? "pointer" : ""; if (timelineReady()) status(rows()); return; }
    if (o.type === "pan") return scroll(px - V.mx, py - V.my);
    if (o.type === "scrub") return setFrame(F(V.mx), true);
    if (o.type === "box") return refresh();
    if (o.type === "range") { const f = Math.round(F(V.mx)), v = o.side === "start" ? Math.min(f, T().end) : Math.max(f, T().start); if (v !== T()[o.side]) { T()[o.side] = v; o.says = `${o.side === "start" ? "First" : "Last"} frame: ${v}`; touch(); } return; }
    if (o.type === "press" && Math.abs(V.mx - o.sx) > 3) Object.assign(o, { type: "move", before: snapshot(), held: hold(), by: 0 }), remember();
    if (o.type === "move") { const by = Math.round((V.mx - o.sx) / Math.max(V.w - 20, 1) * (V.x1 - V.x0)); if (by !== o.by) { o.by = by; o.says = `${by > 0 ? "+" : ""}${by} frame${Math.abs(by) === 1 ? "" : "s"}`; place(o.held, by); } }
  };
  cv.onpointerup = e => { pos(e); if (V.op?.type === "press" && V.op.only) { const k = V.op.only; none(); for (const x of k) choose(x, true); } finish(true); };
  cv.onpointercancel = () => finish(false);
  cv.onpointerleave = () => { if (!V.op) { V.mx = V.my = -1; if (S.doc && timelineReady()) status(rows()); } };
  cv.ondblclick = e => { pos(e); const on = hit(V.mx, V.my); if (V.my >= HEAD) setFrame(on.length ? at(on[0][0]) : F(V.mx), true); };
  $("tldock").addEventListener("wheel", e => {
    if (!timelineReady()) return;
    e.preventDefault(); if (e.target === cv) pos(e);
    if (e.ctrlKey || e.metaKey) zoom(Math.exp(Math.max(-60, Math.min(60, e.deltaY)) * 0.01 * pref("zoomSpeed") / 100), V.mx > 0 ? F(V.mx) : undefined);
    else scroll(e.shiftKey ? e.deltaY || e.deltaX : e.deltaX, e.shiftKey ? 0 : e.deltaY);
  }, { passive: false });
  const commands = {
    "view.all": () => fitTimeline(), "view.selected": () => fitTimeline(true), "view.in": () => zoom(0.7), "view.out": () => zoom(1 / 0.7),
    "select.all": () => pickAll(() => true), "select.none": () => { none(); refresh(); }, "select.column": () => { const f = new Set(picked().map(([k]) => tidy(at(k), 3))); if (!f.size) f.add(tidy(S.frame, 3)); pickAll(k => f.has(tidy(at(k), 3))); },
    "select.before": () => pickAll(k => at(k) <= S.frame), "select.after": () => pickAll(k => at(k) >= S.frame),
    "key.insert": insert, "key.copy": copyHere, "key.delete": remove, "key.earlier": () => nudge(-1), "key.later": () => nudge(1),
    "range.start": () => limit("start"), "range.end": () => limit("end"), "range.fit": fitRange,
  };
  provide("timeline", commands);
  for (const [id, c] of [["tl_insert", "key.insert"], ["tl_copy", "key.copy"], ["tl_delete", "key.delete"], ["tl_range", "range.fit"], ["tl_out", "view.out"], ["tl_in", "view.in"], ["tl_fit", "view.all"]]) $(id).onclick = commands[c];
  on("loaded", () => { V.sel.clear(); V.row = "all"; V.top = 0; start = ""; V.auto = true; });
}
