// The path-traced live picture, its camera, and the handles drawn over it.
import { effectsFor, hasFlow, mergedKey, mergedInBake, merges } from "./effects.js";
import { isEffect } from "./effect_values.js";
import { pref } from "./prefs.js";
import { provide } from "./shortcuts.js";
import { S, $, api, raw, edit, remember, touch, refresh, emit, on, num, clamp, complain, baseName, fingerprint, loose, setLoose, dropLoose } from "./core.js";
import { F, T, isAnim, shapeMoves, CHANNELS, get } from "./channels.js";
import { drawSolid, solidProblem, surfaceOf } from "./solid.js";
import { weightText } from "./weights.js";
import { add, sub, mul, dot, cross, unit, len, rotation, apply, transpose, times, column, angles, evaluate, corners, placed, extent, Projection } from "./scene_math.js";

export const View = { target: [0, 0, 0], distance: 6, angles: [68, 0, 35], focal: 50, camera: false, lock: false, tool: "select", overlays: true, pass: "beauty", show: "image" };
// How the volumes are drawn: as the light would show them, or only their surfaces. And the parts of the picture.
export const SHOWS = [["image", "Image", "The real light, colors and shadows."], ["solid", "Solid", "Only the surface, in one color. It turns smoothly on slow computers."], ["wire", "Wireframe", "The triangles of the surface as lines."], ["weights", "Weights", "The painted weights, from blue for 0 to red for 1."]];
export const PASSES = [["albedo", "Color guide", "Only the colors, without light."], ["normal", "Direction guide", "Which way the surface looks, as colors."], ["alpha", "Transparency", "White where the volume is thick, black where nothing is."]];
// What weight painting does with the mouse in this view, and draws over it (see paint.js).
export const Hooks = { down: () => false, move: () => false, up: () => false, out() {}, cancel() {}, draw() {}, brush: () => ({}) };
const scene = () => S.doc.scene, MAC = /Mac/.test(navigator.platform);
// What keeps the surfaces from being drawn, in words.
export function surfaceProblem() {
  if (View.show === "image") return "";
  const v = fractalVolume();
  return solidProblem() || (v?.visible && surfaceOf(v).error) || "";
}

// ================================================================ objects
export const fractalVolume = () => scene().volumes.find(v => v.id === "fractal");
export function selected(id = S.selection) {
  if (id === "camera") return { kind: "camera", o: scene().camera, value: "focalLength" };
  const v = scene().volumes.find(x => x.id === id);
  if (v) return { kind: "volume", o: v };
  const l = scene().lights.find(x => x.id === id);
  return l ? { kind: "light", o: l, value: "power" } : null;
}
export const transformOf = (s, frame = S.frame) => evaluate(s.o, frame, s.value).transform;
const looseKey = s => "o:" + (s.o.id || "camera");
// How an object stands at this frame, as keyState() says it for a setting.
export const objectState = s => !s ? "" : loose(looseKey(s)) ? "loose" : s.o.keys.some(k => k.frame === S.frame) ? "key" : s.o.keys.length ? "moves" : "";
export const valueOf = s => evaluate(s.o, S.frame, s.value).value;
// Changing something that moves counts for this frame only, until it gets a keyframe.
// change: parts of the transform. more: value (brightness or focal length), and focus and fStop of the camera.
export function setTransform(s, change, more = {}) {
  const now = structuredClone(evaluate(s.o, S.frame, s.value));
  Object.assign(now.transform, change); Object.assign(now, more);
  if (!s.o.keys.length) put_(s, now); else if (pref("autoKey")) keyObject(s, now); else setLoose(looseKey(s), now);
}
// What an object is without keyframes.
function put_({ o, value }, now) {
  o.transform = now.transform;
  if (value) o[value] = now.value;
  if (now.focus) { o.focusDistance = now.focus; o.fStop = now.fStop; }
}
// Without its last keyframe, an object stays where it is now.
export function dropKeys(s, test) {
  const now = structuredClone(evaluate(s.o, S.frame, s.value)), gone = s.o.keys.filter(test);
  s.o.keys = s.o.keys.filter(k => !gone.includes(k));
  if (gone.length && !s.o.keys.length) put_(s, now);
}
// A keyframe at this frame, with how the object is now or the given state.
export function keyObject(s, state) {
  const { o } = s, k = o.keys.find(x => x.frame === S.frame), put = { frame: S.frame, ...structuredClone(state || evaluate(o, S.frame, s.value)) };
  dropLoose(looseKey(s));
  if (k) return Object.assign(k, put);
  o.keys.push(put); o.keys.sort((a, b) => a.frame - b.frame);
  if (T().end <= T().start) T().end = T().start + 119;
  return put;
}
export function toggleObjectKey(s) {
  edit(null, () => { if (objectState(s) === "key") dropKeys(s, k => k.frame === S.frame); else keyObject(s); }, true);
}

// ================================================================ the fractal's volume: baked, or a quick draft
const NOT_CONTENT = new Set(["output", "threads", "memory_limit", "preflight", "report", "resume", "zip_every", "zip_every_gb", "zip_delete", "zip_repeats", "zip_level", "compression", "step", "weights", "merge_effects"]);
export function fractalSettings() {
  const s = {};
  for (const [k, v] of Object.entries(F().settings)) if (v !== "" && v !== null) s[k] = v;
  delete s.frames;
  if (isAnim()) { s.frames = `${T().start}-${Math.max(T().start, T().end)}`; s.fps = T().fps; }
  if (Object.entries(s).some(([k, v]) => v && isEffect(k) && /_weights$/.test(k)) || reliefPainted(s)) s.weights = weightText();
  return s;
}
// Fractalize's relief can go only where weights are painted; then the volume itself depends on them.
const reliefPainted = s => !!(s.mesh && s.relief_weights);
const paintKey = s => reliefPainted(s) && s.weights ? [["weights", fingerprint(s.weights)]] : [];
// What the view shows: also values that have no keyframe yet. Bakes leave those out.
const looseSettings = () => Object.keys(CHANNELS).filter(k => loose(k) && !isEffect(k));
function shownSettings() {
  const s = fractalSettings();
  for (const k of looseSettings()) s[k] = String(loose(k).v);
  return fractalOnly(s);
}
function fractalOnly(s) {
  for (const k of Object.keys(s)) if (isEffect(k) || (k === "weights" && !reliefPainted(s))) delete s[k];  // drawn by the view itself
  return s;
}
// Whether the scene shows volumes that the person chose, whatever the fractal's settings are.
export const usesOwn = () => !!(F().baked?.own && F().baked.path);
export const showsBaked = () => usesOwn() || (isBaked() && !looseSettings().length);
// The text of a formula written on the Code page: the same file can calculate something else now.
const codeKey = () => { const r = F().kernelRev; return Array.isArray(r) && r[0] === baseName(get("kernel")) ? [["formula text", r[1]]] : []; };
// Projects are shared, so the key names files without the folders they are in.
const hidePaths = list => JSON.stringify(list.map(([k, v]) => (k === "kernel" || k === "mesh") && /[\\/]/.test(v) ? [k, `${baseName(v)} ${fingerprint(v)}`] : [k, v]));
export function contentKey() {
  const all = fractalSettings(), s = Object.entries(all).filter(([k]) => !NOT_CONTENT.has(k) && !isEffect(k)).sort();
  return hidePaths([...s, ...paintKey(all), ...codeKey()]);
}
// The frame range matters only to formulas that use it. Otherwise a shorter
// range is still baked, as long as its frames are there.
const RANGED = /\b(t|time|start|end|fps)\b/;
function withoutRange(key) {
  const s = JSON.parse(key);
  return s.some(([k, v]) => CHANNELS[k] && RANGED.test(v)) ? key : JSON.stringify(s.filter(([k]) => k !== "frames" && k !== "fps"));
}
// Whether the baked files still show the fractal as it is set now.
export function isBaked() {
  const b = F().baked;
  if (usesOwn()) return true;
  if (!b || !b.path || !b.key) return false;
  if (b.merged && b.merged !== mergedKey()) return false;  // drips or smoke that are part of the files have changed
  let was = "";
  try { was = hidePaths(JSON.parse(b.key)); } catch { return false; }
  const now = contentKey();
  if (was === now) return true;
  if (!!b.animated !== isAnim() || withoutRange(was) !== withoutRange(now)) return false;
  return !isAnim() || (b.first <= T().start && Math.max(T().start, T().end) <= b.last);
}
const draftSize = () => pref("draft");
function draftKey() {
  const all = shownSettings(), s = Object.entries(all).filter(([k]) => !NOT_CONTENT.has(k) && !isEffect(k) && !["resolution", "voxel_size", "frames", "fps"].includes(k)).sort();
  const moves = isAnim() && shapeMoves();
  return JSON.stringify([[...s, ...paintKey(all), ...codeKey()], draftSize(), moves ? [S.frame, T().start, T().end, T().fps] : 0]);
}
let draftTimer = 0, draftNumber = 0;
// Asks for a new draft if the fractal changed. True while one is needed.
function needDraft() {
  const v = fractalVolume();
  if (!v || !v.visible || showsBaked()) return false;
  const key = draftKey();
  if (S.draft.key === key || S.draft.wanted === key) return true;
  S.draft.wanted = key;
  clearTimeout(draftTimer);
  draftTimer = setTimeout(() => makeDraft(key), S.draft.path ? 160 : 0);
  return true;
}
// Lets the program bake a small volume for the view. A newer request stops an older one,
// whose answer then no longer counts.
async function makeDraft(key) {
  const mine = ++draftNumber, old = () => mine !== draftNumber;
  S.draft.busy = true; emit("live");
  const began = performance.now();
  const anim = isAnim(), [a, b] = [T().start, T().end];
  try {
    const r = await api("draft", { settings: shownSettings(), resolution: draftSize(), ...(anim ? { frame: clamp(S.frame, a, Math.max(a, b)) } : {}) });
    if (r.stopped || old()) return;
    if (r.ask) { S.draft.ask = r; S.draft.error = ""; emit("ask-kernel", r); return; }
    Object.assign(S.draft, { path: r.path, key, error: "", ask: null, said: r.said, took: performance.now() - began });
  } catch (e) {
    if (!old() && S.draft.wanted === key) Object.assign(S.draft, { key, path: "", error: e.message, ask: null });
  } finally {
    if (!old()) { if (S.draft.wanted === key) { S.draft.busy = false; S.draft.wanted = ""; } refresh(); }
  }
}
// What drips from a fractal that moves, or rises from it, follows its shape in the whole animation.
// For a draft, some tiny frames of it tell that shape; they are made again when the fractal changes.
let wholeFailed = "";
function wholeKey() {
  if (!hasFlow() || !isAnim() || !shapeMoves() || T().end <= T().start) return "";
  const all = fractalOnly(fractalSettings());
  return JSON.stringify([Object.entries(all).filter(([k]) => !NOT_CONTENT.has(k) && !["resolution", "voxel_size", "grids"].includes(k)).sort(), paintKey(all), codeKey()]);
}
async function makeWhole() {
  const key = wholeKey();
  if (!key || S.draft.whole?.key === key || S.draft.wholeWanted === key || wholeFailed === key) return;
  S.draft.wholeWanted = key;
  try {
    const r = await api("draft-whole", { settings: fractalOnly(fractalSettings()), first: T().start, last: Math.max(T().start, T().end) });
    if (r.stopped || S.draft.wholeWanted !== key) return;
    S.draft.whole = { key, path: r.path };
  } catch (e) { if (S.draft.wholeWanted === key) wholeFailed = key, console.warn(e.message); }
  finally { if (S.draft.wholeWanted === key) { S.draft.wholeWanted = ""; refresh(); } }
}
const wholePath = () => { const w = S.draft.whole; return w && w.key === wholeKey() ? w.path : ""; };
// The draft is only made for a page that shows it; this makes one for a render or an export.
export async function ensureDraft() {
  while (needDraft() && S.draft.key !== draftKey()) await new Promise(f => setTimeout(f, 100));
  if (!isBaked() && S.draft.error) throw new Error(S.draft.error);
}
export function stopDraft() {
  if (!S.draft.wanted) return;
  clearTimeout(draftTimer); draftNumber++;
  Object.assign(S.draft, { key: S.draft.wanted, wanted: "", busy: false, path: "", ask: null, error: "Stopped before it was finished." });
  refresh();
  return api("draft", { stop: true });
}
export function retryDraft() { clearTimeout(draftTimer); S.draft.key = S.draft.wanted = ""; S.draft.busy = false; refresh(); }

// ================================================================ camera of the view
const forward = a => mul(column(rotation(a), 2), -1);
// The scene's camera as it is at this frame.
export function cameraNow() {
  const c = scene().camera, now = evaluate(c, S.frame, "focalLength");
  return { ...c, transform: now.transform, focalLength: now.value, focusDistance: now.focus, fStop: now.fStop, keys: [] };
}
function activeCamera() {
  if (View.camera) {
    return cameraNow();
  }
  const box = $("view"), a = box.clientWidth / Math.max(box.clientHeight, 1);
  return { transform: { position: sub(View.target, mul(forward(View.angles), View.distance)), rotation: View.angles, scale: [1, 1, 1] }, keys: [], focalLength: View.focal,
    sensorWidth: 36 * Math.max(1, a / 1.5), depthOfField: false, focusDistance: 8, fStop: 2.8 };  // very wide views show more at the sides
}
function imageRect() {
  const box = $("view"), W = box.clientWidth, H = box.clientHeight;
  if (!View.camera) return { x: 0, y: 0, w: W, h: H };
  const o = scene().output, a = o.width / Math.max(o.height, 1), m = 26, w = Math.min(W - 2 * m, (H - 2 * m) * a);
  return w > 8 ? { x: Math.round((W - w) / 2), y: Math.round((H - w / a) / 2), w: Math.round(w), h: Math.round(w / a) } : { x: 0, y: 0, w: W, h: H };
}
export const project = () => new Projection(activeCamera(), imageRect());
function leaveCamera() {
  const c = activeCamera(), f = forward(c.transform.rotation), d = Math.max(dot(sub(center(), c.transform.position), f), 0.1);
  Object.assign(View, { target: add(c.transform.position, mul(f, d)), distance: d, angles: [c.transform.rotation[0], 0, c.transform.rotation[2]], camera: false });
}
// Turns, shifts or zooms the view, or the camera if it is locked to the view.
function navigate(fn) {
  if (View.camera && View.lock) {
    const c = activeCamera(), t = c.transform, v = { target: add(t.position, mul(forward(t.rotation), View.distance)), distance: View.distance, angles: [...t.rotation], focal: c.focalLength };
    fn(v);
    View.distance = v.distance;
    edit("camera-view", () => setTransform(selected("camera"), { rotation: v.angles, position: sub(v.target, mul(forward(v.angles), v.distance)) }));
    return;
  }
  if (View.camera) leaveCamera();
  fn(View);
  refresh();
}
export const orbit = (dx, dy) => navigate(v => { v.angles = [clamp(v.angles[0] - dy * 0.0035 * pref("turnSpeed"), -180, 180), v.angles[1], v.angles[2] - dx * 0.0035 * pref("turnSpeed")]; });
export const pan = (dx, dy) => navigate(v => {
  const m = rotation(v.angles), k = v.distance * 36 / v.focal / Math.max($("view").clientHeight, 1);
  v.target = sub(v.target, mul(sub(mul(column(m, 0), dx), mul(column(m, 1), dy)), k));
});
const zoom = f => navigate(v => { v.distance = clamp(v.distance * f, 1e-3, 1e5); });
export function look(x, z) { if (View.camera) leaveCamera(); View.angles = [x, 0, z]; refresh(); }
export function toggleCamera() { if (View.camera) leaveCamera(); else View.camera = true; refresh(true); }
// Moves the scene's camera back or closer, without turning it, until all volumes are in the picture.
export function fitCamera() {
  const s = selected("camera"), now = cameraNow(), o = scene().output;
  // A volume that moves has to fit all the time.
  const { start, end } = T(), p = boxes(null, end > start ? [...Array(25).keys()].map(i => start + (end - start) * i / 24) : undefined);
  if (!p.length) return;
  const fit = fitting(p, now.transform.rotation, extent(now, o.width, o.height), 0.86);
  edit(null, () => setTransform(s, { position: sub(fit.target, mul(forward(now.transform.rotation), fit.distance)) }), true);
}
// Where to look at, and from how far, so that all points are inside the picture.
// room: how much of the picture they may fill.
function fitting(points, angles, e, room) {
  const m = rotation(angles), x = column(m, 0), y = column(m, 1), f = forward(angles), mid = v => { const d = points.map(q => dot(q, v)); return (Math.min(...d) + Math.max(...d)) / 2; };
  let target = add(add(mul(x, mid(x)), mul(y, mid(y))), mul(f, mid(f))), distance = 1;
  // Near points look larger, so the middle moves a little once the distance is known.
  for (let i = 0; i < 4; i++) {
    const at = points.map(q => { const r = sub(q, target); return [dot(r, x), dot(r, y), dot(r, f)]; });
    distance = Math.max(...at.map(r => Math.max(Math.abs(r[0]) / e[0], Math.abs(r[1]) / e[1]) / room - r[2]), 0.05);
    const seen = k => { const d = at.map(r => r[k] / Math.max(distance + r[2], 1e-3)); return (Math.min(...d) + Math.max(...d)) / 2 * distance; };
    target = add(target, add(mul(x, seen(0)), mul(y, seen(1))));
  }
  return { target, distance };
}
export function cameraToView() {
  if (View.camera) return;
  const c = activeCamera();
  edit(null, () => setTransform(selected("camera"), c.transform, { value: View.focal }), true);
  View.camera = true;
}
// Whether any visible volume is in the camera's picture, at the start, the middle or the end.
export function cameraSees() {
  const c = selected("camera").o, o = scene().output, { start, end } = T();
  return !boxes().length || [S.frame, start, (start + end) / 2, end].some(f => {
    const at = evaluate(c, f, "focalLength"), p = new Projection({ ...c, transform: at.transform, focalLength: at.value }, { x: 0, y: 0, w: o.width, h: o.height }), q = boxes(null, [f]).map(b => p.point(b));
    if (q.every(x => !x)) return false;
    if (q.some(x => !x)) return true;  // it is around the camera
    const x = q.map(v => v[0]), y = q.map(v => v[1]);
    return Math.max(...x) > 0 && Math.min(...x) < o.width && Math.max(...y) > 0 && Math.min(...y) < o.height;
  });
}
// How far from the camera a volume's front is, or the front of the nearest one.
export function focusDepth(id) {
  const p = new Projection(cameraNow(), { x: 0, y: 0, w: 1, h: 1 });
  const fronts = scene().volumes.filter(v => (id ? v.id === id : v.visible)).map(v => boxes(v).map(q => p.depth(q)).filter(d => d > 0.01)).filter(d => d.length).map(d => { const a = Math.min(...d), b = Math.max(...d); return a + (b - a) * 0.15; });
  return fronts.length ? +Math.min(...fronts).toFixed(2) : null;
}
// Where a volume would stand beside the others, if it is inside them now.
export function besideOthers(id) {
  const v = scene().volumes.find(x => x.id === id), mine = v ? boxes(v) : [], rest = scene().volumes.filter(o => o !== v && o.visible).flatMap(o => boxes(o));
  if (!mine.length || !rest.length) return null;
  const range = p => [0, 1, 2].map(k => [Math.min(...p.map(q => q[k])), Math.max(...p.map(q => q[k]))]), a = range(mine), b = range(rest);
  if (a.some((r, k) => Math.min(r[1], b[k][1]) - Math.max(r[0], b[k][0]) < 0.25 * (r[1] - r[0]))) return null;
  const p = [...v.transform.position];
  p[0] = +(p[0] + b[0][1] - a[0][0] + 0.1 * (a[0][1] - a[0][0])).toFixed(2);
  return p;
}
// Where a new light goes: up and to the right of the volumes, where it can be seen and grabbed, pointing at them.
export function lightPlace() {
  const mid = center(), size = Math.max(...boxes().map(p => Math.hypot(...sub(p, mid))), 0.5), p = project(), r = p.r;
  const far = Math.max(p.depth(mid) - size * 1.2, p.depth(mid) * 0.35);
  // The first of these places in the picture that has no light yet.
  const places = [[0.8, 0.16], [0.18, 0.16], [0.85, 0.55], [0.13, 0.55], [0.5, 0.1]].map(([a, b]) => { const ray = p.ray([r.x + r.w * a, r.y + r.h * b]); return add(p.eye, mul(ray, far / Math.max(-p.local(add(p.eye, ray))[2], 1e-3))).map(x => +x.toFixed(2)); });
  const position = places.find(q => scene().lights.every(l => Math.hypot(...sub(l.transform.position, q)) > size * 0.3)) || places[0], f = unit(sub(mid, position)), deg = 180 / Math.PI;
  return { position, rotation: [Math.acos(clamp(-f[2], -1, 1)) * deg, 0, Math.atan2(-f[0], f[1]) * deg].map(x => +x.toFixed(1)), scale: [1, 1, 1] };
}
// Points around the visible volumes: their real outline, or the corners of their box.
function boxes(only, frames = [S.frame]) {
  return scene().volumes.filter(v => (only ? v === only : v.visible) && S.bounds[v.id]).flatMap(v => { const b = S.bounds[v.id]; return (v.keys.length ? frames : [S.frame]).flatMap(f => b.around?.length ? placed(v, b, f, b.around) : corners(v, b, f)); });
}
function center() {
  const p = boxes();
  return p.length ? [0, 1, 2].map(k => (Math.min(...p.map(q => q[k])) + Math.max(...p.map(q => q[k]))) / 2) : [0, 0, 0];
}
// Brings the selected object into view, or everything.
export function frameSelected() {
  const s = selected();
  let p = s && s.kind === "volume" ? boxes(s.o) : s && s.kind === "light" ? [-1, 1].map(k => add(transformOf(s).position, [k, k, k])) : [];
  if (!p.length) p = boxes();
  if (!p.length) return;
  if (room) {
    const lo = [0, 1, 2].map(k => Math.min(...p.map(q => q[k]))), hi = [0, 1, 2].map(k => Math.max(...p.map(q => q[k])));
    p = [0, 1, 2, 3, 4, 5, 6, 7].map(i => [0, 1, 2].map(k => lo[k] + (hi[k] - lo[k]) * room[i >> k & 1 ? 1 : 0][k]));
    room = null;
  }
  if (View.camera) leaveCamera();
  const box = $("view"), fit = fitting(p, View.angles, extent(activeCamera(), box.clientWidth, box.clientHeight), 0.8);
  View.target = fit.target; View.distance = fit.distance;
  refresh();
}
let frameWhenReady = 1;  // the time it was asked for
let room = null;  // the space of a whole animation, measured by the box of its first frame
export const frameSoon = whole => { frameWhenReady = Date.now(); room = whole || null; };
on("bounds", () => {
  // Once the size of everything is known; a file that can't be read doesn't hold it up for long.
  if (frameWhenReady && boxes().length && (Date.now() - frameWhenReady > 4000 || scene().volumes.every(v => !v.visible || S.bounds[v.id]))) { frameWhenReady = 0; const s = S.selection, cam = View.camera; View.camera = false; S.selection = ""; frameSelected(); S.selection = s; View.camera = cam; }
  overlay();
  refresh(true);  // grid names in menus
});

// ================================================================ the picture
let last = "", sending = false, again = false;
// final: for renders and other programs, which leave out changes without a keyframe.
export function liveScene(final) {
  const s = structuredClone(scene());
  for (const v of s.volumes) if (v.id === "fractal") v.path = (final ? isBaked() : showsBaked()) ? F().baked.path : S.draft.path;
  s.volumes = s.volumes.filter(v => v.path);
  s.lightning = effectsFor(final);
  if (s.lightning && !(final ? isBaked() : showsBaked())) s.lightning.whole = wholePath(), s.lightning.together = merges();
  else if (s.lightning) s.lightning.merged = mergedInBake();
  if (final) return s;
  // The program finds a moved object by a keyframe at this frame.
  for (const o of [...s.volumes, ...s.lights, s.camera]) {
    const l = loose("o:" + (o.id || "camera"));
    if (l) o.keys = [...o.keys.filter(k => k.frame !== S.frame), { frame: S.frame, ...l }].sort((a, b) => a.frame - b.frame);
  }
  return s;
}
// Tells the renderer what to show now.
export function update() {
  if (!S.doc || $("view").classList.contains("hidden") || document.hidden) return;
  const waits = needDraft();
  if (S.draft.path && !S.draft.busy && !showsBaked()) makeWhole();
  overlay();
  const r = imageRect(), q = { half: 0.5, standard: 1, full: window.devicePixelRatio || 1 }[pref("quality")] || 1;
  if (r.w < 8 || r.h < 8 || (waits && !S.draft.path && !S.draft.error && !S.draft.ask && !scene().volumes.some(v => v.path))) return;
  // Behind a drawing of the surfaces there is only a tiny picture, which still finds out how large everything is.
  const s = liveScene(), small = View.show !== "image";
  if (small) delete s.lightning; else s.camera = activeCamera();
  const body = { scene: s, frame: S.frame, width: small ? 48 : Math.round(r.w * q), height: small ? 32 : Math.round(r.h * q), pass: small ? "beauty" : View.pass };
  const text = JSON.stringify(body);
  if (text === last) return;
  if (sending) { again = true; return; }
  last = text; sending = true;
  api("live", body).then(r => { askedRevision = r.revision; if (need === Infinity) { need = r.revision; fetchAgain(); } }).catch(e => { last = ""; complain(e); }).finally(() => { sending = false; if (again) { again = false; update(); } emit("picture"); });
}
// Pictures of the project that was open before are not shown: `need` is the first one that counts.
let polling = false, shown = 0, need = 0, asking = null, shownRevision = 0, askedRevision = 0;
// What still has to be calculated until the picture shows the project as it is now.
export function pending() {
  if ($("view").classList.contains("hidden") || document.hidden || S.live.error || S.live.paused) return "";
  if (S.draft.wanted || S.draft.busy) return S.draft.ask ? "" : "draft";
  return sending || again || shownRevision < askedRevision ? "picture" : "";
}
function fetchAgain() { shown = 0; asking?.abort(); }
// Fetches the renderer's pictures, one after the other, as long as the view is open.
export async function frames() {
  if (polling) return;
  polling = true;
  while (!$("view").classList.contains("hidden") && !document.hidden) {
    try {
      asking = new AbortController();
      const r = await raw("frame?after=" + shown, undefined, asking.signal);
      if (r.status === 403) break;
      if (r.status !== 200) { if (r.status !== 204) await new Promise(f => setTimeout(f, 500)); continue; }
      const [w, h] = r.headers.get("X-Size").split("x").map(Number), px = new Uint8ClampedArray(await r.arrayBuffer());
      shown = +r.headers.get("X-Frame");
      if (+r.headers.get("X-Revision") < need) continue;
      const c = $("pic");
      if (c.width !== w || c.height !== h) { c.width = w; c.height = h; }
      c.getContext("2d").putImageData(new ImageData(px, w, h), 0, 0);
      place();
      shownRevision = +r.headers.get("X-Revision"); emit("picture");
    } catch (e) { if (e.name !== "AbortError") await new Promise(f => setTimeout(f, 800)); }
  }
  polling = false;
}
function place() {
  const r = imageRect(), c = $("pic");
  Object.assign(c.style, { left: r.x + "px", top: r.y + "px", width: r.w + "px", height: r.h + "px" });
}
export function thumbnail() {
  const surfaces = View.show !== "image", c = $(surfaces ? "solid" : "pic"), t = document.createElement("canvas"), k = Math.min(1, 384 / Math.max(c.width, c.height, 1));
  if (!shown && !surfaces) return "";
  t.width = Math.max(1, c.width * k); t.height = Math.max(1, c.height * k);
  if (surfaces) t.getContext("2d").fillRect(0, 0, t.width, t.height);
  t.getContext("2d").drawImage(c, 0, 0, t.width, t.height);
  return t.toDataURL("image/png").split(",")[1];
}

// ================================================================ handles and outlines
const AXES = [[1, 0, 0], [0, 1, 0], [0, 0, 1]], COLORS = ["#ff5d62", "#7ccf5a", "#5b8cff"], REACH = 84;
let mouse = [0, 0], hovered = null, act = null;
function gizmo(q) {
  const s = selected();
  if (!View.overlays || S.paint || View.tool === "select" || !s || (s.kind === "camera" && View.camera) || (View.tool === "scale" && s.kind !== "volume")) return null;
  const o = transformOf(s).position;
  return q.depth(o) > 0.01 ? { o, r: q.unit(o) * REACH, s } : null;
}
const ring = (g, a, q) => {
  const u = AXES[(a + 1) % 3], v = AXES[(a + 2) % 3], n = unit(sub(q.eye, g.o));
  return [...Array(65).keys()].map(i => { const t = i / 64 * 2 * Math.PI, d = add(mul(u, Math.cos(t)), mul(v, Math.sin(t))); return [q.point(add(g.o, mul(d, g.r))), dot(d, n) > -0.05]; }).filter(x => x[0]);
};
// Which handle is under the mouse: 0..2 an axis, "free" the middle, null none.
function handleAt(p, q) {
  const g = gizmo(q), c = g && q.point(g.o);
  if (!c) return null;
  if (View.tool === "rotate") {
    let best = null, bd = 9;
    for (let a = 0; a < 3; a++) for (const [s, front] of ring(g, a, q)) { const d = Math.hypot(s[0] - p[0], s[1] - p[1]); if (front && d < bd) { bd = d; best = a; } }
    return best;
  }
  if (Math.hypot(p[0] - c[0], p[1] - c[1]) < 11) return "free";
  for (let a = 0; a < 3; a++) {
    const e = q.point(add(g.o, mul(AXES[a], g.r)));
    if (!e) continue;
    const dx = e[0] - c[0], dy = e[1] - c[1], l = dx * dx + dy * dy;
    if (l < 150) continue;
    const t = clamp(((p[0] - c[0]) * dx + (p[1] - c[1]) * dy) / l, 0.12, 1.08);
    if (Math.hypot(c[0] + dx * t - p[0], c[1] + dy * t - p[1]) < 8) return a;
  }
  return null;
}
const navAt = () => [$("view").clientWidth - 46, 46];
function navPoints(q) {
  const [x, y] = navAt(), inv = transpose(q.m);
  return [...Array(6).keys()].map(i => { const c = apply(inv, mul(AXES[i % 3], i < 3 ? 1 : -1)); return { i, p: [x + c[0] * 28, y - c[1] * 28], z: c[2] }; }).sort((a, b) => a.z - b.z);
}
// The little menu beside the camera: over the camera itself, or over its frame while looking through it.
let cameraMenu = null, cameraGone = 0;
function overCamera(p, q) {
  if (!View.overlays || !S.doc || S.paint || S.page === "fractal" || S.page === "bake" || S.page === "code") return null;
  if (View.camera) { const r = q.r, d = Math.max(r.x - p[0], p[0] - r.x - r.w, r.y - p[1], p[1] - r.y - r.h); return Math.abs(d) < 9 ? [clamp(p[0], r.x, r.x + r.w - 150), r.y + (p[1] > r.y + r.h / 2 ? r.h - 40 : 8)] : null; }
  const s = q.point(cameraNow().transform.position);
  return s && Math.hypot(s[0] - p[0], s[1] - p[1]) < 34 ? [s[0] + 12, s[1] + 12] : null;
}
// The small menu that appears when the mouse is over the camera.
function showCameraMenu(at) {
  const m = $("cam_menu");
  clearTimeout(cameraGone);
  if (at) {
    if (!cameraMenu) {
      const b = $("view"), key = objectState(selected("camera"));
      $("cam_here").classList.toggle("hidden", View.camera); $("cam_look").textContent = View.camera ? "Leave the camera" : "Look through it";
      $("cam_lock").classList.toggle("hidden", !View.camera); $("cam_lock").setAttribute("aria-pressed", View.lock);
      $("cam_key").textContent = key === "key" ? "◆ Remove keyframe" : "◇ Keyframe here";
      m.classList.remove("hidden");
      Object.assign(m.style, { left: clamp(at[0], 4, Math.max(4, b.clientWidth - m.offsetWidth - 4)) + "px", top: clamp(at[1], 4, Math.max(4, b.clientHeight - m.offsetHeight - 4)) + "px" });
    }
    cameraMenu = at;
  } else if (cameraMenu) cameraGone = setTimeout(() => { cameraMenu = null; m.classList.add("hidden"); }, 350);
}
function initCameraMenu() {
  const m = $("cam_menu"), done = fn => () => { fn(); cameraMenu = null; m.classList.add("hidden"); };
  m.onpointerenter = () => clearTimeout(cameraGone);
  m.onpointerleave = () => showCameraMenu(null);
  $("cam_here").onclick = done(cameraToView); $("cam_look").onclick = done(toggleCamera);
  $("cam_lock").onclick = done(() => { View.lock = !View.lock; refresh(); });
  $("cam_key").onclick = done(() => toggleObjectKey(selected("camera")));
}
// What lies under the mouse: the id of a light, the camera or a volume.
function pickObject(p, q, only) {
  let best = null, bd = 16;
  if (View.overlays && !only) {
    for (const l of scene().lights) { const s = q.point(transformOf({ o: l, value: "power" }).position); if (s) { const d = Math.hypot(s[0] - p[0], s[1] - p[1]); if (d < bd) { bd = d; best = l.id; } } }
    if (!View.camera) { const s = q.point(transformOf(selected("camera")).position); if (s && Math.hypot(s[0] - p[0], s[1] - p[1]) < bd) return "camera"; }
  }
  if (best) return best;
  let near = Infinity;
  const d = q.ray(p);
  for (const v of scene().volumes) {
    const b = S.bounds[v.id];
    if (!v.visible || !b) continue;
    // The box as three pairs of planes, in scene space.
    const c = corners(v, b, S.frame);
    let t0 = 0, t1 = Infinity;
    for (const k of [1, 2, 4]) {
      const u = sub(c[k], c[0]), l = dot(u, u), a = dot(sub(q.eye, c[0]), u) / l, m = dot(d, u) / l;
      if (Math.abs(m) < 1e-9) { if (a < 0 || a > 1) t1 = -1; continue; }
      const x = -a / m, y = (1 - a) / m;
      t0 = Math.max(t0, Math.min(x, y)); t1 = Math.min(t1, Math.max(x, y));
    }
    if (t1 >= t0 && t0 < near) { near = t0; best = v.id; }
  }
  return best;
}
// Draws what lies over the picture: grid, outlines, lights, camera and handles.
export function overlay() {
  const cv = $("over"), box = $("view"), W = box.clientWidth, H = box.clientHeight, dpr = window.devicePixelRatio || 1;
  if (!W || !S.doc) return;
  if (cv.width !== Math.round(W * dpr) || cv.height !== Math.round(H * dpr)) { cv.width = Math.round(W * dpr); cv.height = Math.round(H * dpr); }
  place();
  const g = cv.getContext("2d"), q = project(), r = q.r, surfaces = View.show !== "image";
  $("pic").classList.toggle("hidden", surfaces); $("solid").classList.toggle("hidden", !surfaces);
  if (surfaces) drawSolid(q, scene().volumes.filter(v => v.visible), { how: View.show, ...Hooks.brush() });
  g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, W, H);
  const line = (a, b) => { const s = q.segment(a, b); if (s) { g.moveTo(...s[0]); g.lineTo(...s[1]); } };
  const stroke = (c, w = 1) => { g.strokeStyle = c; g.lineWidth = w; g.stroke(); g.beginPath(); };
  const label = (t, x, y, c = "#aaa", font = "11px Ubuntu, sans-serif") => { g.font = font; g.fillStyle = c; g.fillText(t, x, y); };
  g.textBaseline = "alphabetic"; g.textAlign = "left"; g.beginPath();
  if (View.camera) {
    g.strokeStyle = View.lock ? "#7dff5a" : "#777"; g.strokeRect(r.x - 0.5, r.y - 0.5, r.w + 1, r.h + 1);
    label(`Camera ${Math.round(scene().output.width * scene().output.percent / 100)} × ${Math.round(scene().output.height * scene().output.percent / 100)}${View.lock ? ", follows the view" : ""}`, r.x, r.y - 6);
  }
  if (!View.overlays) return Hooks.draw(g, q, W, H);
  g.save();
  if (View.camera) { g.beginPath(); g.rect(r.x, r.y, r.w, r.h); g.clip(); g.beginPath(); }
  else {
    const step = 10 ** Math.max(-3, Math.floor(Math.log10(View.distance / 6))), c = View.target.map(x => Math.round(x / step) * step), e = 10 * step;
    for (let i = -10; i <= 10; i++) { line([c[0] + i * step, c[1] - e, 0], [c[0] + i * step, c[1] + e, 0]); line([c[0] - e, c[1] + i * step, 0], [c[0] + e, c[1] + i * step, 0]); }
    stroke("rgba(255,255,255,.07)");
    line([c[0] - e, 0, 0], [c[0] + e, 0, 0]); stroke("rgba(255,93,98,.35)");
    line([0, c[1] - e, 0], [0, c[1] + e, 0]); stroke("rgba(124,207,90,.35)");
  }
  for (const v of scene().volumes) {
    const on = S.selection === v.id;
    if (!v.visible || !S.bounds[v.id] || (View.camera && !on)) continue;
    const c = corners(v, S.bounds[v.id], S.frame);
    for (let i = 0; i < 8; i++) for (const b of [1, 2, 4]) if (!(i & b)) line(c[i], c[i | b]);
    stroke(on && !S.paint ? "rgba(125,255,90,.85)" : "rgba(255,255,255,.16)");
  }
  if (!S.paint) {
    for (const l of scene().lights) drawLight(l, S.selection === l.id);
    if (!View.camera) drawCamera(S.selection === "camera");
  }
  g.restore(); g.beginPath();
  drawGizmo();
  for (const { i, p } of navPoints(q)) {
    const n = navAt();
    if (i < 3) {
      g.moveTo(...n); g.lineTo(...p); stroke(COLORS[i], 2);
      g.fillStyle = COLORS[i]; g.arc(...p, 8, 0, 7); g.fill(); g.beginPath();
      g.textAlign = "center"; g.textBaseline = "middle"; label("XYZ"[i], p[0], p[1] + 0.5, "#111", "bold 10px Ubuntu, sans-serif"); g.textAlign = "left"; g.textBaseline = "alphabetic";
    } else { g.fillStyle = "#101410"; g.arc(...p, 6, 0, 7); g.fill(); stroke(COLORS[i - 3], 1.3); }
  }
  if (act && act.text) label(act.text, 14, H - 14, "#fff", "12px Ubuntu, sans-serif");
  Hooks.draw(g, q, W, H);

  function drawLight(l, on) {
    const t = transformOf({ o: l, value: "power" }), p = t.position, col = on ? "#7dff5a" : l.visible ? "rgba(225,225,225,.9)" : "rgba(130,130,130,.8)", u = q.unit(p), s = q.point(p);
    if (s) {
      g.fillStyle = `rgb(${l.color.map(x => Math.round(255 * Math.min(1, Math.max(0, x)) ** 0.45)).join()})`; g.arc(...s, 5, 0, 7); g.fill();
      for (let i = 0; i < 8; i++) { const a = i * Math.PI / 4; g.moveTo(s[0] + Math.cos(a) * 8, s[1] + Math.sin(a) * 8); g.lineTo(s[0] + Math.cos(a) * 11, s[1] + Math.sin(a) * 11); }
      stroke(col, 1.2);
    }
    const m = rotation(t.rotation), x = column(m, 0), y = column(m, 1), f = mul(column(m, 2), -1), at = (c, rad, a) => add(c, add(mul(x, Math.cos(a) * rad), mul(y, Math.sin(a) * rad)));
    const circle = (c, rad) => { for (let i = 0; i < 48; i++) line(at(c, rad, i / 24 * Math.PI), at(c, rad, (i + 1) / 24 * Math.PI)); };
    if (l.kind === "point") {
      if (on && s && l.radius > u * 6) { g.moveTo(s[0] + l.radius / u, s[1]); g.arc(...s, l.radius / u, 0, 7); }
      line(p, [p[0], p[1], 0]);
    } else if (l.kind === "spot") {
      const L = on ? Math.max(len(p) * 0.6, u * 60) : u * 60, half = Math.min(l.spotAngle, 175) * Math.PI / 360, end = add(p, mul(f, L));
      circle(end, L * Math.tan(half));
      if (on) circle(end, L * Math.tan(half * (1 - l.spotBlend)));
      for (let a = 0; a < 4; a++) line(p, at(end, L * Math.tan(half), a * Math.PI / 2));
    } else for (let i = 0; i < (on ? 5 : 1); i++) { const o = i ? at(p, u * 16, i * Math.PI / 2) : p; line(o, add(o, mul(f, u * 75))); }
    stroke(on ? "rgba(125,255,90,.85)" : "rgba(225,225,225,.4)");
  }
  function drawCamera(on) {
    const c = cameraNow(), t = c.transform, m = rotation(t.rotation), e = extent(c, scene().output.width, scene().output.height);
    const d = Math.min(1, q.unit(t.position) * 70) / Math.max(...e), at = (x, y) => add(t.position, apply(m, [x * e[0] * d, y * e[1] * d, -d])), k = [at(-1, -1), at(1, -1), at(1, 1), at(-1, 1)];
    k.forEach((p, i) => { line(t.position, p); line(p, k[(i + 1) % 4]); });
    line(at(-0.4, 1.12), at(0.4, 1.12)); line(at(0.4, 1.12), at(0, 1.5)); line(at(0, 1.5), at(-0.4, 1.12));
    stroke(on ? "#7dff5a" : "rgba(217,217,217,.75)", on ? 1.5 : 1);
    if (on && c.depthOfField) {
      const f = add(t.position, mul(column(m, 2), -c.focusDistance)), s = q.unit(f) * 14, x = mul(column(m, 0), s), y = mul(column(m, 1), s);
      line(t.position, f); line(sub(f, x), add(f, x)); line(sub(f, y), add(f, y)); stroke("rgba(80,200,200,.8)");
    }
  }
  function drawGizmo() {
    const z = gizmo(q), c = z && q.point(z.o);
    if (!c) return;
    const col = a => (act ? act.axis === a : hovered === a) ? "#fff" : COLORS[a];
    if (View.tool === "rotate") {
      for (let a = 0; a < 3; a++) { let pen = false; for (const [p, front] of ring(z, a, q)) { if (front) g[pen ? "lineTo" : "moveTo"](...p); pen = front; } stroke(col(a), 2); }
      return;
    }
    for (let a = 0; a < 3; a++) {
      const e = q.point(add(z.o, mul(AXES[a], z.r)));
      const l = e ? Math.hypot(e[0] - c[0], e[1] - c[1]) : 0;
      if (l < 12) continue;
      const d = [(e[0] - c[0]) / l, (e[1] - c[1]) / l];
      g.moveTo(c[0] + d[0] * 12, c[1] + d[1] * 12); g.lineTo(...e); stroke(col(a), 2);
      g.fillStyle = col(a);
      if (View.tool === "scale") g.fillRect(e[0] - 4.5, e[1] - 4.5, 9, 9);
      else { g.moveTo(e[0] + d[0] * 12, e[1] + d[1] * 12); g.lineTo(e[0] - d[1] * 5, e[1] + d[0] * 5); g.lineTo(e[0] + d[1] * 5, e[1] - d[0] * 5); g.fill(); g.beginPath(); }
    }
    g.arc(...c, 9, 0, 7); stroke(hovered === "free" ? "#fff" : "rgba(255,255,255,.8)", hovered === "free" ? 2 : 1.4);
  }
}

// ---------- moving things with the mouse ----------
function begin(kind, axis, modal) {
  const s = selected();
  if (!s || (kind === "scale" && s.kind !== "volume") || (s.kind === "camera" && View.camera)) return;
  remember();
  act = { kind, axis, modal, s, id: S.selection, start: structuredClone(transformOf(s)), from: [...mouse], typed: "", q: project(), before: JSON.stringify(s.o) };
  apply2();
}
// Moves, turns or scales the selected object with the mouse or a typed number.
function apply2() {
  const { kind, axis, start: t, q, from } = act, o = t.position, c = q.point(o) || from, typed = act.typed && act.typed !== "-" ? Number(act.typed) : null, free = axis === "free" || axis === null;
  const name = free ? "" : " along " + "XYZ"[axis];
  let change;
  if (kind === "move") {
    let d;
    if (free) { const u = q.unit(o); d = typed !== null ? [typed, 0, 0] : add(mul(column(q.m, 0), (mouse[0] - from[0]) * u), mul(column(q.m, 1), -(mouse[1] - from[1]) * u)); }
    else {
      const e = q.point(add(o, mul(AXES[axis], q.unit(o) * 50))) || [c[0] + 50, c[1]], dx = (e[0] - c[0]) / 50, dy = (e[1] - c[1]) / 50, l = Math.max(dx * dx + dy * dy, 0.02);
      d = mul(AXES[axis], typed !== null ? typed : ((mouse[0] - from[0]) * dx + (mouse[1] - from[1]) * dy) / l * q.unit(o));
    }
    change = { position: add(o, d).map(x => +x.toFixed(5)) };
    act.text = `Move${name}  ${d.map(x => num(x)).join(", ")}`;
  } else if (kind === "rotate") {
    const n = free ? unit(sub(q.eye, o)) : AXES[axis], turn = Math.atan2(mouse[1] - c[1], mouse[0] - c[0]) - Math.atan2(from[1] - c[1], from[0] - c[0]);
    act.angle = act.angle === undefined ? 0 : act.angle + Math.atan2(Math.sin(turn - act.was), Math.cos(turn - act.was)); act.was = turn;
    const a = typed !== null ? typed * Math.PI / 180 : -act.angle * Math.sign(dot(n, sub(q.eye, o)) || 1), k = Math.cos(a), s = Math.sin(a), v = 1 - k;
    const R = [[k + n[0] * n[0] * v, n[0] * n[1] * v - n[2] * s, n[0] * n[2] * v + n[1] * s], [n[1] * n[0] * v + n[2] * s, k + n[1] * n[1] * v, n[1] * n[2] * v - n[0] * s], [n[2] * n[0] * v - n[1] * s, n[2] * n[1] * v + n[0] * s, k + n[2] * n[2] * v]];
    change = { rotation: angles(times(R, rotation(t.rotation)), t.rotation).map(x => +x.toFixed(4)) };
    act.text = `Rotate${name}  ${num(a * 180 / Math.PI, 1)}°`;
  } else {
    const r0 = Math.max(Math.hypot(from[0] - c[0], from[1] - c[1]), 8), k = typed !== null ? typed : Math.hypot(mouse[0] - c[0], mouse[1] - c[1]) / r0;
    change = { scale: t.scale.map((x, i) => +(free || i === axis ? x * k : x).toFixed(5)) };
    act.text = `Scale${name}  ${num(k)}`;
  }
  if (act.modal) act.text += "     X Y Z limits the axis, type a number, Enter confirms, Esc cancels";
  setTransform(act.s, change);
  touch();
}
function end(keep) {
  if (!keep) Object.assign(act.s.o, JSON.parse(act.before));
  act = null;
  touch(true);
}
// Keys while an object is being moved, rotated or scaled.
export function viewModal(e) {
  if (!act) return false;
  const k = e.key.toLowerCase();
  if (k === "escape") end(false);
  else if (k === "enter" || k === " ") end(true);
  else if ("xyz".includes(k) && k.length === 1) { const a = "xyz".indexOf(k); act.axis = act.axis === a ? "free" : a; act.angle = undefined; apply2(); }
  else if (/^[\d.]$/.test(k)) { act.typed += k; apply2(); }
  else if (k === "-") { act.typed = act.typed.startsWith("-") ? act.typed.slice(1) : "-" + act.typed; apply2(); }
  else if (k === "backspace") { act.typed = act.typed.slice(0, -1); apply2(); }
  return true;
}
export const everythingInView = () => { const s = S.selection; S.selection = ""; frameSelected(); S.selection = s; };
function nextObject(by) {
  const all = [...scene().volumes.map(v => v.id), ...scene().lights.map(l => l.id), "camera", "environment"], i = all.indexOf(S.selection);
  S.selection = all[(i + by + all.length) % all.length] || all[0]; emit("select"); refresh(true);
}
provide("view", {
  move: () => begin("move", "free", true), rotate: () => begin("rotate", "free", true), scale: () => begin("scale", "free", true),
  key: () => { const s = selected(); if (s) toggleObjectKey(s); }, hide: () => { const s = selected(); if (s && s.kind !== "camera") edit(null, () => { s.o.visible = !s.o.visible; }, true); },
  focus: frameSelected, all: everythingInView, camera: toggleCamera, front: () => look(90, 0), side: () => look(90, 90), top: () => look(0, 0), cameraHere: cameraToView,
  outlines: () => { View.overlays = !View.overlays; refresh(); }, nextObject: () => nextObject(1), previousObject: () => nextObject(-1),
});
// Connects the view's mouse, wheel and buttons.
export function initViewport() {
  const cv = $("over"), at = e => { const r = cv.getBoundingClientRect(); mouse = [e.clientX - r.left, e.clientY - r.top]; };
  let drag = null;
  cv.oncontextmenu = e => e.preventDefault();
  cv.onpointerdown = e => {
    at(e); $("view").focus({ preventScroll: true });
    if (act) return end(e.button === 0);
    cv.setPointerCapture(e.pointerId);
    const q = project();
    if (e.button === 0 && View.overlays) {
      const n = navPoints(q).reverse().find(x => Math.hypot(x.p[0] - mouse[0], x.p[1] - mouse[1]) < 9);
      if (n) return look(...[[90, 90], [90, 180], [0, 0], [90, -90], [90, 0], [180, 0]][n.i]);
      const h = handleAt(mouse, q);
      if (h !== null) return begin(View.tool, h, false);
    }
    if (Hooks.down(e, mouse)) return;
    drag = { x: e.clientX, y: e.clientY, sx: e.clientX, sy: e.clientY, pan: e.button === 2 || e.shiftKey, moved: false, button: e.button === 0 && e.ctrlKey && MAC ? 2 : e.button };
  };
  cv.onpointermove = e => {
    at(e);
    if (Hooks.move(e, mouse)) return;
    if (act) return apply2();
    if (!drag) { const q = project(), h = handleAt(mouse, q); showCameraMenu(h === null ? overCamera(mouse, q) : null); if (h !== hovered) { hovered = h; overlay(); } return; }
    if (!drag.moved && Math.hypot(e.clientX - drag.sx, e.clientY - drag.sy) < 3) return;
    drag.moved = true;
    (drag.pan ? pan : orbit)(e.clientX - drag.x, e.clientY - drag.y);
    drag.x = e.clientX; drag.y = e.clientY;
  };
  cv.onpointerup = e => {
    at(e);
    if (Hooks.up(e, mouse)) return void (drag = null);
    if (act && !act.modal) end(true);
    if (drag && !drag.moved && drag.button === 2) emit("view-menu", { x: e.clientX, y: e.clientY, id: pickObject(mouse, project(), true) });
    if (drag && !drag.moved && drag.button === 0) { const id = pickObject(mouse, project()); if (id !== S.selection) { S.selection = id || ""; emit("select"); refresh(true); } }
    drag = null;
  };
  cv.onpointerleave = () => { showCameraMenu(null); Hooks.out(); };
  initCameraMenu();
  cv.onpointercancel = () => { drag = null; Hooks.cancel(); if (act) end(false); };
  cv.addEventListener("wheel", e => { e.preventDefault(); if (e.shiftKey) pan(-e.deltaX - e.deltaY * (e.deltaX ? 0 : 1), 0); else zoom(Math.exp(clamp(e.deltaY, -80, 80) * (e.ctrlKey ? 0.01 : 0.002) * pref("zoomSpeed") / 100)); }, { passive: false });
  new ResizeObserver(() => { last = ""; update(); }).observe($("view"));
  document.addEventListener("visibilitychange", () => { if (!document.hidden) { update(); frames(); } });
}
on("change", update);
on("loaded", () => { last = ""; need = Infinity; draftNumber++; const c = $("pic"); c.getContext("2d").clearRect(0, 0, c.width, c.height); S.draft = { path: "", key: "", busy: false, error: "" }; S.live = {}; frameWhenReady = !S.doc.view; View.overlays = pref("outlines"); View.show = "image"; });
on("restored", () => { last = ""; });
on("prefs", k => { if (!k || k === "outlines") { View.overlays = pref("outlines"); refresh(); } });
export { get, cross };
