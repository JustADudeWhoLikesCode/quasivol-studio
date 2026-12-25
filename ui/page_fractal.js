// The Fractal page: shape, language and animation.
import { home, pref, setPref } from "./prefs.js";
import { S, $, h, api, edit, touch, refresh, remember, tip, dialog, toast, complain, pick, num, bytes, duration, baseName, dirName, on, emit, bind, quietly } from "./core.js";
import { Panel, number, select, check, text, path, note, buttons, custom } from "./controls.js";
import { F, C, T, A, CHANNELS, SPEC, get, put, chanText, valueAt, isMoving, isAnim, errorOf, keyAt, toggleKey, bakeChannel, setValue, setText, setAnimated, round4, syncCurves, within, limitText, leavesLimits, hasMesh } from "./channels.js";
import { fractalSettings, contentKey, isBaked, fractalVolume, frameSoon, retryDraft } from "./viewport.js";
import { bakeCurve, curveText, tidy } from "./curves.js";
import { lookFrom } from "./sketch.js";
import { fitView } from "./graph.js";
import { editorOf, showEditor } from "./layout.js";
import { openGuide } from "./guide.js";
import { cleanRate } from "./time.js";

// A setting that can move: slider, number, a diamond for keyframes, and a
// button to type a formula instead.
const CURVE = '<svg viewBox="0 0 16 16" aria-hidden="true"><path d="M1.5 13C6 13 6 3 14.5 3"/></svg>';
function movingRow(key, more = {}) {
  const c = CHANNELS[key], id = "ch_" + key;
  const bar = h("input", { type: "range", min: c.min, max: c.max, step: c.step, "aria-label": c.label + " slider" }), box = h("input", { type: "number", step: "any", id }), dia = h("button", { type: "button", class: "dia" });
  const fx = h("button", { type: "button", class: "fx", title: "Type a formula, such as 2 + 10*t or 30*sin(tau*t)" }, "ƒ"), line = h("input", { type: "text", class: "formula hidden", spellcheck: false, "aria-label": c.label + " formula", placeholder: "2 + 10*t" }), bad = h("p", { class: "hint bad hidden" });
  const curve = h("button", { type: "button", class: "fx hidden", title: "Show this curve in the graph editor", "aria-label": "Show this curve in the graph editor", onclick: () => { A.ch = key; A.hidden.delete(key); showEditor("graph"); requestAnimationFrame(() => fitView()); } });
  curve.innerHTML = CURVE;
  let typing = false;
  let asked = null;
  const set = v => { asked = v; if (Number.isFinite(v)) edit("ch" + key, () => setValue(key, within(key, +v.toFixed(5)))); };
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
  const el = h("div", { class: "row chan" }, label, h("div", { class: "numrow" }, bar, box, h("span", { class: "unit" }, c.unit || ""), dia, fx, curve), line, bad);
  return { key, label: c.label, hint: c.hint, adv: c.adv, ...more, el, refresh() {
    const v = valueAt(key), moving = isMoving(key), formula = moving && !C()[key], e = errorOf(key), has = keyAt(key, S.frame);
    if (box !== document.activeElement) box.value = Number.isFinite(v) ? round4(v) : "";
    if (bar !== document.activeElement) bar.value = Number.isFinite(v) ? v : 0;
    box.disabled = bar.disabled = formula || !!e;
    box.classList.toggle("moving", !!(moving && !formula)); box.classList.toggle("onkey", !!has); box.classList.toggle("byformula", formula);
    dia.textContent = formula ? "⇢◆" : has ? "◆" : "◇"; dia.classList.toggle("has", !!has);
    const does = formula ? "Turn the formula into keyframes" : has ? "Remove the keyframe at this frame" : "Add a keyframe at this frame, so that the value can move";
    dia.setAttribute("aria-label", does); tip(dia, does);
    curve.classList.toggle("hidden", !(moving && isAnim()));
    const open = typing || formula || !!e;
    line.classList.toggle("hidden", !open); fx.classList.toggle("on", open);
    if (line !== document.activeElement) line.value = chanText(key);
    const far = e ? null : leavesLimits(key), says = e || (far ? `${limitText(key)} It is ${round4(far.value)}${moving && isAnim() ? ` at frame ${far.frame}` : ""}.` : "");
    bad.textContent = says; bad.classList.toggle("hidden", !says);
    label.classList.toggle("active", A.ch === key && isAnim());
  } };
}
export const P = key => ({ names: "settings." + key, get: () => get(key), set: v => edit("p" + key, () => { put(key, v); syncCurves(); }), about: SPEC[key]?.help });
const LANG = { cpp: "C++", python: "Python", lean: "Lean" };
export const custom_ = () => get("engine") !== "cpp" || !!get("kernel");

// The same setting as a plain number, for the defaults of new projects.
const still = (key, more = {}) => { const c = CHANNELS[key]; return number({ label: c.label, min: c.min, max: c.max, step: c.step, unit: c.unit, adv: c.adv, hint: c.hint, ...more, get: () => +get(key), set: v => edit(null, () => put(key, String(within(key, v)))) }); };
export const channelRow = defaults => (defaults ? still : movingRow);

// ---------- formulas in files ----------
// Values a formula looks good with, as long as nothing was changed by hand. Those of the one before go back.
export function suggest(path, best = own().find(k => k.path === path)?.suggested || {}) {
  const before = S.suggested || {};
  for (const k of new Set([...Object.keys(before), ...Object.keys(best)])) if (SPEC[k] && !isMoving(k) && [SPEC[k].default, String(before[k])].includes(String(get(k)))) put(k, k in best ? String(best[k]) : "");
  S.suggested = best;
}
// Which settings a formula reads. They reach it by name, so its text tells.
const texts = new Map();
export const forgetText = path => texts.delete(path);
export const kernelPath = () => get("kernel") || own().find(k => /^mandelbulb\./i.test(k.name))?.path;
function kernelText() {
  const path = kernelPath();
  if (!path) return "";
  if (!texts.has(path)) { texts.set(path, ""); api("kernel", { do: "read", path }).then(k => { texts.set(path, k.text); refresh(); }, () => {}); }
  return texts.get(path);
}
const NAMED = { iterations: /iterations|max_?steps/i, julia_x: /julia_?x/i, julia_y: /julia_?y/i, julia_z: /julia_?z/i, julia_mix: /julia_?mix/i, power: /power/i, phi_phase: /phi_?phase/i, theta_phase: /theta_?phase/i, bailout: /bailout/i };
const LOOP = ["iterations", "bailout", "julia_x", "julia_y", "julia_z", "julia_mix"];  // read by escape_time() in Python
export function reads(key) {
  const text = custom_() ? kernelText() : "";
  if (!text || !NAMED[key] || isMoving(key)) return true;
  const loop = get("engine") === "python" && /\bescape_time\(/.test(text), has = k => NAMED[k].test(text) || (loop && LOOP.includes(k));
  // With a blend, the three Julia numbers only count once it is above 0.
  if (/^julia_[xyz]$/.test(key) && has("julia_mix")) return get("julia") || isMoving("julia_mix") || valueAt("julia_mix") > 0;
  return has(key);
}
const unread = () => ["power", "iterations", "phi_phase", "theta_phase", "bailout"].filter(k => !reads(k)).map(k => CHANNELS[k].label);
const own = () => S.hello.kernels.filter(k => k.language === get("engine"));
let asking = false;
export async function askKernel(r) {
  if (asking) return false;
  asking = true;
  const area = h("textarea", { class: "code", readOnly: true, value: r.text, "aria-label": "Formula" });
  const yes = await dialog("Run this formula?", [h("p", {}, `“${baseName(r.path)}” is a ${LANG[r.engine] || ""} program that came with a project or was changed outside this app. It can do anything you can do on this computer. Run it only if you trust where it comes from.`), area], [["Don't run", false, "primary"], ["I trust it, run it", true]], { wide: true });
  asking = false;
  if (!yes) return false;
  try { await api("kernel", { do: "trust", path: r.path, text: r.text }); retryDraft(); return true; } catch (e) { complain(e); return false; }
}
on("ask-kernel", askKernel);

// ---------- cube ----------
const near = (a, b) => a.every((x, i) => Math.abs(x - b[i]) < 1e-6);
// Rotation goes into the fractal and is baked; position and scale place the volume.
export function applyCube(d) {
  const p = d.placement, kinds = ["location", "rotation", "scale"], vec = a => Array.isArray(a) && a.length === 3 && a.every(Number.isFinite);
  if (!p || !kinds.every(k => vec(p[k]))) throw new Error("It has no position, rotation and scale.");
  const keys = (p.keys || []).filter(k => Number.isFinite(k.frame) && kinds.every(n => vec(k[n]))).sort((a, b) => a.frame - b.frame), moves = keys.length > 1;
  edit(null, () => {
    if (moves && !isAnim()) { F().animated = true; T().start = Math.ceil(keys[0].frame); T().end = Math.floor(keys[keys.length - 1].frame); if (p.fps > 0) T().fps = cleanRate(p.fps); }
    ["rotation_x", "rotation_y", "rotation_z"].forEach((key, i) => {
      delete C()[key];
      if (moves && keys.some(k => Math.abs(k.rotation[i] - keys[0].rotation[i]) > 1e-6)) {
        const at = f => { let n = keys.findIndex(k => k.frame >= f); if (n < 0) n = keys.length - 1; const z = keys[n], y = keys[n - 1]; return !y || z.frame <= f ? z.rotation[i] : y.rotation[i] + (z.rotation[i] - y.rotation[i]) * (f - y.frame) / (z.frame - y.frame); };
        C()[key] = bakeCurve(at, Math.ceil(keys[0].frame), Math.floor(keys[keys.length - 1].frame));
        put(key, curveText(C()[key]));
      } else put(key, tidy(moves ? keys[0].rotation[i] : p.rotation[i], 4));
    });
    const v = fractalVolume();
    if (v) {
      v.transform = { position: [...p.location], rotation: [0, 0, 0], scale: [...p.scale] };
      v.origin = [0, 0, 0]; v.undoBakedRotation = false;
      const still = !moves || keys.every(k => near(k.location, keys[0].location) && near(k.scale, keys[0].scale));
      // While it rests, the first and last frame are enough.
      v.keys = still ? [] : keys.filter((k, i) => !(keys[i - 1] && keys[i + 1] && kinds.every(n => n === "rotation" || (near(k[n], keys[i - 1][n]) && near(k[n], keys[i + 1][n]))))).map(k => ({ frame: Math.round(k.frame), transform: { position: [...k.location], rotation: [0, 0, 0], scale: [...k.scale] }, value: 0 }));
      if (v.keys.length) T().interpolation = "linear";
    }
    F().cube = { file: p.blend || p.file || "", object: p.object || "" };
    syncCurves();
  }, true);
  emit("open-panel", "Rotation and cube");
  if (moves) requestAnimationFrame(() => requestAnimationFrame(() => fitView()));
  frameSoon();
  toast(`Read “${p.object || "the cube"}”: its rotation is baked into the fractal, its position and scale place the volume in the scene.${moves ? " It moves, so these are keyframes now." : ""}`, "good");
  for (const n of d.notes || []) toast(n);
}
export async function importCube(file) {
  try {
    file ||= await pick({ title: "Choose a file with a cube", types: ["blend", "ma", "config"], start: S.path ? dirName(S.path) : home() });
    if (!file) return;
    toast("Reading the cube…");
    let d = await api("cube", { path: file });
    if ((d.objects || []).length > 1) {
      const s = h("select", { "aria-label": "Object" }, d.objects.map(n => new Option(n, n, false, n === d.placement.object)));
      const name = await dialog("Which object?", [h("p", { class: "note" }, "This file has several objects."), s], [["Cancel", undefined], ["Use it", () => s.value, "primary"]]);
      if (!name) return;
      if (name !== d.placement.object) d = await api("cube", { path: file, object: name });
    }
    applyCube(d);
  } catch (e) { complain(e); }
}

// ---------- Fractalize: a mesh as the shape ----------
const DIRECT = ["obj", "stl", "ply", "gltf", "glb"], BLENDER = ["blend", "fbx", "abc", "usd", "usda", "usdc", "usdz", "dae"];
const readers = new Map();
on("job-end", j => {
  if (j.kind !== "mesh") return;
  const f = readers.get(j.id);
  readers.delete(j.id);
  if (j.state === "done") api("forget", { id: j.id }).catch(() => {});
  f?.(j);
});
// Reads a file or a folder of numbered files; asks which object if there are several.
export async function importMesh({ file, folder, again } = {}) {
  try {
    const at = S.project, old = F().mesh || {}, start = old.file ? dirName(old.file) : S.path ? dirName(S.path) : home();
    file ||= again ? old.file : folder ? await pick({ mode: "folder", title: "Choose the folder with one mesh file for every frame", start }) : await pick({ title: "Choose a mesh, or a .blend file", types: [...DIRECT, ...BLENDER, "qvmesh"], start });
    if (!file) return;
    if (BLENDER.includes(file.split(".").pop().toLowerCase())) toast("Looking inside with Blender…");
    let d = await api("mesh", { path: file }), object = "";
    if (d.objects) {
      const seen = d.objects.filter(o => !o.hidden), names = d.objects.map(o => o.name);
      object = names.includes(old.object) && old.file === file ? old.object : (seen.find(o => o.name === d.active) || seen[0] || d.objects[0]).name;
      if (names.length > 1 && !again) {
        const s = h("select", { "aria-label": "Object" }, [...d.objects.map(o => [o.name, o.name + (o.hidden ? " (hidden in renders)" : "")]), ...(seen.length > 1 ? [["", "All that are shown in renders"]] : [])].map(([v, t]) => new Option(t, v, false, v === object)));
        const yes = await dialog("Which object?", [h("p", { class: "note" }, `${baseName(file)} has ${names.length} objects. Its modifiers and its movement are included.`), s], [["Cancel", undefined], ["Fractalize it", true, "primary"]]);
        if (!yes) return;
        object = s.value;
      }
      d = await api("mesh", { path: file, object });
      if (d.job) {
        const j = await new Promise(done => readers.set(d.job, done));
        if (j.state !== "done") return;  // its card says why
        d = j.result;
      }
    }
    if (at === S.project) applyMesh(d, file, object);
  } catch (e) { complain(e); }
}
function applyMesh(d, file, object) {
  const before = F().mesh, same = hasMesh() && before?.file === file && before.object === object, moves = d.frames > 1;
  // The range follows the mesh, unless it was set by hand.
  const follow = !isAnim() || (before && T().start === 1 && T().end === before.frames);
  edit(null, () => {
    put("mesh", d.mesh);
    if (!F().settings.relief) chooseRelief("newton");
    if (get("relief_layout") === "uv" && !d.uv) put("relief_layout", "");
    F().mesh = { file, object, frames: d.frames, triangles: d.triangles, follows: d.follows, uv: !!d.uv };
    if (moves && follow) { F().animated = true; T().start = 1; T().end = d.frames; if (d.fps > 0) T().fps = cleanRate(d.fps); S.frame = 1; }
    else if (!moves && follow && before?.frames > 1) setAnimated(false);
    syncCurves();
  }, true);
  emit("open-panel", "Fractalize a mesh");
  if (!same) frameSoon(moves ? d.room : null);
  retryDraft();
  toast(same ? "Read the mesh again." : moves ? `The mesh has ${d.frames} frames, and the fractal moves with it. Press Space to play.` : "A fractal lies around the mesh now. Height says how far it stands out.", "good");
}
const removeMesh = () => edit(null, () => { put("mesh", ""); delete F().mesh; syncCurves(); }, true);
const used = () => !!S.scope || wraps();
// The flat fractals, and the numbers each looks good with: power, form X, form Y.
const RELIEFS = [["newton", "Newton", { relief_power: 3 }], ["rings", "Sierpinski carpet", { relief_power: 2, relief_julia_x: -0.0625, relief_julia_y: 0, relief_repeat: 1, relief_x: 0.5 }], ["julia", "Julia set", { relief_power: 2, relief_julia_x: -0.75, relief_julia_y: 0.11, relief_width: 0.03 }],
  ["mandelbrot", "Mandelbrot set", { relief_power: 2, relief_repeat: 1 }], ["burning_ship", "Burning ship", { relief_power: 2, relief_repeat: 1 }], ["tricorn", "Tricorn", { relief_power: 2 }], ["formula", "Your formula or code", {}], ["none", "None", {}]];
const TUNED = ["relief_power", "relief_julia_x", "relief_julia_y", "relief_repeat", "relief_x", "relief_width"];
function chooseRelief(kind) {
  const n = RELIEFS.find(r => r[0] === kind)[2];
  put("relief", kind);
  for (const k of TUNED) if (!CHANNELS[k] || !isMoving(k)) put(k, k in n ? String(n[k]) : "");
}
// Projects from before the relief: the formula they used becomes it, and a sponge becomes the holes.
const OLD = ["mesh_style", "mesh_layout", "mesh_levels", "roughness", "growth", "detail_size", "spiral"];
export function renewMesh(f) {
  const s = f.settings, had = s.mesh && !s.relief;
  if (had) {
    const style = s.mesh_style || "wrap", size = +s.detail_size || 0.5;
    if (style === "sponge") Object.assign(s, { relief: "none", holes: "even" });
    else if (style === "copies") Object.assign(s, { relief: "mandelbrot", relief_power: "2", relief_layout: "separate" });
    else Object.assign(s, { relief: "formula", relief_layout: "separate", relief_number: String(Math.min(300, Math.max(6, Math.round(8 / size ** 2)))) });
    if (+s.growth < -0.2) s.relief_side = "press";
  }
  for (const k of OLD) { delete s[k]; if (f.curves) delete f.curves[k]; }
  return !!had;
}
// Does the formula of the Shape panel count?
export const wraps = () => !hasMesh() || get("relief") === "formula";
function meshPanel(defaults) {
  const channel = channelRow(defaults), on_ = () => defaults || hasMesh(), relief = () => on_() && get("relief") !== "none", built = () => relief() && get("relief") !== "formula";
  const laid = k => relief() && get("relief_layout") === k, holes = () => on_() && get("holes") !== "none", formed = () => built() && ["julia", "rings"].includes(get("relief"));
  const about = () => { const m = F().mesh || {}; return [m.object || "", baseName(m.file || get("mesh")), m.frames > 1 ? `${m.frames} frames` : "", m.triangles ? `${m.triangles.toLocaleString()} triangles` : ""].filter(Boolean).join(" · "); };
  return new Panel("Fractalize a mesh", [
    !defaults && note("Lays flat fractals on a mesh as a relief, and cuts the holes of Sierpinski triangles. The mesh keeps its form, and if it moves, the fractal moves with it.", { when: () => !hasMesh() }),
    !defaults && note(about, { when: hasMesh }),
    !defaults && buttons([{ label: "Choose a mesh…", do: () => importMesh() }, { label: "Choose a folder of frames…", do: () => importMesh({ folder: true }) }]),
    !defaults && buttons([{ label: "Read it again", when: () => !!F().mesh?.file && /[\\/]/.test(F().mesh.file), do: () => importMesh({ again: true }) }, { label: "Remove the mesh", do: removeMesh }], { when: hasMesh }),
    select({ label: "Relief", when: on_, options: RELIEFS, ...P("relief"), set: v => edit(null, () => { chooseRelief(v); syncCurves(); }) }),
    select({ label: "Placed", when: relief, options: [["whole", "Seamless, all around"], ["separate", "Many, side by side"], ["uv", "One, by the mesh's UV map"]], ...P("relief_layout") }),
    !defaults && note("This mesh has no UV map. Unwrap it in Blender or Maya and export it with its UVs, or choose another place.", { when: () => hasMesh() && laid("uv") && F().mesh?.uv === false }),
    channel("freedom", { when: relief }),
    number({ label: "Repeated around", min: 1, max: 8, hardMax: 16, step: 1, whole: true, when: () => laid("whole"), ...P("relief_repeat") }),
    channel("relief_number", { when: () => laid("separate") }), channel("relief_size", { when: () => laid("separate") }),
    channel("relief_width", { when: () => relief() && get("relief_profile") !== "pattern" }),
    channel("relief_power", { when: built }), channel("relief_julia_x", { when: formed }), channel("relief_julia_y", { when: formed }),
    select({ label: "Direction", when: relief, options: [["raise", "Stands out"], ["press", "Cut in"], ["both", "Both"]], ...P("relief_side") }),
    select({ label: "Height follows", adv: true, when: relief, options: [["slopes", "Slopes"], ["terraces", "Terraces"], ["pattern", "The color pattern"]], ...P("relief_profile") }),
    channel("relief_steps", { adv: true, when: () => relief() && get("relief_profile") === "terraces" }),
    channel("relief_iterations", { when: built }), channel("relief_zoom", { when: relief }), channel("relief_x", { when: relief }), channel("relief_y", { when: relief }), channel("relief_turn", { when: relief }),
    channel("relief_vary", { when: () => laid("separate") }),
    check({ label: "Each in another direction", adv: true, when: () => laid("separate"), ...P("relief_turned") }),
    number({ label: "Arrangement", min: 1, max: 50, hardMax: 1e6, step: 1, whole: true, slider: false, adv: true, when: () => laid("separate"), ...P("relief_seed") }),
    channel("relief_seam", { when: () => laid("uv") }),
    channel("mesh_limit", { when: relief }),
    select({ label: "Holes", when: on_, options: [["none", "None"], ["even", "Sierpinski triangles, spread evenly"], ["faces", "One in every triangle of the mesh"]], ...P("holes") }),
    number({ label: "Triangles with holes", min: 4, max: 400, hardMax: 20000, step: 1, whole: true, when: () => on_() && get("holes") === "even", ...P("hole_number") }),
    channel("hole_levels", { when: holes }), channel("hole_depth", { when: holes }), channel("hole_size", { when: holes }),
    check({ label: "Hollow, to look through", when: holes, ...P("hole_hollow") }),
    check({ label: "Protect thin parts", adv: true, when: relief, ...P("protect_thin") }),
    !defaults && text({ label: "Frame of the mesh", adv: true, when: () => hasMesh() && F().mesh?.frames > 1, placeholder: "frame", ...P("mesh_frame") }),
    !defaults && select({ label: "After its last frame", adv: true, when: () => hasMesh() && F().mesh?.frames > 1, options: [["hold", "Stay there"], ["repeat", "Start again"]], ...P("mesh_after") }),
    !defaults && number({ label: "Pattern made for frame", min: 1, slider: false, step: 1, whole: true, adv: true, when: () => hasMesh() && F().mesh?.frames > 1, ...P("mesh_rest") }),
    select({ label: "Inside", adv: true, when: on_, options: [["auto", "Automatic"], ["solid", "Filled, also with holes"], ["sheet", "Only the surface"]], ...P("mesh_fill") }),
    number({ label: "Thickness of the surface", min: 0.1, max: 10, hardMax: 50, step: 0.1, unit: "%", adv: true, when: () => on_() && get("mesh_fill") !== "solid", ...P("mesh_thickness") }),
    select({ label: "Up in the file", adv: true, when: on_, options: [["auto", "Automatic"], ["y", "Y"], ["z", "Z"]], ...P("mesh_up") }),
    check({ label: "Fit to the usual size", adv: true, when: on_, ...P("mesh_fit") }),
  ]);
}

// defaults: for the settings panel, without the parts that need a project.
// Which program calculates, or what is missing.
export const toolNote = o => note(() => { const e = get("engine"), t = S.hello.tools[e]; return !custom_() ? "" : t ? `Uses ${t}. ${e === "python" ? "Python needs NumPy and is slower than C++." : e === "lean" ? "Compiled the first time, then reused." : "Compiled the first time, then reused."}` : { python: "Python 3 wasn't found. Install it from python.org, with NumPy.", cpp: "No C++ compiler was found. Install Clang or GCC.", lean: "Lean wasn't found. Install it with elan (see lean-lang.org)." }[e]; }, o);
export function fractalPanels(defaults) {
  const channel = channelRow(defaults);
  const julia = () => get("julia") || (chanText("julia_mix") !== "0" && F().settings.julia_mix);
  return [
    new Panel("Shape", [
      select({ label: "Fractal", options: [["bulb", "Mandelbulb"], ["julia", "Julia set"]], when: () => !custom_() && wraps(), get: () => julia() ? "julia" : "bulb", set: v => edit(null, () => { put("julia", v === "julia"); put("julia_mix", ""); syncCurves(); }) }),
      channel("power", { when: () => wraps() && reads("power") }), channel("iterations", { when: () => wraps() && reads("iterations") }),
      channel("julia_mix", { adv: () => !custom_(), when: () => wraps() && reads("julia_mix") }),
      ...["julia_x", "julia_y", "julia_z"].map(k => channel(k, { when: () => wraps() && (custom_() ? reads(k) : julia()) })),
      channel("phi_phase", { when: () => wraps() && reads("phi_phase") }), channel("theta_phase", { when: () => wraps() && reads("theta_phase") }), channel("bailout", { when: () => wraps() && reads("bailout") }),
      note(() => `This formula doesn't use ${unread().join(", ")}.`, { when: () => custom_() && wraps() && unread().length }),
      select({ label: "Angle formula", options: [["standard", "Standard (from the pole)"], ["latitude", "Latitude (from the equator)"]], adv: true, when: wraps, ...P("formula") }),
    ], { when: () => !!defaults || wraps() }),
    meshPanel(defaults),
    new Panel("Calculated with", [
      select({ label: "Language", options: [["cpp", "C++ (built in, fastest)"], ["python", "Python"], ["lean", "Lean 4"]], when: used, get: () => get("engine"), set: v => edit(null, () => { put("engine", v); put("kernel", ""); put("kernel_tool", ""); suggest(""); }) }),
      select({ label: "Formula", when: used, options: () => [...(get("engine") === "cpp" ? [["", "Built in"]] : []), ...own().map(k => [get("engine") !== "cpp" && /^mandelbulb\./i.test(k.name) ? "" : k.path, k.name.replace(/\.\w+$/, "").replace(/_/g, " ") + (get("engine") === "cpp" ? " (compiled from a file)" : "")]), ...(get("kernel") && !own().some(k => k.path === get("kernel")) ? [[get("kernel"), baseName(get("kernel"))]] : [])], get: () => get("kernel"), set: v => edit(null, () => {
        put("kernel", v); suggest(v);
      }) }),
      !defaults && buttons([{ label: "Edit the code…", when: custom_, do: () => emit("edit-formula") },
        { label: "Open a file…", do: async () => { const e = { python: "py", cpp: "cpp", lean: "lean" }[get("engine")], p = await pick({ title: "Choose a formula", types: [e], start: get("kernel") ? dirName(get("kernel")) : home() }); if (p) edit(null, () => put("kernel", p)); } }], { when: used }),
      toolNote({ when: () => custom_() && used() }),
      !defaults && path({ label: "Program to use", adv: true, when: () => custom_() && used(), placeholder: "Found automatically", ...P("kernel_tool") }),
    ], { when: () => !!defaults || wraps() }),
    !defaults && new Panel("Rotation and cube", [
      channel("rotation_x"), channel("rotation_y"), channel("rotation_z"),
      buttons([{ label: "Read a cube from Blender or Maya…", do: () => importCube() }, { label: "Reset", do: () => edit(null, () => { for (const k of ["rotation_x", "rotation_y", "rotation_z"]) { delete C()[k]; put(k, ""); } const v = fractalVolume(); if (v) { v.transform = { position: [0, 0, 0], rotation: [0, 0, 0], scale: [1, 1, 1] }; v.keys = []; } syncCurves(); }, true) }]),
    ], { help: "This rotation is baked into the volume. A cube's position and scale are not baked: they place the volume on the Scene page.", open: false }),
    !defaults && new Panel("Animation", [
      check({ label: "Animate the fractal", get: isAnim, set: v => edit(null, () => setAnimated(v), true) }),
      buttons([{ label: "Open the graph editor", do: () => showEditor("graph"), when: () => editorOf() !== "graph" }]),
      note("Pick a frame, change a value, and press its ◇. Values can also be formulas: t runs from 0 to 1, time is in seconds.", { when: isAnim }),
    ]),
  ].filter(Boolean);
}
