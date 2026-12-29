// Weight painting: a brush paints numbers from 0 to 1 on the fractal's surface, as in Blender's
// weight paint mode. The in-house effects can start where they are painted (see effects.js).
import { S, $, h, on, emit, edit, refresh, clamp, num, toast, dialog, complain } from "./core.js";
import { F, get, put, isAnim, shapeMoves, meshMoves } from "./channels.js";
import { Panel, number, select, check, text, note, buttons, custom } from "./controls.js";
import { EFFECTS, prefix, effectTitle } from "./effect_values.js";
import { effects } from "./effects.js";
import { weightGroups, findGroup, boxFor, emptyGroup, valuesOf, layerText, valueIn } from "./weights.js";
import { surfaceOf, hitOn, placeOf } from "./solid.js";
import { View, Hooks, project, orbit, pan, fractalVolume, overlay } from "./viewport.js";
import { provide } from "./shortcuts.js";
import { add, sub, mul, dot, apply } from "./scene_math.js";

const TOOLS = [["draw", "Draw", "Sets the weight under the brush.", "M3 17c3 1 5-.5 5-3M8 12l7-9 2 2-8 8z"], ["blur", "Blur", "Softens the change from one weight to another.", "M10 3c4 5 5 7 5 9a5 5 0 0 1-10 0c0-2 1-4 5-9z"],
  ["average", "Average", "Pulls everything under the brush to its average.", "M3 7h14M3 13h14"], ["smear", "Smear", "Drags the weights along with the brush.", "M3 13c4 0 4-6 8-6h6M14 4l3 3-3 3"],
  ["gradient", "Gradient", "Drag a line: from the brush's weight at its start to zero at its end.", "M4 16 16 4M3 17l2-2M15 5l2-2"], ["sample", "Sample", "Click to take the weight from the surface.", "M4 16l1-4 7-7 3 3-7 7zM11 4l5 5"]];
const BLENDS = [["mix", "Mix"], ["add", "Add"], ["subtract", "Subtract"], ["lighten", "Lighten"], ["darken", "Darken"], ["multiply", "Multiply"], ["screen", "Screen"]];
const FALLOFFS = [["smooth", "Smooth"], ["sphere", "Sphere"], ["root", "Root"], ["sharp", "Sharp"], ["linear", "Linear"], ["constant", "Constant"]];
// The brush. It belongs to the app, not to the project.
export const Brush = { tool: "draw", weight: 1, radius: 45, strength: 1, blend: "mix", falloff: "smooth", accumulate: false, front: true, through: false, mirror: [false, false, false], penSize: false, penStrength: true, radial: false, bare: false, lines: false };
// what: the setting of the effect that asked for weights. w: the values of the cells. skin: the cells beside the surface.
const P = { name: "", what: "", w: null, box: null, of: null, mesh: null, skin: null, stroke: null, modal: null, mouse: null };

export const painting = () => !!S.paint;
export const activeGroup = () => findGroup(P.name) || (P.name ? null : weightGroups()[0]) || null;
const surface = () => { const v = fractalVolume(); return v ? surfaceOf(v).mesh : null; };

// ---------- the weights and the surface ----------
// Reads the active group for the surface that is shown, and gives every point of it its weight.
export function prepareWeights() {
  const m = surface(), g = activeGroup();
  if (!m || !m.c.length || P.stroke) return !!P.w;
  if (P.mesh === m && P.of === g && g?.layers === P.layers) return true;
  const lo = [Infinity, Infinity, Infinity], hi = [-Infinity, -Infinity, -Infinity];
  for (let i = 0; i < m.p.length; i += 3) for (let k = 0; k < 3; k++) { const x = m.p[i + k]; if (x < lo[k]) lo[k] = x; if (x > hi[k]) hi[k] = x; }
  let box = boxFor(lo, hi), w = null;
  if (g) {
    const own = { lo: g.lo, cell: g.cell, n: g.n }, old = valuesOf(g), end = own.lo.map((x, k) => x + (own.n[k] - 1) * own.cell);
    if (lo.every((x, k) => x >= own.lo[k] && hi[k] <= end[k])) { box = own; w = old; }
    else {
      // The fractal has grown out of the box: the same weights in a larger one.
      box = boxFor(lo.map((x, k) => Math.min(x, own.lo[k])), hi.map((x, k) => Math.max(x, end[k])));
      w = new Float32Array(box.n[0] * box.n[1] * box.n[2]);
      for (let x = 0, i = 0; x < box.n[0]; x++) for (let y = 0; y < box.n[1]; y++) for (let z = 0; z < box.n[2]; z++) w[i++] = valueIn(old, own, box.lo[0] + x * box.cell, box.lo[1] + y * box.cell, box.lo[2] + z * box.cell);
    }
  }
  Object.assign(P, { mesh: m, of: g, layers: g?.layers, box, w: w || new Float32Array(box.n[0] * box.n[1] * box.n[2]), lo, hi });
  // The mirror is the middle of the formula, or that of a mesh which isn't around it.
  const size = Math.max(...hi.map((x, k) => x - lo[k]));
  P.middle = lo.map((x, k) => { const mid = (x + hi[k]) / 2; return Math.abs(mid) < size * 0.06 ? 0 : mid; });
  findSkin(); paintPoints();
  return true;
}
// The cells beside the surface, with where they are and which way the surface looks there.
function findSkin() {
  const { p, n: normal } = P.mesh, { lo, cell, n } = P.box, [nx, ny, nz] = n, row = new Int32Array(nx * ny * nz).fill(-1), list = [], out = [];
  for (let i = 0; i < p.length; i += 3) {
    const a = Math.floor((p[i] - lo[0]) / cell), b = Math.floor((p[i + 1] - lo[1]) / cell), c = Math.floor((p[i + 2] - lo[2]) / cell);
    for (let x = Math.max(0, a - 1); x <= Math.min(nx - 1, a + 2); x++) for (let y = Math.max(0, b - 1); y <= Math.min(ny - 1, b + 2); y++) for (let z = Math.max(0, c - 1); z <= Math.min(nz - 1, c + 2); z++) {
      const at = (x * ny + y) * nz + z;
      if (row[at] < 0) { row[at] = list.length; list.push(at); out.push(0, 0, 0); }
      const r = row[at] * 3;
      out[r] += normal[i]; out[r + 1] += normal[i + 1]; out[r + 2] += normal[i + 2];
    }
  }
  const at = Int32Array.from(list), dir = Float32Array.from(out), pos = new Float32Array(dir.length);
  for (let i = 0; i < at.length; i++) {
    const c = at[i], l = Math.hypot(dir[3 * i], dir[3 * i + 1], dir[3 * i + 2]) || 1;
    pos[3 * i] = lo[0] + Math.floor(c / (ny * nz)) * cell; pos[3 * i + 1] = lo[1] + Math.floor(c / nz) % ny * cell; pos[3 * i + 2] = lo[2] + c % nz * cell;
    for (let k = 0; k < 3; k++) dir[3 * i + k] /= l;
  }
  P.skin = { at, dir, pos, row, side: [1, -1, nz, -nz, ny * nz, -ny * nz] };
}
// Colors the points of the surface.
function paintPoints() {
  const m = P.mesh, { p } = m;
  m.w ||= new Float32Array(p.length / 3);
  for (let i = 0, k = 0; i < p.length; i += 3) m.w[k++] = valueIn(P.w, P.box, p[i], p[i + 1], p[i + 2]);
  m.fresh = true;
}

// ---------- keeping what was painted ----------
const freeName = base => { let n = base, i = 2; while (findGroup(n)) n = `${base} ${i++}`; return n; };
// The effect that asked for weights takes these, once there are any.
const connect = () => { if (P.what && !get(P.what)) put(P.what, P.name); };
const usualName = () => { const m = /^([a-z]+)(\d*)_/.exec(P.what); return freeName(m && EFFECTS[m[1]] ? effectTitle(m[1], +(m[2] || 1)) : P.what === "relief_weights" ? "Relief" : "Weights"); };
// Puts the values into the project, as one step to undo.
function store() {
  const { box, w } = P;
  edit(null, () => {
    F().weights ||= [];
    let g = activeGroup();
    if (!g) { g = emptyGroup(P.name || usualName(), box); F().weights.push(g); P.name = g.name; }
    Object.assign(g, { lo: [...box.lo], cell: box.cell, n: [...box.n], layers: Array.from({ length: box.n[0] }, (_, x) => layerText(w, box.n, x)) });
    P.of = g; P.layers = g.layers; P.name = g.name;
    connect();
  }, true);
}
// Runs over the surface: fn(value, x, y, z, normal, number) gives the new value.
function everywhere(fn) {
  if (!prepareWeights()) return toast("The surface isn't ready yet.");
  const { at, pos, dir } = P.skin, next = new Float32Array(at.length);
  for (let i = 0; i < at.length; i++) next[i] = clamp(fn(P.w[at[i]], pos[3 * i], pos[3 * i + 1], pos[3 * i + 2], [dir[3 * i], dir[3 * i + 1], dir[3 * i + 2]], i), 0, 1);
  for (let i = 0; i < at.length; i++) P.w[at[i]] = next[i];
  paintPoints(); store(); overlay();
}
const around = i => { const { at, row, side } = P.skin; let sum = P.w[at[i]], n = 1; for (const s of side) { const j = at[i] + s; if (row[j] >= 0) { sum += P.w[j]; n++; } } return sum / n; };

// ---------- the brush ----------
const curve = t => t >= 1 ? 0 : { smooth: 1 - t * t * (3 - 2 * t), sphere: Math.sqrt(1 - t * t), root: Math.sqrt(1 - t), sharp: (1 - t) * (1 - t), linear: 1 - t, constant: 1 }[Brush.falloff];
const blend = (was, x, a, how) => clamp({ mix: was + (x - was) * a, add: was + x * a, subtract: was - x * a, lighten: Math.max(was, was + (x - was) * a), darken: Math.min(was, was + (x - was) * a), multiply: was * (1 - a + x * a), screen: 1 - (1 - was) * (1 - x * a) }[how], 0, 1);
// What Ctrl makes of the brush: the opposite.
const target = s => s.invert ? Brush.blend === "add" ? [Brush.weight, "subtract"] : Brush.blend === "subtract" ? [Brush.weight, "add"] : Brush.blend === "lighten" ? [1 - Brush.weight, "darken"] : Brush.blend === "darken" ? [1 - Brush.weight, "lighten"] : [1 - Brush.weight, Brush.blend] : [Brush.weight, Brush.blend];
// The mirrored places of a point: every combination of the axes that are on.
const mirrors = () => [0, 1, 2, 3, 4, 5, 6, 7].filter(b => [0, 1, 2].every(k => !(b >> k & 1) || Brush.mirror[k]));
const flip = (p, b, mid = P.middle) => p.map((x, k) => b >> k & 1 ? 2 * mid[k] - x : x), turn = (d, b) => d.map((x, k) => b >> k & 1 ? -x : x);
// The two sides of a fractal are rarely the same, so a mirrored place moves to the nearest part of the surface that can be seen from there.
function onSkin(c, eye) {
  const { at, pos, dir } = P.skin;
  let best = Infinity, n = -1;
  for (let i = 0; i < at.length; i++) {
    const x = pos[3 * i] - c[0], y = pos[3 * i + 1] - c[1], z = pos[3 * i + 2] - c[2], d = x * x + y * y + z * z;
    if (d < best && (!Brush.front || (eye[0] - pos[3 * i]) * dir[3 * i] + (eye[1] - pos[3 * i + 1]) * dir[3 * i + 1] + (eye[2] - pos[3 * i + 2]) * dir[3 * i + 2] >= 0)) best = d, n = i;
  }
  return n < 0 ? c : [pos[3 * n], pos[3 * n + 1], pos[3 * n + 2]];
}
// One touch of the brush at a point of the surface. from: where it was before, for smearing.
function dab(s, hit, from, force) {
  const { at, pos, dir } = P.skin, w = P.w, strength = Brush.strength * force.strength;
  for (const b of mirrors()) {
    const there = flip(hit.p, b), eye = flip(hit.eye, b), c = b && !Brush.through ? onSkin(there, eye) : there, ray = turn(hit.ray, b), old = from && flip(from, b), r = hit.radius * force.size, r2 = r * r, reach = [];
    for (let i = 0; i < at.length; i++) {
      const x = pos[3 * i] - c[0], y = pos[3 * i + 1] - c[1], z = pos[3 * i + 2] - c[2];
      let d2 = x * x + y * y + z * z;
      if (Brush.through) {
        // A cone from the eye: what lies behind counts too.
        const ex = pos[3 * i] - eye[0], ey = pos[3 * i + 1] - eye[1], ez = pos[3 * i + 2] - eye[2], t = ex * ray[0] + ey * ray[1] + ez * ray[2], k = hit.far / Math.max(t, 1e-9);
        d2 = Math.max(0, ex * ex + ey * ey + ez * ez - t * t) * k * k;
      }
      if (d2 >= r2) continue;
      if (Brush.front && (eye[0] - pos[3 * i]) * dir[3 * i] + (eye[1] - pos[3 * i + 1]) * dir[3 * i + 1] + (eye[2] - pos[3 * i + 2]) * dir[3 * i + 2] < 0) continue;
      reach.push(i, curve(Math.sqrt(d2 / r2)));
    }
    if (!reach.length) continue;
    const next = new Float32Array(reach.length / 2);
    let mean = 0;
    if (s.tool === "average") { for (let k = 0; k < reach.length; k += 2) mean += w[at[reach[k]]]; mean /= next.length; }
    const move = old && sub(there, old), [x, how] = target(s);
    for (let k = 0; k < reach.length; k += 2) {
      const i = reach[k], a = reach[k + 1] * strength, was = w[at[i]];
      if (s.tool === "blur") next[k / 2] = was + (around(i) - was) * a;
      else if (s.tool === "average") next[k / 2] = was + (mean - was) * a * 0.35;
      else if (s.tool === "smear") next[k / 2] = move ? was + (valueIn(w, P.box, pos[3 * i] - move[0], pos[3 * i + 1] - move[1], pos[3 * i + 2] - move[2]) - was) * a : was;
      else if (Brush.accumulate) next[k / 2] = blend(was, x, a * 0.3, how);
      else { const m = Math.max(s.done.get(i) || 0, a); s.done.set(i, m); if (!s.was.has(i)) s.was.set(i, was); next[k / 2] = blend(s.was.get(i), x, m, how); }
    }
    for (let k = 0; k < next.length; k++) w[at[reach[2 * k]]] = clamp(next[k], 0, 1);
  }
  s.changed = true;
}
// Where the mouse meets the surface, with the brush's radius there.
function meet(mouse) {
  const v = fractalVolume(), m = surface(), q = project(), t = m && hitOn(v, m, q, mouse);
  if (!t) return null;
  const line = sub(t.p, t.eye), far = Math.hypot(...line);
  return { ...t, ray: mul(line, 1 / far), far, radius: Brush.radius * q.unit(t.scene) / t.scale };
}
const press = e => { const p = e.pointerType === "pen" ? clamp(e.pressure * 1.4, 0.02, 1) : 1; return { size: Brush.penSize ? Math.max(p, 0.15) : 1, strength: Brush.penStrength ? p : 1 }; };
let queue = [], drawing = 0;
// The touches between two places of the mouse, close enough together to look like one line.
function draw() {
  drawing = 0;
  const s = P.stroke, list = queue;
  queue = [];
  if (!s || !list.length) return;
  for (const { mouse, force } of list) {
    const hit = meet(mouse);
    if (hit && s.at) {
      const way = sub(hit.p, s.at), l = Math.hypot(...way), gap = hit.radius * force.size * (s.tool === "smear" ? 0.12 : 0.22);
      if (l < gap) continue;
      const n = l < hit.radius * 5 ? Math.min(40, Math.floor(l / gap)) : 1, from = s.at;
      let old = from;
      for (let i = 1; i <= n; i++) { const p = n === 1 ? hit.p : add(from, mul(way, i / n)); dab(s, { ...hit, p }, old, force); old = p; }
      s.at = old;
    } else if (hit) { dab(s, hit, null, force); s.at = hit.p; } else s.at = null;
  }
  paintPoints(); overlay();
}
const later = (mouse, e) => { for (const x of e.getCoalescedEvents?.() || []) if (x !== e) queue.push({ mouse: [mouse[0] + x.clientX - e.clientX, mouse[1] + x.clientY - e.clientY], force: press(x) }); queue.push({ mouse, force: press(e) }); drawing ||= requestAnimationFrame(draw); };
// A line on the screen: the weight runs out from its start to its end.
function gradient(s) {
  const [ax, ay] = s.from, dx = s.to[0] - ax, dy = s.to[1] - ay, l = dx * dx + dy * dy;
  if (l < 16) return;
  const q = project(), place = placeOf(fractalVolume()), { at, pos, dir } = P.skin, eye = meet(s.from)?.eye, [x, how] = target(s);
  P.w.set(s.before);
  for (let i = 0; i < at.length; i++) {
    const p = [pos[3 * i], pos[3 * i + 1], pos[3 * i + 2]], c = q.point(add(apply(place.m, p), place.t));
    if (!c || (Brush.front && eye && dot(sub(eye, p), [dir[3 * i], dir[3 * i + 1], dir[3 * i + 2]]) < 0)) continue;
    const t = Brush.radial ? Math.hypot(c[0] - ax, c[1] - ay) / Math.sqrt(l) : ((c[0] - ax) * dx + (c[1] - ay) * dy) / l;
    P.w[at[i]] = blend(P.w[at[i]], x, (t <= 0 ? 1 : curve(t)) * Brush.strength, how);
  }
  s.changed = true;
  paintPoints(); overlay();
}
const weightAt = hit => valueIn(P.w, P.box, ...hit.p);
function sample(mouse) {
  const hit = meet(mouse);
  if (hit) { Brush.weight = +weightAt(hit).toFixed(3); refresh(); }
}
function finish(keep = true) {
  const s = P.stroke;
  if (queue.length) draw();
  P.stroke = null; queue = [];
  if (!s) return;
  if (keep && s.changed) store(); else if (s.changed) { P.w.set(s.before); paintPoints(); overlay(); }
}
// The mouse in the view while painting. True: it isn't meant for the view itself.
let drag = null;
Hooks.down = (e, mouse) => {
  if (!painting()) return false;
  if (P.modal) { endModal(e.button === 0); return true; }
  const ready = prepareWeights(), hit = ready && e.button === 0 && !e.altKey ? meet(mouse) : null;
  if (!hit && !(ready && e.button === 0 && !e.altKey && Brush.tool === "gradient")) { drag = { x: e.clientX, y: e.clientY, pan: e.button === 1 ? e.shiftKey : e.button === 2 || e.shiftKey }; return true; }
  if (Brush.tool === "sample") { P.stroke = { tool: "sample" }; sample(mouse); return true; }
  P.stroke = { tool: Brush.tool === "draw" && e.shiftKey ? "blur" : Brush.tool, invert: e.ctrlKey || e.metaKey, done: new Map(), was: new Map(), before: P.w.slice(), at: null, from: mouse, to: mouse };
  if (Brush.tool !== "gradient") later(mouse, e);
  return true;
};
Hooks.move = (e, mouse) => {
  if (!painting()) return false;
  P.mouse = mouse;
  if (P.modal) moveModal(mouse);
  else if (drag) { (drag.pan ? pan : orbit)(e.clientX - drag.x, e.clientY - drag.y); drag.x = e.clientX; drag.y = e.clientY; }
  else if (P.stroke?.tool === "sample") sample(mouse);
  else if (P.stroke?.tool === "gradient") { P.stroke.to = mouse; gradient(P.stroke); }
  else if (P.stroke) later(mouse, e);
  overlay();
  return true;
};
Hooks.up = () => { if (!painting()) return false; drag = null; finish(); overlay(); return true; };
Hooks.out = () => { if (painting() && !P.stroke && !P.modal) { P.mouse = null; overlay(); } };
Hooks.cancel = () => { drag = null; if (painting()) finish(false); };
// F, Shift+F and Ctrl+F: the mouse changes the size, strength or weight of the brush, as in Blender.
const MODAL = { radius: ["Size", 1, x => Math.round(clamp(x, 2, 500))], strength: ["Strength", 200, x => +clamp(x, 0, 1).toFixed(3)], weight: ["Weight", 200, x => +clamp(x, 0, 1).toFixed(3)] };
function startModal(what) { if (!P.mouse) return; P.modal = { what, from: P.mouse[0], was: Brush[what], typed: "" }; overlay(); }
function moveModal(mouse) { const m = P.modal; if (!m.typed) { Brush[m.what] = MODAL[m.what][2](m.was + (mouse[0] - m.from) / MODAL[m.what][1]); refresh(); } }
function endModal(keep) { if (!keep) Brush[P.modal.what] = P.modal.was; P.modal = null; refresh(); overlay(); }
export function paintModal(e) {
  if (!painting()) return false;
  if (P.stroke && e.key === "Escape") { finish(false); return true; }
  if (!P.modal) return false;
  const m = P.modal;
  if (e.key === "Escape") endModal(false); else if (e.key === "Enter") endModal(true);
  else if (/^[\d.]$/.test(e.key) || e.key === "Backspace") { m.typed = e.key === "Backspace" ? m.typed.slice(0, -1) : m.typed + e.key; if (Number.isFinite(+m.typed) && m.typed) Brush[m.what] = MODAL[m.what][2](+m.typed); refresh(); overlay(); }
  return true;
}
// The colors of the weights, from blue over green to red.
export const hue = w => { const t = (1 - clamp(w, 0, 1)) * 4; return [2 - t, t < 2 ? t : 4 - t, t - 2].map(x => Math.round(255 * clamp(x, 0, 1))); };
Hooks.brush = () => ({ bare: Brush.bare, lines: painting() && Brush.lines });
// The circle of the brush, the line of a gradient, and what the colors mean.
Hooks.draw = (g, q, W, H) => {
  if (View.show !== "weights" && !painting()) return;
  if (painting() && !prepareWeights()) return;
  const text = (t, x, y, c = "#dfe9df") => { g.font = "12px Ubuntu, sans-serif"; g.lineWidth = 3; g.strokeStyle = "rgba(0,0,0,.75)"; g.strokeText(t, x, y); g.fillStyle = c; g.fillText(t, x, y); g.beginPath(); };
  if (View.show === "weights") {
    const x = W - 34, y = H / 2 - 70, b = g.createLinearGradient(0, y, 0, y + 140);
    for (let i = 0; i <= 8; i++) b.addColorStop(i / 8, `rgb(${hue(1 - i / 8).join()})`);
    g.fillStyle = b; g.fillRect(x, y, 10, 140); g.strokeStyle = "rgba(255,255,255,.4)"; g.lineWidth = 1; g.strokeRect(x - 0.5, y - 0.5, 11, 141); g.beginPath();
    g.textAlign = "right"; text("1", x - 5, y + 9); text("0", x - 5, y + 140); g.textAlign = "left";
  }
  if (!painting()) return;
  const s = P.stroke, m = P.modal, at = m ? [m.from, P.mouse?.[1] ?? H / 2] : P.mouse;
  if (s?.tool === "gradient") {
    g.lineWidth = 1.5; g.strokeStyle = "#fff"; g.moveTo(...s.from); g.lineTo(...s.to); g.stroke(); g.beginPath();
    for (const [p, w] of [[s.from, Brush.weight], [s.to, 0]]) { g.fillStyle = `rgb(${hue(w).join()})`; g.arc(...p, 5, 0, 7); g.fill(); g.stroke(); g.beginPath(); }
  }
  if (!at || drag) return;
  if (!["gradient", "sample"].includes(Brush.tool) || m) {
    g.strokeStyle = "rgba(0,0,0,.6)"; g.lineWidth = 3; g.arc(...at, Brush.radius, 0, 7); g.stroke(); g.beginPath();
    g.strokeStyle = "#fff"; g.lineWidth = 1.3; g.arc(...at, Brush.radius, 0, 7); g.stroke(); g.beginPath();
    g.strokeStyle = "rgba(255,255,255,.45)"; g.arc(...at, Brush.radius * Brush.strength, 0, 7); g.stroke(); g.beginPath();
  }
  if (m) return text(`${MODAL[m.what][0]}  ${num(Brush[m.what], 3)}     click keeps it, Esc cancels`, 60, H - 14);
  const hit = !s && meet(at);
  text(hit ? `Weight ${num(weightAt(hit), 2)}` : s ? "" : "Drag beside the fractal to turn it", 60, H - 14);
};

// ---------- the mode ----------
let before = null;
// what: the setting of the effect that wants weights, such as "drip_weights".
export function startPainting(what = "") {
  const v = fractalVolume();
  if (!v) return toast("There is no fractal in the scene to paint on.");
  if (!v.visible) edit(null, () => { v.visible = true; });
  if (!painting()) before = { show: View.show, camera: View.camera };
  P.what = what; P.name = (what ? get(what) : activeGroup()?.name) || ""; P.of = undefined; P.mouse = null;
  if (what && !P.name) P.name = usualName();  // a group of its own, made by the first stroke
  if (P.name && !findGroup(P.name) && !what) P.name = "";
  S.paint = true; S.config = false; View.show = "weights"; View.camera = false;
  emit("show-volume"); refresh(true); emit("paint-tools");
}
export function stopPainting() {
  if (!painting()) return;
  finish(); if (P.modal) endModal(true);
  S.paint = false; P.what = "";
  if (before) { View.show = before.show; View.camera = before.camera; }
  refresh(true); emit("paint-tools");
}
on("paint", x => { try { startPainting(x?.effect); } catch (e) { complain(e); } });
on("loaded", () => { S.paint = false; P.name = P.what = ""; P.of = P.mesh = null; P.stroke = P.modal = null; });
on("restored", () => { P.stroke = null; queue = []; P.of = undefined; });
on("surface", () => { if (painting() || View.show === "weights") prepareWeights(); overlay(); refresh(); });
on("change", () => { if (painting() || View.show === "weights") prepareWeights(); for (const b of $("paint_tools").children) b.setAttribute("aria-pressed", b.dataset.tool === Brush.tool); $("paint_tools").classList.toggle("hidden", !painting()); });
const useTool = t => { Brush.tool = t; refresh(); overlay(); };
export function initPaint() {
  $("paint_tools").replaceChildren(...TOOLS.map(([id, label, says, d]) => { const b = h("button", { type: "button", "data-tool": id, "aria-label": label, title: `${label}: ${says}`, onclick: () => useTool(id) }); b.innerHTML = `<svg viewBox="0 0 20 20" aria-hidden="true"><path d="${d}"/></svg>`; return b; }));
}

// ---------- groups ----------
const change = fn => edit(null, () => { fn(F().weights ||= []); }, true);
const usersOf = name => [...Object.keys(EFFECTS).flatMap(k => effects(k).map(n => prefix(k, n) + "_weights")), "relief_weights"].filter(k => get(k) === name);
function choose(name) {
  P.name = name; P.of = undefined;
  if (P.what && !get(P.what) && name && findGroup(name)) edit(null, () => put(P.what, name), true); else refresh(true);
}
const newGroup = () => { P.name = freeName("Weights"); change(l => l.push(emptyGroup(P.name, P.box || boxFor([-1.2, -1.2, -1.2], [1.2, 1.2, 1.2])))); };
const copyGroup = () => { const g = activeGroup(); P.name = freeName(g.name); change(l => l.push({ ...structuredClone(g), name: P.name })); };
async function removeGroup() {
  const g = activeGroup(), used = usersOf(g.name);
  if (used.length && !(await dialog("Remove these weights?", h("p", {}, `“${g.name}” is used by ${used.length} effect${used.length === 1 ? "" : "s"}, which will come from everywhere again.`), [["Cancel", false], ["Remove", true, "primary"]]))) return;
  P.name = "";
  change(l => { l.splice(l.indexOf(g), 1); for (const k of used) put(k, ""); });
}
function rename(to) {
  const g = activeGroup();
  if (!to || !g || to === g.name) return refresh();
  if (findGroup(to)) return toast(`There are weights called “${to}” already.`, "bad");
  const used = usersOf(g.name);
  P.name = to;
  change(() => { g.name = to; for (const k of used) put(k, to); });
}

// ---------- the panels ----------
const hash = (x, y, z) => { let n = Math.imul(x, 374761393) ^ Math.imul(y, 668265263) ^ Math.imul(z, 1274126177); n = Math.imul(n ^ n >>> 13, 1103515245); return ((n ^ n >>> 16) >>> 0) / 4294967296; };
function noise(x, y, z) {
  const i = Math.floor(x), j = Math.floor(y), k = Math.floor(z), f = t => t * t * (3 - 2 * t), u = f(x - i), v = f(y - j), t = f(z - k), m = (a, b, c) => a + (b - a) * c, q = (a, b) => m(hash(i, j + a, k + b), hash(i + 1, j + a, k + b), u);
  return m(m(q(0, 0), q(1, 0), v), m(q(0, 1), q(1, 1), v), t);
}
const Fill = { by: "height", grain: 0.25, from: 0, to: 1, gain: 1, lift: 0, axis: 0 };
const PATTERNS = { height: ["Height", (x, y, z) => (z - P.lo[2]) / (P.hi[2] - P.lo[2])], up: ["Faces up", (x, y, z, d) => Math.max(0, d[2])], down: ["Faces down", (x, y, z, d) => Math.max(0, -d[2])],
  outside: ["Distance from the middle", (x, y, z) => Math.hypot(x - P.middle[0], y - P.middle[1], z - P.middle[2]) / Math.max(...P.hi.map((h, k) => Math.max(h - P.middle[k], P.middle[k] - P.lo[k])))],
  noise: ["Random patches", (x, y, z) => { const s = 1 / (Fill.grain * Math.max(...P.hi.map((h, k) => h - P.lo[k]))); return clamp((noise(x * s + 50, y * s + 50, z * s + 50) - 0.5) * 2.6 + 0.5, 0, 1); }] };
const B = (key, more = {}) => ({ names: "brush." + key, get: () => Brush[key], set: v => { Brush[key] = v; refresh(); overlay(); }, ...more });
const local = (o, key) => ({ get: () => o[key], set: v => { o[key] = v; refresh(); } });
const users = () => Object.keys(EFFECTS).flatMap(kind => effects(kind).map(n => ({ kind, n, key: prefix(kind, n) + "_weights" })));
export function paintPanels() {
  const ramp = h("div", { class: "weightramp" }, [0, 0.25, 0.5, 0.75, 1].map(x => h("button", { type: "button", title: `Paint with weight ${x}`, style: { background: `rgb(${hue(x).join()})` }, onclick: () => { Brush.weight = x; refresh(); } }, String(x))));
  const mirror = h("div", { class: "row" }, h("span", { class: "gate" }), h("label", {}, "Mirror across"), h("div", { class: "checks" }, ["X", "Y", "Z"].map((a, k) => { const b = h("input", { type: "checkbox", value: k, "aria-label": "Mirror across " + a }); b.onchange = () => { Brush.mirror[k] = b.checked; refresh(); }; return h("label", {}, b, a); })));
  const draws = () => Brush.tool === "draw" || Brush.tool === "gradient", brush = () => Brush.tool !== "sample";
  const has = () => !!activeGroup();
  return [
    new Panel("Weights", [
      buttons([{ label: "Done", how: "primary", do: stopPainting }]),
      note("Red is 1, blue is 0. Effects that use these weights start most often where it is red, and never where it is blue."),
      select({ label: "Paint on", options: () => [...(P.name && !findGroup(P.name) ? [[P.name, P.name + " (new)"]] : weightGroups().length ? [] : [["", "New weights"]]), ...weightGroups().map(g => [g.name, g.name])], get: () => activeGroup()?.name || P.name, set: choose }),
      text({ label: "Name", when: has, get: () => activeGroup()?.name || "", set: rename }),
      buttons([{ label: "New", do: newGroup }, { label: "Copy", off: () => !has(), do: copyGroup }, { label: "Remove", off: () => !has(), do: removeGroup }]),
      note("The fractal changes over time. The weights stay where they are painted while it moves through them, so they fit best on a still fractal.", { how: "warn", when: () => isAnim() && (shapeMoves() || meshMoves()) }),
    ]),
    new Panel("Brush", [
      select({ label: "Paint tool", options: TOOLS.map(([id, label]) => [id, label]), ...B("tool") }),
      number({ label: "Weight", min: 0, max: 1, step: 0.01, hardMin: 0, hardMax: 1, when: draws, ...B("weight") }), custom(ramp, () => {}, { when: draws }),
      number({ label: "Brush size", unit: "px", min: 2, max: 250, step: 1, whole: true, hardMin: 2, hardMax: 500, when: () => brush() && Brush.tool !== "gradient", ...B("radius") }),
      number({ label: "Strength", min: 0, max: 1, step: 0.01, hardMin: 0, hardMax: 1, when: brush, ...B("strength") }),
      select({ label: "Blend", options: BLENDS, when: draws, ...B("blend") }), select({ label: "Falloff", options: FALLOFFS, when: brush, ...B("falloff") }),
      check({ label: "Round gradient", when: () => Brush.tool === "gradient", ...B("radial") }),
      check({ label: "Builds up while painting", when: () => Brush.tool === "draw", ...B("accumulate") }),
      check({ label: "Only what faces you", when: brush, ...B("front") }), check({ label: "Paint through the fractal", when: () => brush() && Brush.tool !== "gradient", ...B("through") }),
      custom(mirror, () => mirror.querySelectorAll("input").forEach((b, k) => { b.checked = Brush.mirror[k]; }), { label: "Mirror across" }),
      check({ label: "Pen pressure changes the strength", adv: true, ...B("penStrength") }), check({ label: "Pen pressure changes the size", adv: true, ...B("penSize") }),
      note("Drag on the fractal to paint. Hold Ctrl for the opposite and Shift to blur. Drag beside the fractal, or with the right button, to move the view."),
    ]),
    new Panel("Whole fractal", [
      buttons([{ label: "Fill", do: fillAll }, { label: "Clear", do: clearAll }, { label: "Invert", do: invertAll }, { label: "Smooth", do: smoothAll }], { pairs: true }),
      select({ label: "Fill by", options: Object.entries(PATTERNS).map(([k, [t]]) => [k, t]), ...local(Fill, "by") }),
      number({ label: "Patch size", min: 0.03, max: 1, step: 0.01, hardMin: 0.01, when: () => Fill.by === "noise", ...local(Fill, "grain") }),
      number({ label: "Weight at the low end", min: 0, max: 1, step: 0.01, hardMax: 1, ...local(Fill, "from") }), number({ label: "Weight at the high end", min: 0, max: 1, step: 0.01, hardMax: 1, ...local(Fill, "to") }),
      buttons([{ label: "Fill by this", do: fillBy }]),
      number({ label: "Multiply by", min: 0, max: 3, step: 0.05, hardMin: -10, hardMax: 100, adv: true, ...local(Fill, "gain") }), number({ label: "Then add", min: -1, max: 1, step: 0.01, adv: true, ...local(Fill, "lift") }),
      buttons([{ label: "Change the levels", do: () => everywhere(v => v * Fill.gain + Fill.lift) }, { label: "Use the full range", do: fullRange }], { adv: true }),
      select({ label: "Copy one half across", options: [[0, "X"], [1, "Y"], [2, "Z"]], adv: true, get: () => Fill.axis, set: v => { Fill.axis = +v; refresh(); } }),
      buttons([{ label: "Low to high side", do: () => copyHalf(1) }, { label: "High to low side", do: () => copyHalf(-1) }], { adv: true }),
    ]),
    new Panel("Used by", [
      ...users().map(({ kind, n, key }) => check({ label: effectTitle(kind, n), hint: "Lets this effect start where these weights are painted.", get: () => has() && get(key) === activeGroup().name, set: v => { if (!has()) { P.what = key; store(); } else edit(null, () => put(key, v ? activeGroup().name : ""), true); } })),
      note("A ticked effect that is switched off does nothing yet. Switch it on under In-House Effects on the Bake page.", { when: () => has() && users().some(u => get(u.key) === activeGroup().name && !get(prefix(u.kind, u.n))) }),
    ]),
    new Panel("Weight colors", [
      select({ label: "Show", options: [["weights", "The weights"], ["image", "The picture, with effects"]], get: () => View.show === "image" ? "image" : "weights", set: v => { View.show = v; refresh(); } }),
      check({ label: "Show zero as black", ...B("bare") }), check({ label: "Show the mesh lines", ...B("lines") }),
    ], { open: false }),
  ];
}
function fillBy() {
  if (!prepareWeights()) return toast("The surface isn't ready yet.");
  const { at, pos, dir } = P.skin, f = PATTERNS[Fill.by][1], v = Float32Array.from(at, (_, i) => f(pos[3 * i], pos[3 * i + 1], pos[3 * i + 2], [dir[3 * i], dir[3 * i + 1], dir[3 * i + 2]]));
  let a = 0, b = 1;
  if (Fill.by === "outside") { a = Infinity; b = -Infinity; for (const x of v) { a = Math.min(a, x); b = Math.max(b, x); } }  // from the deepest dent to the furthest tip
  everywhere((_, x, y, z, d, i) => Fill.from + (Fill.to - Fill.from) * clamp((v[i] - a) / (b - a || 1), 0, 1));
}
const fillAll = () => everywhere(v => blend(v, Brush.weight, 1, "mix")), clearAll = () => everywhere(() => 0), invertAll = () => everywhere(v => 1 - v);
const smoothAll = () => everywhere((v, x, y, z, d, i) => around(i));
function fullRange() {
  if (!prepareWeights()) return;
  const { at } = P.skin; let a = 1, b = 0;
  for (const c of at) { a = Math.min(a, P.w[c]); b = Math.max(b, P.w[c]); }
  if (b - a > 1e-3) everywhere(v => (v - a) / (b - a)); else toast("Every weight is the same, so there is no range to stretch.");
}
const copyHalf = side => { if (!prepareWeights()) return; const k = Fill.axis, was = P.w.slice(); everywhere((v, x, y, z) => { const p = [x, y, z]; return (p[k] - P.middle[k]) * side > 0 ? valueIn(was, P.box, ...flip(p, 1 << k)) : v; }); };
const size = f => () => { Brush.radius = Math.round(clamp(Brush.radius * f, 2, 500)); refresh(); overlay(); };
provide("paint", {
  ...Object.fromEntries(TOOLS.map(([id]) => ["tool." + id, () => useTool(id)])), size: () => startModal("radius"), strength: () => startModal("strength"), weight: () => startModal("weight"),
  smaller: size(1 / 1.15), larger: size(1.15), fill: fillAll, clear: clearAll, invert: invertAll, smooth: smoothAll, done: stopPainting,
});
provide("app", { "view.paint": () => painting() ? stopPainting() : startPainting() });
