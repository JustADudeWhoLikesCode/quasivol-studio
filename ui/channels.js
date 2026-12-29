// The fractal's settings, and those of them that can move: numbers, formulas
// or keyframe curves, all stored as the text that the bake engine reads.
import { S, remember, snapshot, touch, refresh, on, emit, edit, loose, setLoose, dropLoose } from "./core.js";
import { pref } from "./prefs.js";
import { EFFECTS, MOST, prefix, isEffect, effectOf, effectTitle } from "./effect_values.js";
import { compile, curveFrom, curveText, calcHandles, bakeCurve, newKey, nextKeyId, tidy, retime, MODES } from "./curves.js";

export const F = () => S.doc.fractal;
export const C = () => F().curves;
export const T = () => S.doc.scene.timeline;
export const SPEC = {};  // name -> what the program says about it
export function initSpecs(list) { 
  for (const p of list) SPEC[p.name] = p;
  // The settings of further effects are like those of the first.
  for (const p of list) { const e = effectOf(p.name); if (e) for (let n = 2; n <= MOST; n++) { const name = prefix(e.kind, n) + p.name.slice(e.kind.length); SPEC[name] = { ...p, name }; } }
}

// colour of the curve, slider range and step
export const CHANNELS = {
  power: { label: "Power", color: "#ff4d6d", min: 1, max: 16, step: 0.01, hint: "The exponent. 8 is the classic Mandelbulb. Whole numbers from 2 to 16 are fastest; anything from 1 to 32 works." },
  iterations: { label: "Detail (iterations)", color: "#ecd9dd", min: 1, max: 40, step: 1, hint: "How often the formula repeats. More gives finer detail. Fractions blend smoothly." },
  bailout: { label: "Escape distance", color: "#a8909a", min: 1.1, max: 8, step: 0.01, adv: true, hint: "Points that get farther out than this don't belong to the shape. Fractal programs call it bailout. 2 is usual." },
  theta_phase: { label: "Fold", unit: "°", color: "#5fd0c5", min: -360, max: 360, step: 1, adv: true, hint: "Folds the shape from pole to pole: an angle added to theta, the angle from the pole, at every step." },
  phi_phase: { label: "Twist", unit: "°", color: "#ffa24d", min: -360, max: 360, step: 1, hint: "Twists the shape around its upright axis: an angle added to phi, the angle around the axis, at every step." },
  julia_mix: { label: "Mandelbulb to Julia", color: "#e879c6", min: 0, max: 1, step: 0.01, adv: true, hint: "0 is the Mandelbulb, 1 the Julia set, and between them a mixture." },
  julia_x: { label: "Julia X", color: "#ff7f66", min: -1.5, max: 1.5, step: 0.01, hint: "The first of the three numbers that shape a Julia set. Small changes can make a very different shape." },
  julia_y: { label: "Julia Y", color: "#7ccf5a", min: -1.5, max: 1.5, step: 0.01, hint: "The second of the three numbers that shape a Julia set." },
  julia_z: { label: "Julia Z", color: "#6d8bff", min: -1.5, max: 1.5, step: 0.01, hint: "The third of the three numbers that shape a Julia set." },
  rotation_x: { label: "Rotation X", unit: "°", color: "#ff9b9b", min: -360, max: 360, step: 1, hint: "Turns the fractal around the X axis inside the volume. X comes first, then Y, then Z, as in Blender." },
  rotation_y: { label: "Rotation Y", unit: "°", color: "#a9e283", min: -360, max: 360, step: 1, hint: "Turns the fractal around the Y axis inside the volume." },
  rotation_z: { label: "Rotation Z", unit: "°", color: "#9db2ff", min: -360, max: 360, step: 1, hint: "Turns the fractal around the Z axis, the one that points up, inside the volume." },
  edge: { label: "Edge softness", unit: "voxels", color: "#d7b98e", min: 0, max: 4, step: 0.1, hint: "How far the density fades out beyond the surface. 0 is a hard edge." },
  density_scale: { label: "Density scale", color: "#b6a1ff", min: 0, max: 4, step: 0.01, adv: true, hint: "Multiplies the stored density. 1 means the inside of the fractal has the density 1." },
  trap_radius: { label: "Pattern sphere size", color: "#9fb35f", min: 0, max: 2, step: 0.01, adv: true, hint: "The size of the sphere that the color pattern is measured from." },
  glow_radius: { label: "Halo size", color: "#f0d264", min: 0.005, max: 0.5, step: 0.005, hint: "How far the halo reaches out from the surface, in fractal units." },
  freedom: { label: "Height", color: "#ff6f91", min: 0, max: 1, step: 0.01, mesh: true, hint: "How far the relief may move the mesh's surface. 0 changes nothing, small values engrave it, 1 reshapes it strongly." },
  box_scale: { label: "Scale of the Mandelbox", color: "#ff8fc7", min: -3, max: 4, step: 0.01, mesh: true, hint: "2 is the classic Mandelbox, more opens gaps between its parts. -1.5 is the most massive one. Between -1.1 and 1.2 there is none." },
  box_iterations: { label: "Detail of the boxes", color: "#ecd9dd", min: 0, max: 20, step: 0.1, mesh: true, hint: "How often the formula repeats. 0 is the plain mesh, and every step cuts finer parts out of it." },
  box_depth: { label: "How deep it goes", unit: "%", color: "#5fd0c5", min: 0, max: 100, step: 1, mesh: true, hint: "100 goes through to the middle. Less leaves a solid core, so the mesh keeps more of itself." },
  box_fold: { label: "Folding", color: "#7fd6ff", min: 0.5, max: 1.5, step: 0.005, mesh: true, adv: true, hint: "Where the formula folds space. 1 is the usual one; small changes move the walls inside." },
  box_inner: { label: "Inner sphere", color: "#f2e2a0", min: 0.05, max: 1, step: 0.005, mesh: true, adv: true, hint: "Inside this radius everything is magnified the same. Smaller values make the round parts finer." },
  box_outer: { label: "Outer sphere", color: "#ffbf80", min: 0.3, max: 2, step: 0.005, mesh: true, adv: true, hint: "Inside this radius space is turned inside out. It makes the round shapes between the straight ones." },
  box_turn: { label: "Turn in each step", unit: "°", color: "#9db2ff", min: -180, max: 180, step: 0.5, mesh: true, adv: true, hint: "Turns every step around the upright axis. Small angles twist the boxes, 0 is the true Mandelbox." },
  relief_number: { label: "How many", color: "#7fd6ff", min: 1, max: 300, step: 1, mesh: true, hint: "How many fractals lie side by side on the mesh. The more there are, the smaller each is, so that they still fit." },
  relief_size: { label: "Size of each", color: "#a5e07a", min: 0.2, max: 2.5, step: 0.01, mesh: true, hint: "1 lets them touch. Less leaves the mesh bare between them, more lays them over each other." },
  relief_vary: { label: "Different sizes", color: "#8fb8b0", min: 0, max: 0.95, step: 0.01, mesh: true, adv: true, hint: "How much their sizes differ. 0 makes all of them the same size." },
  relief_power: { label: "Power of the relief", color: "#f2e2a0", min: 2, max: 12, step: 1, mesh: true, hint: "The exponent of the flat fractal. It decides how many arms or bulbs it has." },
  relief_julia_x: { label: "Form X", color: "#ff7f66", min: -1.5, max: 1.5, step: 0.001, mesh: true, hint: "The first of the two numbers that shape this fractal. Small changes can make a very different one." },
  relief_julia_y: { label: "Form Y", color: "#7ccf5a", min: -1.5, max: 1.5, step: 0.001, mesh: true, hint: "The second of the two numbers that shape this fractal." },
  relief_width: { label: "Width of the lines", color: "#c9a0ff", min: 0.005, max: 0.4, step: 0.005, mesh: true, hint: "How wide the slopes beside the fractal's lines are. Low values are fine and sharp, high ones soft and round." },
  relief_steps: { label: "Terraces", color: "#d7b98e", min: 2, max: 20, step: 1, mesh: true, hint: "How many steps lead up to the top." },
  relief_iterations: { label: "Detail of the relief", color: "#ecd9dd", min: 10, max: 500, step: 1, mesh: true, adv: true, hint: "How often the flat fractal's formula repeats. More gives finer lines, which need a higher resolution." },
  relief_zoom: { label: "Zoom into the fractal", color: "#ffbf80", min: 0.2, max: 50, step: 0.1, mesh: true, adv: true, hint: "Shows a smaller part of the flat fractal, so its details get larger." },
  relief_x: { label: "Move along X", color: "#ff9b9b", min: -2, max: 2, step: 0.001, mesh: true, adv: true, hint: "Which part of the flat fractal is used: to the left or right." },
  relief_y: { label: "Move along Y", color: "#a9e283", min: -2, max: 2, step: 0.001, mesh: true, adv: true, hint: "Which part of the flat fractal is used: down or up." },
  relief_turn: { label: "Turn the fractal", unit: "°", color: "#9db2ff", min: -360, max: 360, step: 1, mesh: true, adv: true, hint: "Turns the flat fractal on the surface. The mesh stays as it is." },
  relief_tiles: { label: "Times across", color: "#7fd6ff", min: 1, max: 12, step: 0.1, mesh: true, hint: "How many times the fractal fits across the mesh. More makes it finer and smaller." },
  relief_seam: { label: "Fade at UV cuts", unit: "%", color: "#b6a1ff", min: 0, max: 10, step: 0.1, mesh: true, adv: true, hint: "The relief fades out this near to a cut in the UV map, so that no step shows. In percent of the mesh's size." },
  hole_levels: { label: "Levels of holes", color: "#e879c6", min: 0, max: 7, step: 0.1, mesh: true, hint: "How often each triangle is divided into smaller ones. More levels need a higher resolution to be seen." },
  hole_size: { label: "Size of the holes", color: "#ffa24d", min: 0, max: 1, step: 0.01, mesh: true, adv: true, hint: "1 is the true Sierpinski triangle, in which only points hold the corners together. Less leaves wider bars." },
  hole_depth: { label: "Depth of the holes", unit: "%", color: "#5fd0c5", min: 0.5, max: 25, step: 0.5, mesh: true, hint: "In percent of the mesh's size. In a hollow mesh this is how thick its wall is." },
  mesh_limit: { label: "Exact height", unit: "%", color: "#9fb35f", min: 0, max: 50, step: 0.5, mesh: true, adv: true, hint: "The height of the relief in percent of the mesh's size. 0 lets Height decide." },
};
// What the grids of a file hold. Their names in the file stay as other programs know them.
export const GRIDS = { density: "density", trap: "color pattern (trap)", iteration: "steps (iteration)", glow: "halo (glow)" };
// What the engine accepts, which can be more than the slider shows.
// It is filled in further by the inputs of a formula file.
const LIMITS = { power: [1, 32], iterations: [1, 500], bailout: [1.05, 1000], edge: [0, 64], density_scale: [0, Infinity], glow_radius: [0.0001, Infinity], freedom: [0, 1], mesh_limit: [0, 50],
  relief_number: [0, 2000], relief_size: [0.05, 10], relief_vary: [0, 0.95], relief_power: [0, 32], relief_julia_x: [-10, 10], relief_julia_y: [-10, 10], relief_width: [0.002, 5], relief_steps: [1, 100], relief_iterations: [1, 5000], relief_zoom: [0.01, 1e9], relief_x: [-100, 100], relief_y: [-100, 100], relief_seam: [0, 50], relief_tiles: [0.1, 100],
  box_scale: [-5, 5], box_iterations: [0, 60], box_depth: [0, 100], box_fold: [0.2, 3], box_inner: [0.01, 3], box_outer: [0.01, 3],
  hole_levels: [0, 10], hole_size: [0, 1], hole_depth: [0.1, 50] };
const limitsOf = key => LIMITS[key] || [-Infinity, Infinity];
export const within = (key, v) => Math.min(limitsOf(key)[1], Math.max(limitsOf(key)[0], v));
export const limitText = key => { const [a, b] = limitsOf(key), n = CHANNELS[key].label; return b === Infinity ? `${n} can't be less than ${a}.` : `${n} goes from ${a} to ${b}.`; };
// The first frame at which a formula or curve leaves those limits, or null.
export function leavesLimits(key) {
  if (!LIMITS[key]) return null;
  const c = compile(chanText(key)), [a, b] = isAnim() ? frameRange() : [S.frame, S.frame], out = v => Number.isFinite(v) && (v < LIMITS[key][0] - 1e-9 || v > LIMITS[key][1] + 1e-9);
  if (c.error) return null;
  if (c.constant) return out(c.fn(ctxAt(a))) ? { frame: a, value: c.fn(ctxAt(a)) } : null;
  const step = Math.max(1, Math.floor((b - a) / 2000));
  for (let f = a; f <= b; f += step) { const v = c.fn(ctxAt(f)); if (out(v)) return { frame: f, value: v }; }
  return null;
}
// The values that can move now: those of the fractal, the inputs of its formula file, and those of the effects that are switched on.
export const CHANS = Object.keys(CHANNELS);
for (const [kind, e] of Object.entries(EFFECTS)) for (let n = 1; n <= MOST; n++) for (const [key, v] of Object.entries(e.values)) {
  const k = `${prefix(kind, n)}_${key}`, { limits, ...c } = v;
  CHANNELS[k] = { ...c, full: `${effectTitle(kind, n)}: ${v.label}` };
  LIMITS[k] = limits;
}
// What a value is called where its panel isn't seen.
export const nameOf = key => CHANNELS[key].full || CHANNELS[key].label;
// The folder a value lies in, in lists of them.
const FOLDERS = [[/^(power|iterations|bailout|.*_phase)$/, "Shape"], [/^julia_/, "Julia set"], [/^rotation_/, "Rotation"], [/^(edge|density_scale|trap_radius|glow_radius)$/, "Volume"], [/^(freedom|mesh_limit|relief_)/, "Relief"], [/^box_/, "Mandelbox"], [/^hole_/, "Holes"], [/^in_/, "Inputs of the file"]];
export function folderOf(key) { const e = effectOf(key); return e ? effectTitle(e.kind, e.n) : FOLDERS.find(([r]) => r.test(key))?.[1] || "Other"; }
// [[folder, its values]], in the order of the panels.
export function inFolders(keys) { const m = new Map(); for (const k of keys) { const f = folderOf(k); m.has(f) ? m.get(f).push(k) : m.set(f, [k]); } return [...m]; }

// ---------- the inputs of a formula file ----------
// Each becomes a setting called in_NAME, with keyframes and formulas like the others.
const COLORS = ["#7fd6ff", "#ffbf80", "#c9a0ff", "#a5e07a", "#ff7f66", "#f0d264", "#5fd0c5", "#e879c6", "#9db2ff", "#d7b98e"];
const FIXED = CHANS.length;
const inputKeys = [];
function listChans() {
  const more = [];
  if (S.doc) for (const [kind, e] of Object.entries(EFFECTS)) for (let n = 1; n <= MOST; n++) if (get(prefix(kind, n))) for (const key of Object.keys(e.values)) more.push(`${prefix(kind, n)}_${key}`);
  CHANS.splice(FIXED, CHANS.length, ...inputKeys, ...more);
  if (!CHANS.includes(A.ch)) A.ch = "power";
}
export const Inputs = { list: [], key: "[]" };  // key: changes when the file declares something else
export const inputLabel = n => n.replace(/_/g, " ").replace(/^./, c => c.toUpperCase());
// Makes a channel of every input a formula file asks for, in place of those of the file before.
export function setInputs(list) {
  const key = JSON.stringify(list);
  if (key === Inputs.key) return;
  for (const k of inputKeys.splice(0)) { delete CHANNELS[k]; delete SPEC[k]; delete LIMITS[k]; delete synced[k]; }
  Object.assign(Inputs, { list, key });
  for (const i of list) i.names.forEach((name, n) => {
    const k = "in_" + name, d = i.value[n], ranged = i.low !== undefined, whole = i.type === "int" || i.type === "bool" || i.type === "choice", wide = i.type === "angle" ? 360 : Math.max(1, Math.abs(d) * 2);
    const min = ranged ? i.low : d - wide, max = ranged ? i.high : d + wide, about = { float: "A number", int: "A whole number", angle: "An angle", vector: "One of three numbers", bool: "On or off", choice: "A choice" }[i.type];
    CHANNELS[k] = { label: inputLabel(name), unit: i.type === "angle" ? "°" : "", color: COLORS[inputKeys.length % COLORS.length], min, max, step: whole ? 1 : +(10 ** Math.floor(Math.log10((max - min) / 100))).toPrecision(1), hint: `${i.help ? i.help.replace(/([^.!?])$/, "$1.") : "The formula file asks for this."} ${about}${ranged && i.type !== "bool" && i.type !== "choice" ? ` from ${i.low} to ${i.high}` : ""}.`, input: true };
    SPEC[k] = { name: k, type: "number", default: String(d), animatable: true };
    if (ranged) LIMITS[k] = [i.low, i.high];
    inputKeys.push(k);
  });
  listChans();
  if (S.doc) { syncCurves(); refresh(); }
}
export const A = { ch: "power", hidden: new Set(), locked: new Set(), closed: new Set() };  // the active channel; hidden and locked curves, closed folders

export const get = key => {
  const v = F().settings[key], p = SPEC[key];
  if (v !== undefined && v !== null && v !== "") return p && p.type === "bool" ? v === true || v === "on" : v;
  return p ? (p.type === "bool" ? p.default === "on" : p.type === "number" || p.type === "integer" ? (CHANNELS[key] ? p.default : +p.default) : p.default) : "";
};
export function put(key, v) {
  if (v === "" || v === undefined || v === null) delete F().settings[key];
  else F().settings[key] = v;
}
export const chanText = key => String(F().settings[key] ?? (key === "julia_mix" ? (get("julia") ? "1" : "0") : SPEC[key].default));
// Fractalize: is there a mesh, and does it move by itself?
export const hasMesh = () => !!get("mesh");
export const meshMoves = () => hasMesh() && (F().mesh?.frames || 1) > 1;
export const anyMoves = () => meshMoves() || CHANS.some(isMoving);
export const shapeMoves = () => meshMoves() || CHANS.some(k => !isEffect(k) && isMoving(k));  // the fractal itself, without its effects
export const isAnim = () => !!F().animated;
export const frameRange = () => [T().start, Math.max(T().start, T().end)];
export function ctxAt(f) {
  const [a, b] = isAnim() ? frameRange() : [1, 1], fps = T().fps || 24;
  return { frame: f, start: a, end: b, fps, t: b > a ? (f - a) / (b - a) : 0, time: (f - a) / fps };
}
export const valueAt = (key, f = S.frame) => loose(key, f)?.v ?? compile(chanText(key)).fn(ctxAt(f));
export const isMoving = key => { const c = compile(chanText(key)); return !c.error && !c.constant; };
export const errorOf = key => compile(chanText(key)).error || "";
export const shownChans = () => CHANS.filter(k => !A.hidden.has(k) && isMoving(k));
// Curves the graph editor may change.
export const editable = () => shownChans().filter(k => C()[k] && !A.locked.has(k));
export const keyAt = (key, f) => C()[key] && C()[key].keys.find(k => Math.abs(k.f - f) < 1e-6);
export const round4 = x => +(+x).toFixed(4);

// Text typed by hand, or loaded, becomes an editable curve again.
const synced = {};
// Reads the curves again from the settings' texts, after something else than the graph editor changed them.
export function syncCurves() {
  listChans();
  if (S.scope) return;  // defaults for new projects have no curves
  for (const key of CHANS) {
    const text = chanText(key);
    if (synced[key] === text && (!C()[key] || C()[key].keys.length)) continue;
    const c = compile(text);
    if (!c.curve) delete C()[key];
    else if (!good(C()[key], text)) C()[key] = curveFrom(c.curve);
    synced[key] = text;
  }
}
const renumber = keep => {
  for (const k of Object.keys(synced)) delete synced[k];
  if (S.project !== A.of) { A.of = S.project; const v = S.doc.view || {}; A.hidden = new Set(v.hidden); A.locked = new Set(v.locked); A.closed = new Set(v.closed); }
  // Numbers of keyframes must be new ones in this session.
  for (const c of Object.values(C())) for (const k of c.keys || []) { k.id = nextKeyId(); if (!keep) k.s = k.sl = k.sr = false; }
  syncCurves();
};
on("loaded", () => { renumber(false); A.ch = "power"; });
on("restored", () => renumber(true));
// A stored curve is used only if it is complete and says the same as the setting's own text.
function good(c, text) {
  const pt = p => Array.isArray(p) && p.length === 2 && p.every(Number.isFinite);
  try {
    return c && c.keys.length && ["hold", "linear", "cycle"].includes(c.extend) && c.keys.every(k => Number.isFinite(k.f) && Number.isFinite(k.v) && MODES.includes(k.mode) && pt(k.l) && pt(k.r)) && curveText(c) === text;
  } catch (e) { return false; }
}
// Writes a curve back into its setting's text. Of two keyframes on the same frame, one stays.
export function commitCurve(key) {
  const c = C()[key];
  if (!c) return;
  if (!c.keys.length) delete C()[key];
  else {
    const held = new Map();
    for (const k of c.keys) { const o = held.get(tidy(k.f, 3)); if (!o || (k.s && !o.s)) held.set(tidy(k.f, 3), k); }
    c.keys = [...held.values()].sort((a, b) => a.f - b.f);
    calcHandles(c);
    put(key, curveText(c));
  }
  synced[key] = chanText(key);
}

// ---------- keyframes ----------
export const eachSel = fn => { for (const key of editable()) for (const k of C()[key].keys) if (k.s || k.sl || k.sr) fn(k, C()[key], key); };
export function changed(keys) { for (const k of keys || Object.keys(C())) commitCurve(k); touch(); }
// Moves all keyframes so that a range of frames becomes another one.
// more: another change that belongs to the same undo step.
export function stretchKeys(a0, b0, a1, b1, more) {
  const at = f => a1 + (f - a0) * (b1 - a1) / Math.max(b0 - a0, 1e-6);
  edit(null, () => {
    for (const [key, c] of Object.entries(C())) {
      retime(c, at);
      commitCurve(key);
    }
    const s = S.doc.scene;
    for (const o of [...s.volumes, ...s.lights, s.camera]) {
      const held = new Map();  // two keyframes can end on the same frame
      for (const k of o.keys || []) { k.frame = Math.round(at(k.frame)); held.set(k.frame, k); }
      if (o.keys) o.keys = [...held.values()];
    }
    more?.();
  }, true);
}
export const lastKeys = () => { const s = S.doc.scene, f = [...Object.values(C()).flatMap(c => c.keys.map(k => k.f)), ...[...s.volumes, ...s.lights, s.camera].flatMap(o => (o.keys || []).map(k => k.frame))]; return f.length ? [Math.min(...f), Math.max(...f)] : null; };
export function selectNone() { for (const c of Object.values(C())) for (const k of c.keys) k.s = k.sl = k.sr = false; }
export function setAnimated(yes) {
  F().animated = yes;
  if (yes && T().end <= T().start) T().end = T().start + 119;
  if (yes) emit("animate");
}
// A first curve: from one value to another, over all frames.
export function startCurve(key, from, to) {
  remember(); selectNone();
  setAnimated(true);
  if (isMoving(key) && !C()[key]) put(key, String(from));  // was a formula
  delete C()[key];
  const [a, b] = frameRange();
  putKey(key, a, from); putKey(key, b, to).s = true;
  if (key.startsWith("rotation_") && from !== to && (to - from) % 360 === 0) keyAt(key, a).mode = "linear";  // whole turns look right at an even speed
  A.ch = key; A.hidden.delete(key); A.locked.delete(key);
  changed();
}
// Sets a keyframe at a frame, or moves the one that is there together with its handles.
export function putKey(key, f, v) {
  if (isMoving(key) && !C()[key]) return null;  // a formula can't take keyframes
  if (!isAnim()) setAnimated(true);
  const c = C()[key] || (C()[key] = { keys: [], extend: "hold" });
  const old = keyAt(key, f);
  if (old) { const d = v - old.v; old.v = v; old.l[1] += d; old.r[1] += d; return old; }
  const before = c.keys.filter(k => k.f < f).pop();
  const k = newKey(f, v, before ? before.mode : pref("keyMode"), before ? before.ease : "auto");
  k.tl = k.tr = pref("keyHandles");
  c.keys.push(k);
  return k;
}
export function insertKeys(list) {
  remember(); selectNone();
  for (const key of list) { const k = putKey(key, S.frame, round4(valueAt(key))); if (k) k.s = true; dropLoose(key); }
  changed();
}
// The diamond: keeps a changed value as a keyframe, or adds or removes one.
export function toggleKey(key) {
  if (A.locked.has(key)) return;
  remember();
  const k = keyAt(key, S.frame), changedHere = loose(key);
  if (k && !changedHere) removeKeys(key, x => x === k); else { selectNone(); const n = putKey(key, S.frame, round4(valueAt(key))); if (n) n.s = true; }
  dropLoose(key);
  A.ch = key;
  changed();
}
export function removeKeys(key, test) {
  const c = C()[key], now = round4(valueAt(key));
  c.keys = c.keys.filter(k => !test(k));
  if (!c.keys.length) { delete C()[key]; put(key, String(now)); synced[key] = chanText(key); }
}
export function deleteSelected() {
  remember();
  for (const key of editable()) removeKeys(key, k => k.s);
  changed();
}
export function bakeChannel(key) {
  remember();
  if (!isAnim()) setAnimated(true);
  const c = compile(chanText(key)), [a, b] = frameRange();
  C()[key] = bakeCurve(f => c.fn(ctxAt(f)), a, b);
  changed([key]);
}
// Typing or dragging a value. One that moves only changes for now, until its
// diamond is clicked; with automatic keyframes it gets one right away.
export function setValue(key, v) {
  A.ch = key;
  if (key in NEUTRAL && !isOff(key)) typed.add(key);
  if (C()[key] && !pref("autoKey")) return setLoose(key, { v });
  edit("ch" + key, () => {
    if (C()[key]) { putKey(key, S.frame, v); commitCurve(key); }
    else if (!isMoving(key)) put(key, String(v));
  });
}
// How a setting stands at this frame. The colors of its box and diamond say it.
export const keyState = key => loose(key) ? "loose" : keyAt(key, S.frame) ? "key" : C()[key] ? "moves" : isMoving(key) ? "formula" : "";

// ---------- settings that are switched off ----------
// Off means the value that does nothing. What was set before, with its curve, is kept.
export const NEUTRAL = { phi_phase: "0", theta_phase: "0", rotation_x: "0", rotation_y: "0", rotation_z: "0", edge: "0", density_scale: "1", relief_vary: "0", relief_turn: "0", relief_seam: "0", mesh_limit: "0" };
const FIRST = { mesh_limit: "5" };  // does nothing at first, and starts with this once switched on
for (const k of Object.keys(CHANNELS)) if (CHANNELS[k].off !== undefined) { NEUTRAL[k] = CHANNELS[k].off; FIRST[k] = CHANNELS[k].first; }
const keptOf = key => F().kept?.[key];
const typed = new Set();  // those that somebody typed or dragged to that value: only the checkbox switches them off
on("loaded", () => typed.clear());
export const isOff = key => key in NEUTRAL && !typed.has(key) && chanText(key) === NEUTRAL[key] && (keptOf(key) !== undefined || key in FIRST);
export const offValue = key => { const c = compile(keptOf(key)?.t ?? FIRST[key] ?? NEUTRAL[key]); return c.error ? 0 : c.fn(ctxAt(S.frame)); };
// The checkbox of a moving setting: off keeps its value and curve aside and uses the neutral value.
export function switchSetting(key, yes) {
  edit(null, () => {
    const all = F().kept ||= {}, was = all[key];
    if (yes) { put(key, was?.t ?? FIRST[key] ?? NEUTRAL[key]); if (was?.c) C()[key] = was.c; delete all[key]; }
    else { typed.delete(key); all[key] = { t: chanText(key), ...(C()[key] ? { c: C()[key] } : {}) }; delete C()[key]; put(key, NEUTRAL[key]); }
    dropLoose(key);
    syncCurves();
  });
}
export function setText(key, t) {
  if (key in NEUTRAL && !isOff(key)) typed.add(key);
  dropLoose(key);
  put(key, t.trim());
  // A formula with t, time or frame is meant to move, like a keyframe.
  if (!isAnim() && isMoving(key)) setAnimated(true);
  syncCurves();
}
export function setFrame(f, loose) {
  const [a, b] = frameRange();
  f = Math.round(f);
  S.frame = loose ? f : Math.min(Math.max(f, a), b);
  refresh();
}
export function jumpKey(dir, more = []) {
  const all = new Set(more);
  for (const key of shownChans()) if (C()[key]) for (const k of C()[key].keys) all.add(Math.round(k.f));
  const L = [...all].sort((x, y) => x - y), n = dir > 0 ? L.find(f => f > S.frame) : L.reverse().find(f => f < S.frame);
  if (n !== undefined) setFrame(n, true);
}
export { remember, snapshot };
