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
const custom_ = () => get("engine") !== "cpp" || !!get("kernel");

// The same setting as a plain number, for the defaults of new projects.
const still = (key, more = {}) => { const c = CHANNELS[key]; return number({ label: c.label, min: c.min, max: c.max, step: c.step, unit: c.unit, adv: c.adv, hint: c.hint, ...more, get: () => +get(key), set: v => edit(null, () => put(key, String(within(key, v)))) }); };
export const channelRow = defaults => (defaults ? still : movingRow);
export function startRows() {
  const t = (k, o) => number({ slider: false, step: 1, whole: true, ...o, get: () => T()[k], set: v => edit(null, () => { T()[k] = v; if (T().end < T().start) T()[k === "start" ? "end" : "start"] = v; }) });
  return [new Panel("Time", [check({ label: "Start with an animated fractal", get: isAnim, set: v => edit(null, () => { setAnimated(v); }) }), t("fps", { label: "Frames per second", min: 1, max: 240 }), t("start", { label: "First frame", min: -100000 }), t("end", { label: "Last frame", min: -100000 })])];
}

// ---------- formulas in files ----------
// Values a formula looks good with, as long as nothing was changed by hand. Those of the one before go back.
function suggest(path) {
  const best = own().find(k => k.path === path)?.suggested || {}, before = S.suggested || {};
  for (const k of new Set([...Object.keys(before), ...Object.keys(best)])) if (SPEC[k] && !isMoving(k) && [SPEC[k].default, String(before[k])].includes(String(get(k)))) put(k, k in best ? String(best[k]) : "");
  S.suggested = best;
}
// Which settings a formula reads. They reach it by name, so its text tells.
const texts = new Map();
const kernelPath = () => get("kernel") || own().find(k => /^mandelbulb\./i.test(k.name))?.path;
function kernelText() {
  const path = kernelPath();
  if (!path) return "";
  if (!texts.has(path)) { texts.set(path, ""); api("kernel", { do: "read", path }).then(k => { texts.set(path, k.text); refresh(); }, () => {}); }
  return texts.get(path);
}
const NAMED = { iterations: /iterations|max_?steps/i, julia_x: /julia_?x/i, julia_y: /julia_?y/i, julia_z: /julia_?z/i, julia_mix: /julia_?mix/i, power: /power/i, phi_phase: /phi_?phase/i, theta_phase: /theta_?phase/i, bailout: /bailout/i };
const LOOP = ["iterations", "bailout", "julia_x", "julia_y", "julia_z", "julia_mix"];  // read by escape_time() in Python
function reads(key) {
  const text = custom_() ? kernelText() : "";
  if (!text || !NAMED[key] || isMoving(key)) return true;
  const loop = get("engine") === "python" && /\bescape_time\(/.test(text), has = k => NAMED[k].test(text) || (loop && LOOP.includes(k));
  // With a blend, the three Julia numbers only count once it is above 0.
  if (/^julia_[xyz]$/.test(key) && has("julia_mix")) return get("julia") || isMoving("julia_mix") || valueAt("julia_mix") > 0;
  return has(key);
}
const unread = () => ["power", "iterations", "phi_phase", "theta_phase", "bailout"].filter(k => !reads(k)).map(k => CHANNELS[k].label);
const own = () => S.hello.kernels.filter(k => k.language === get("engine"));
export const editFormula = () => editKernel(get("kernel") || own().find(k => /^mandelbulb\./i.test(k.name)).path);
on("edit-formula", editFormula);
async function editKernel(path, fresh) {
  try {
    const k = await api("kernel", { do: "read", path }), lang = get("engine"), ext = { python: "py", cpp: "cpp", lean: "lean" }[lang];
    const area = h("textarea", { class: "code", spellcheck: false, value: k.text, "aria-label": "Formula" });
    area.onkeydown = e => { if (e.key === "Tab" && !e.shiftKey) { e.preventDefault(); area.setRangeText("    ", area.selectionStart, area.selectionEnd, "end"); } e.stopPropagation(); };
    const say = k.bundled ? "This is one of the included formulas. Change it and save it as your own." : path;
    // Opens at the mistake, if there is one.
    const wrong = S.draft.error?.startsWith(`The formula ${baseName(path)}`) ? S.draft.error.split("\n")[0] : "", at = +(/ line (\d+)/i.exec(wrong)?.[1] || 0), lines = area.value.split("\n");
    requestAnimationFrame(() => {
      const from = lines.slice(0, Math.max(0, at - 1)).join("\n").length + (at > 1 ? 1 : 0);
      if (at) area.focus();
      area.setSelectionRange(from, at ? from + (lines[at - 1] || "").length : 0);
      area.scrollTop = at ? (at - 4) * area.scrollHeight / lines.length : 0;
    });
    const go = await dialog(fresh ? "New formula" : baseName(path), [h("p", { class: "note" }, say, " ", h("br"), "It runs as a program on this computer, with your permissions. "), h("button", { type: "button", class: "link", title: "Opens the guide's page about formulas.", onclick: () => openGuide("KERNELS.md") }, "How a formula works"), wrong ? h("p", { class: "note bad" }, wrong) : null, area],
      [["Cancel", undefined], ["Save as…", "as", k.bundled ? "primary" : ""], ...(k.bundled ? [] : [["Save", "save", "primary"]])], { wide: true });
    if (!go) return;
    let to = path;
    if (go === "as") to = await pick({ mode: "save", title: "Save the formula", types: [ext], name: baseName(path).replace(/\.\w+$/, "") + (k.bundled ? "_mine." : "_copy.") + ext, start: S.path ? dirName(S.path) : home() });
    if (!to) return;
    if (!to.toLowerCase().endsWith("." + ext)) to += "." + ext;
    const r = await api("kernel", { do: "save", path: to, text: area.value }); texts.delete(to);
    edit(null, () => put("kernel", r.path));
    retryDraft();
  } catch (e) { complain(e); }
}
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
    if (moves && !isAnim()) { F().animated = true; T().start = Math.ceil(keys[0].frame); T().end = Math.floor(keys[keys.length - 1].frame); if (p.fps > 0) T().fps = Math.round(p.fps); }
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
    F().mesh = { file, object, frames: d.frames, triangles: d.triangles, follows: d.follows };
    if (moves && follow) { F().animated = true; T().start = 1; T().end = d.frames; if (d.fps > 0) T().fps = Math.max(1, Math.round(d.fps)); S.frame = 1; }
    else if (!moves && follow && before?.frames > 1) setAnimated(false);
    syncCurves();
  }, true);
  emit("open-panel", "Fractalize a mesh");
  if (!same) frameSoon(moves ? d.room : null);
  retryDraft();
  toast(same ? "Read the mesh again." : moves ? `The mesh has ${d.frames} frames, and the fractal moves with it. Press Space to play.` : "The mesh is now the shape of the fractal. Freedom says how far it may change.", "good");
}
const removeMesh = () => edit(null, () => { put("mesh", ""); delete F().mesh; syncCurves(); }, true);
const used = () => !!S.scope || wraps();
const style = () => get("mesh_style"), wraps = () => !hasMesh() || style() === "wrap";
function meshPanel(defaults) {
  const channel = channelRow(defaults), on_ = () => defaults || hasMesh(), wrap = () => on_() && style() === "wrap", other = () => on_() && style() !== "wrap";
  const about = () => { const m = F().mesh || {}; return [m.object || "", baseName(m.file || get("mesh")), m.frames > 1 ? `${m.frames} frames` : "", m.triangles ? `${m.triangles.toLocaleString()} triangles` : ""].filter(Boolean).join(" · "); };
  return new Panel("Fractalize a mesh", [
    !defaults && note("Turns a mesh into a fractal that keeps its form. If the mesh moves, the fractal moves with it.", { when: () => !hasMesh() }),
    !defaults && note(about, { when: hasMesh }),
    !defaults && buttons([{ label: "Choose a mesh…", do: () => importMesh() }, { label: "Choose a folder of frames…", do: () => importMesh({ folder: true }) }]),
    !defaults && buttons([{ label: "Read it again", when: () => !!F().mesh?.file && /[\\/]/.test(F().mesh.file), do: () => importMesh({ again: true }) }, { label: "Remove the mesh", do: removeMesh }], { when: hasMesh }),
    channel("freedom", { when: on_ }),
    select({ label: "Style", when: on_, options: [["wrap", "Fractal skin"], ["copies", "Small copies of itself"], ["sponge", "Sponge (square holes)"]], ...P("mesh_style") }),
    select({ label: "Pattern", when: wrap, options: [["even", "All over the surface"], ["around", "Once around the middle"]], ...P("mesh_layout") }),
    channel("detail_size", { when: on_ }),
    channel("mesh_levels", { when: other }),
    channel("growth", { adv: true, when: on_ }),
    channel("roughness", { adv: true, when: other }),
    channel("spiral", { adv: true, when: () => wrap() && get("mesh_layout") === "around" }),
    channel("mesh_limit", { when: on_ }),
    check({ label: "Protect thin parts", adv: true, when: on_, ...P("protect_thin") }),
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
export function fractalPanels(defaults) {
  const channel = channelRow(defaults);
  const julia = () => get("julia") || (chanText("julia_mix") !== "0" && F().settings.julia_mix);
  return [
    new Panel("Shape", [
      select({ label: "Fractal", options: [["bulb", "Mandelbulb"], ["julia", "Julia set"]], when: () => !custom_() && wraps(), get: () => julia() ? "julia" : "bulb", set: v => edit(null, () => { put("julia", v === "julia"); put("julia_mix", ""); syncCurves(); }) }),
      note("The style of the mesh is a fractal of its own and doesn't use these numbers. Twist and Fold turn every smaller level.", { when: () => !defaults && !wraps() }),
      channel("power", { when: () => wraps() && reads("power") }), channel("iterations", { when: () => wraps() && reads("iterations") }),
      channel("julia_mix", { adv: () => !custom_(), when: () => wraps() && reads("julia_mix") }),
      ...["julia_x", "julia_y", "julia_z"].map(k => channel(k, { when: () => wraps() && (custom_() ? reads(k) : julia()) })),
      channel("phi_phase", { when: () => reads("phi_phase") }), channel("theta_phase", { when: () => reads("theta_phase") }), channel("bailout", { when: () => wraps() && reads("bailout") }),
      note(() => `This formula doesn't use ${unread().join(", ")}.`, { when: () => custom_() && wraps() && unread().length }),
      select({ label: "Angle formula", options: [["standard", "Standard (from the pole)"], ["latitude", "Latitude (from the equator)"]], adv: true, when: wraps, ...P("formula") }),
    ]),
    meshPanel(defaults),
    new Panel("Calculated with", [
      note("The style of the mesh is built in, so there is no formula to choose.", { when: () => !defaults && !wraps() }),
      select({ label: "Language", options: [["cpp", "C++ (built in, fastest)"], ["python", "Python"], ["lean", "Lean 4"]], when: used, get: () => get("engine"), set: v => edit(null, () => { put("engine", v); put("kernel", ""); put("kernel_tool", ""); suggest(""); }) }),
      select({ label: "Formula", when: used, options: () => [...(get("engine") === "cpp" ? [["", "Built in"]] : []), ...own().map(k => [get("engine") !== "cpp" && /^mandelbulb\./i.test(k.name) ? "" : k.path, k.name.replace(/\.\w+$/, "").replace(/_/g, " ") + (get("engine") === "cpp" ? " (compiled from a file)" : "")]), ...(get("kernel") && !own().some(k => k.path === get("kernel")) ? [[get("kernel"), baseName(get("kernel"))]] : [])], get: () => get("kernel"), set: v => edit(null, () => {
        put("kernel", v); suggest(v);
      }) }),
      !defaults && buttons([{ label: "Edit formula…", when: custom_, do: editFormula },
        { label: "Open a file…", do: async () => { const e = { python: "py", cpp: "cpp", lean: "lean" }[get("engine")], p = await pick({ title: "Choose a formula", types: [e], start: get("kernel") ? dirName(get("kernel")) : home() }); if (p) edit(null, () => put("kernel", p)); } }], { when: used }),
      note(() => { const e = get("engine"), t = S.hello.tools[e]; return !custom_() ? "" : t ? `Uses ${t}. ${e === "python" ? "Python needs NumPy and is slower than C++." : e === "lean" ? "Compiled the first time, then reused." : "Compiled the first time, then reused."}` : { python: "Python 3 wasn't found. Install it from python.org, with NumPy.", cpp: "No C++ compiler was found. Install Clang or GCC.", lean: "Lean wasn't found. Install it with elan (see lean-lang.org)." }[e]; }, { when: () => custom_() && used() }),
      !defaults && path({ label: "Program to use", adv: true, when: () => custom_() && used(), placeholder: "Found automatically", ...P("kernel_tool") }),
    ]),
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
