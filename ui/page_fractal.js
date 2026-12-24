// The Fractal page: shape, language, detail, output, and the graph editor.
import { home, pref, setPref } from "./prefs.js";
import { S, $, h, api, edit, touch, refresh, remember, dialog, toast, complain, pick, num, bytes, duration, baseName, dirName, on, emit, bind, quietly } from "./core.js";
import { Panel, number, select, check, text, path, note, buttons, custom } from "./controls.js";
import { F, C, T, A, CHANNELS, SPEC, get, put, chanText, valueAt, isMoving, isAnim, errorOf, keyAt, toggleKey, bakeChannel, setValue, setText, setAnimated, round4, syncCurves } from "./channels.js";
import { fractalSettings, contentKey, isBaked, fractalVolume, frameSoon, retryDraft } from "./viewport.js";
import { bakeCurve, curveText, tidy } from "./curves.js";
import { lookFrom } from "./sketch.js";

// A setting that can move: slider, number, a diamond for keyframes, and a
// button to type a formula instead.
function movingRow(key, more = {}) {
  const c = CHANNELS[key], id = "ch_" + key;
  const bar = h("input", { type: "range", min: c.min, max: c.max, step: c.step, "aria-label": c.label + " slider" }), box = h("input", { type: "number", step: "any", id }), dia = h("button", { type: "button", class: "dia" });
  const fx = h("button", { type: "button", class: "fx", title: "Type a formula, such as 2 + 10*t or 30*sin(tau*t)" }, "ƒ"), line = h("input", { type: "text", class: "formula hidden", spellcheck: false, "aria-label": c.label + " formula", placeholder: "2 + 10*t" }), bad = h("p", { class: "hint bad hidden" });
  let typing = false;
  const set = v => Number.isFinite(v) && edit("ch" + key, () => setValue(key, +v.toFixed(5)));
  bar.oninput = () => set(+bar.value);
  box.oninput = () => box.value !== "" && set(+box.value);
  box.onchange = () => { box.value = round4(valueAt(key)); };
  box.onkeydown = e => { if (e.key === "ArrowUp" || e.key === "ArrowDown") { e.preventDefault(); set(valueAt(key) + (e.key === "ArrowUp" ? 1 : -1) * c.step * (e.shiftKey ? 10 : 1)); box.value = round4(valueAt(key)); } };
  dia.onclick = () => (isMoving(key) && !C()[key] ? bakeChannel(key) : toggleKey(key));
  fx.onclick = () => { typing = !typing; refresh(); if (typing) setTimeout(() => line.focus(), 40); };
  line.onchange = () => edit(null, () => { setText(key, line.value); A.ch = key; });
  line.onkeydown = e => { if (e.key === "Enter") line.blur(); };
  const label = h("label", { for: id, title: c.hint || "" }, h("i", { style: { background: c.color } }), c.label);
  label.onclick = () => { A.ch = key; refresh(); };
  const el = h("div", { class: "row chan" }, label, h("div", { class: "numrow" }, bar, box, h("span", { class: "unit" }, c.unit || ""), dia, fx), line, bad);
  return { key, adv: c.adv, ...more, el, refresh() {
    const v = valueAt(key), moving = isMoving(key), formula = moving && !C()[key], e = errorOf(key), has = keyAt(key, S.frame);
    if (box !== document.activeElement) box.value = Number.isFinite(v) ? round4(v) : "";
    if (bar !== document.activeElement) bar.value = Number.isFinite(v) ? v : 0;
    box.disabled = bar.disabled = formula || !!e;
    box.classList.toggle("moving", !!(moving && !formula)); box.classList.toggle("onkey", !!has); box.classList.toggle("byformula", formula);
    dia.textContent = formula ? "⇢◆" : has ? "◆" : "◇"; dia.classList.toggle("has", !!has);
    dia.title = formula ? "Turn the formula into keyframes" : has ? "Remove the keyframe at this frame" : "Add a keyframe at this frame, so that the value can move";
    dia.setAttribute("aria-label", dia.title);
    const open = typing || formula || !!e;
    line.classList.toggle("hidden", !open); fx.classList.toggle("on", open);
    if (line !== document.activeElement) line.value = chanText(key);
    bad.textContent = e; bad.classList.toggle("hidden", !e);
    label.classList.toggle("active", A.ch === key && isAnim());
  } };
}
const P = key => ({ get: () => get(key), set: v => edit("p" + key, () => { put(key, v); syncCurves(); }), hint: SPEC[key]?.help });
const LANG = { cpp: "C++", python: "Python", lean: "Lean" };
const custom_ = () => get("engine") !== "cpp" || !!get("kernel");

// The same setting as a plain number, for the defaults of new projects.
const still = (key, more = {}) => { const c = CHANNELS[key]; return number({ label: c.label, min: c.min, max: c.max, step: c.step, unit: c.unit, adv: c.adv, hint: c.hint, ...more, get: () => +get(key), set: v => edit(null, () => put(key, String(v))) }); };
export function startRows() {
  const t = (k, o) => number({ slider: false, step: 1, whole: true, ...o, get: () => T()[k], set: v => edit(null, () => { T()[k] = v; if (T().end < T().start) T()[k === "start" ? "end" : "start"] = v; }) });
  return [new Panel("Time", [check({ label: "Start with an animated fractal", get: isAnim, set: v => edit(null, () => { setAnimated(v); }) }), t("fps", { label: "Frames per second", min: 1, max: 240 }), t("start", { label: "First frame", min: -100000 }), t("end", { label: "Last frame", min: -100000 })])];
}

// ---------- formulas in files ----------
async function editKernel(path, fresh) {
  try {
    const k = await api("kernel", { do: "read", path }), lang = get("engine"), ext = { python: "py", cpp: "cpp", lean: "lean" }[lang];
    const area = h("textarea", { class: "code", spellcheck: false, value: k.text, "aria-label": "Formula" });
    area.onkeydown = e => { if (e.key === "Tab" && !e.shiftKey) { e.preventDefault(); area.setRangeText("    ", area.selectionStart, area.selectionEnd, "end"); } e.stopPropagation(); };
    const say = k.bundled ? "This is one of the included formulas. Change it and save it as your own." : path;
    const go = await dialog(fresh ? "New formula" : baseName(path), [h("p", { class: "note" }, say, " ", h("br"), "It runs as a program on this computer, with your permissions. docs/KERNELS.md explains what it has to do."), area],
      [["Cancel", undefined], ["Save as…", "as", k.bundled ? "primary" : ""], ...(k.bundled ? [] : [["Save", "save", "primary"]])], { wide: true });
    if (!go) return;
    let to = path;
    if (go === "as") to = await pick({ mode: "save", title: "Save the formula", types: [ext], name: baseName(path).replace(/\.\w+$/, "") + (k.bundled ? "_mine." : "_copy.") + ext, start: S.path ? dirName(S.path) : home() });
    if (!to) return;
    if (!to.toLowerCase().endsWith("." + ext)) to += "." + ext;
    const r = await api("kernel", { do: "save", path: to, text: area.value });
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

// ---------- baking ----------
export function outputPath() {
  const o = F().output || "";
  if (!o) return "";
  const p = o.replace(/\.vdb$/i, "");
  return (isAnim() && !p.includes("#") ? p + "_####" : p) + ".vdb";
}
async function chooseOutput() {
  const p = await pick({ mode: "save", title: "Save the volume as", types: ["vdb"], name: F().output ? baseName(F().output) : (S.name === "Untitled" ? "fractal" : S.name) + ".vdb", start: F().output ? dirName(F().output) : S.path ? dirName(S.path) : home() });
  if (p) edit(null, () => { F().output = p; });
  return p;
}
export async function bake({ estimate, then } = {}) {
  try {
    if (!F().output && !estimate && !(await chooseOutput())) return null;
    const settings = fractalSettings();
    settings.output = estimate ? "" : outputPath();
    if (estimate) { delete settings.output; settings.preflight = true; settings.output = outputPath() || S.hello.data + "/work/estimate" + (isAnim() ? "_####" : "") + ".vdb"; }
    const [a, b] = [T().start, Math.max(T().start, T().end)], body = { settings, estimate, title: estimate ? "Estimating the bake" : `Baking ${baseName(settings.output)}`, info: { key: contentKey(), path: settings.output, animated: isAnim(), first: a, last: b, project: S.project, then } };
    let r = await api("bake", body);
    if (r.ask) { if (!(await askKernel(r))) return null; r = await api("bake", body); }
    return r.job;
  } catch (e) { complain(e); return null; }
}
on("job-end", j => {
  if (j.kind === "bake" && j.state === "done" && j.info.project === S.project) {
    const done = j.result.done || {};
    quietly(() => { F().baked = { path: done.path || j.info.path, key: j.info.key, animated: j.info.animated, first: j.info.first, last: j.info.last }; });
    touch(true);
    toast(`The volume is baked and placed in the scene: ${baseName(F().baked.path)}`, "good");
    if (j.info.then) emit("baked", j.info.then);
  }
  if (j.kind === "bake-estimate" && j.state === "done") {
    dialog("Estimate", h("pre", { class: "log" }, j.log.join("\n") || "No details."), [["Close", undefined, "primary"]], { wide: true });
    api("forget", { id: j.id });
  }
  if (j.state === "failed" && ["bake", "bake-estimate"].includes(j.kind)) toast(j.result.error || "The bake failed.", "bad");
});

// defaults: for the settings panel, without the parts that need a project.
export function fractalPanels(defaults) {
  const channel = defaults ? still : movingRow, animated = defaults ? () => true : isAnim;
  const own = () => S.hello.kernels.filter(k => k.language === get("engine")), julia = () => get("julia") || (chanText("julia_mix") !== "0" && F().settings.julia_mix);
  const size = { label: "Resolution", min: 64, max: 2048, step: 16, whole: true, hardMin: 16, hardMax: 8192, ...P("resolution"), hint: "Voxels along the longest side. Twice as many take about six times the space and time." };
  const grids = custom(h("div", { class: "row" }, h("label", {}, "Grids"), h("div", { class: "checks" }, ["density", "trap", "iteration", "glow"].map(g => {
    const b = h("input", { type: "checkbox", value: g });
    b.onchange = bind({ f: () => edit(null, () => { const now = get("grids").split(/[\s,]+/).filter(Boolean), next = ["density", "trap", "iteration", "glow"].filter(x => x === g ? b.checked : now.includes(x)); put("grids", next.join(",") || "density"); }) }).f;
    return h("label", { title: { density: "How thick the volume is.", trap: "How close the orbit came to a shape; good for color.", iteration: "How many steps the point took; good for color.", glow: "A halo around the surface, for emission. Makes files much larger." }[g] }, b, " " + g);
  }))), () => { const now = get("grids").split(/[\s,]+/); for (const b of grids.el.querySelectorAll("input")) b.checked = now.includes(b.value) || now.includes("all"); });
  const status = note(() => {
    const b = F().baked;
    if (S.draft.ask && !isBaked()) return "This project's formula hasn't run yet. Draw it to be asked about it.";
    if (S.draft.error && !isBaked()) return S.draft.error;
    if (isBaked()) return `Baked: ${baseName(b.path)}`;
    return b && b.path ? "Settings changed since the last bake. The scene shows a quick draft." : "Not baked yet. The scene shows a quick draft at low resolution.";
  });
  return [
    new Panel("Shape", [
      select({ label: "Fractal", options: [["bulb", "Mandelbulb"], ["julia", "Julia set"]], when: () => !custom_(), get: () => julia() ? "julia" : "bulb", set: v => edit(null, () => { put("julia", v === "julia"); put("julia_mix", ""); syncCurves(); }) }),
      channel("power"), channel("iterations"),
      channel("julia_x", { when: () => julia() || custom_() }), channel("julia_y", { when: () => julia() || custom_() }), channel("julia_z", { when: () => julia() || custom_() }), channel("julia_mix"),
      channel("phi_phase"), channel("theta_phase"), channel("bailout"),
      select({ label: "Angle formula", options: [["standard", "Standard (from the pole)"], ["latitude", "Latitude (from the equator)"]], adv: true, ...P("formula") }),
    ]),
    new Panel("Calculated with", [
      select({ label: "Language", options: [["cpp", "C++ (built in, fastest)"], ["python", "Python"], ["lean", "Lean 4"]], get: () => get("engine"), set: v => edit(null, () => { put("engine", v); put("kernel", ""); put("kernel_tool", ""); }) }),
      select({ label: "Formula", options: () => [...(get("engine") === "cpp" ? [["", "Built in"]] : []), ...own().map(k => [get("engine") !== "cpp" && /^mandelbulb\./i.test(k.name) ? "" : k.path, k.name.replace(/\.\w+$/, "").replace(/_/g, " ") + (get("engine") === "cpp" ? " (compiled from a file)" : "")]), ...(get("kernel") && !own().some(k => k.path === get("kernel")) ? [[get("kernel"), baseName(get("kernel"))]] : [])], get: () => get("kernel"), set: v => edit(null, () => put("kernel", v)) }),
      !defaults && buttons([{ label: "Edit formula…", when: custom_, do: () => editKernel(get("kernel") || own().find(k => /^mandelbulb\./i.test(k.name)).path) },
        { label: "Open a file…", do: async () => { const e = { python: "py", cpp: "cpp", lean: "lean" }[get("engine")], p = await pick({ title: "Choose a formula", types: [e], start: get("kernel") ? dirName(get("kernel")) : home() }); if (p) edit(null, () => put("kernel", p)); } }]),
      note(() => { const e = get("engine"), t = S.hello.tools[e]; return !custom_() ? "" : t ? `Uses ${t}. ${e === "python" ? "Python needs NumPy and is slower than C++." : e === "lean" ? "Compiled the first time, then reused." : "Compiled the first time, then reused."}` : { python: "Python 3 wasn't found. Install it from python.org, with NumPy.", cpp: "No C++ compiler was found. Install Clang or GCC.", lean: "Lean wasn't found. Install it with elan (see lean-lang.org)." }[e]; }, { when: custom_ }),
      !defaults && path({ label: "Program to use", adv: true, when: custom_, placeholder: "Found automatically", ...P("kernel_tool") }),
    ]),
    !defaults && new Panel("Rotation and cube", [
      channel("rotation_x"), channel("rotation_y"), channel("rotation_z"),
      buttons([{ label: "Read a cube from Blender or Maya…", do: () => importCube() }, { label: "Reset", do: () => edit(null, () => { for (const k of ["rotation_x", "rotation_y", "rotation_z"]) { delete C()[k]; put(k, ""); } const v = fractalVolume(); if (v) { v.transform = { position: [0, 0, 0], rotation: [0, 0, 0], scale: [1, 1, 1] }; v.keys = []; } syncCurves(); }, true) }]),
    ], { help: "This rotation is baked into the volume. A cube's position and scale are not baked: they place the volume on the Scene page.", open: false }),
    new Panel("Volume", [
      number(size), channel("edge"), grids,
      channel("density_scale"), channel("glow_radius", { when: () => /glow|all/.test(get("grids")) }),
      select({ label: "Trap shape", options: [["origin", "Point in the middle"], ["x", "X plane"], ["y", "Y plane"], ["z", "Z plane"], ["sphere", "Sphere"]], adv: true, ...P("trap") }),
      channel("trap_radius", { when: () => get("trap") === "sphere" }),
      number({ label: "Threshold", min: 0, max: 0.1, step: 0.001, adv: true, ...P("threshold") }),
      number({ label: "Voxel size", min: 0, slider: false, step: 0.001, adv: true, ...P("voxel_size"), hint: "In fractal units. 0 uses the resolution instead." }),
      text({ label: "Bounds", adv: true, ...P("bounds"), hint: "auto, a radius such as 1.6, or x0,y0,z0,x1,y1,z1 to cut out a part." }),
      check({ label: "Same box in every frame", adv: true, ...P("cube") }),
      number({ label: "Padding", min: 0, slider: false, step: 1, unit: "voxels", adv: true, ...P("padding") }),
      number({ label: "Size of one unit", min: 0.001, slider: false, step: 0.1, adv: true, ...P("scale"), hint: "Scene units per fractal unit, stored in the file. A Mandelbulb is about 2.3 units wide." }),
    ]),
    new Panel("Animation", [
      !defaults && check({ label: "Animate the fractal", get: isAnim, set: v => edit(null, () => setAnimated(v), true) }),
      note("Pick a frame, change a value, and press its ◇. Values can also be formulas: t runs from 0 to 1, time is in seconds.", { when: () => !defaults && isAnim() }),
      number({ label: "Every Nth frame", min: 1, slider: false, step: 1, whole: true, adv: true, when: animated, ...P("step") }),
      check({ label: "Skip frames that are already there", adv: true, when: animated, ...P("resume") }),
      check({ label: "Write a table of the results (.csv)", adv: true, when: animated, ...P("report") }),
      number({ label: "ZIP every … frames", min: 0, slider: false, step: 1, whole: true, adv: true, when: animated, ...P("zip_every") }),
      number({ label: "ZIP every … GB", min: 0, slider: false, step: 1, adv: true, when: animated, ...P("zip_every_gb") }),
      check({ label: "Delete frames once zipped", adv: true, when: animated, ...P("zip_delete") }),
      select({ label: "Repeated frames in a ZIP", options: [["link", "Links (macOS, Linux)"], ["copy", "Full copies (Windows)"]], adv: true, when: animated, ...P("zip_repeats") }),
    ], { open: true }),
    new Panel("Bake", [
      !defaults && status,
      !defaults && path({ label: "Save the volume as", mode: "save", types: ["vdb"], placeholder: "Chosen when you bake", get: () => F().output || "", set: v => edit(null, () => { F().output = v; }), name: () => S.name + ".vdb", start: () => S.path ? dirName(S.path) : home(), hint: "For animations, #### becomes the frame number." }),
      !defaults && buttons([{ label: "Bake", how: "primary", do: () => bake(), off: () => Object.values(S.jobs).some(j => j.kind === "bake" && j.state === "running") }, { label: "Estimate size and time", do: () => bake({ estimate: true }) }, { label: "Show file", when: isBaked, do: () => api("reveal", { path: F().baked.path }) }, { label: "Draw the draft again", when: () => !isBaked() && !!(S.draft.error || S.draft.ask), do: () => S.draft.ask ? askKernel(S.draft.ask) : retryDraft() }]),
      select({ label: "Precision", options: [["half", "16-bit (smaller)"], ["float", "32-bit"]], adv: true, ...P("precision") }),
      select({ label: "Compression", options: [["zip", "ZIP (smaller)"], ["none", "None (faster)"]], adv: true, ...P("compression") }),
      number({ label: "Compression level", min: 1, max: 9, step: 1, whole: true, adv: true, when: () => get("compression") === "zip", ...P("zip_level") }),
      number({ label: "Processor threads", min: 0, slider: false, step: 1, whole: true, adv: true, ...P("threads") }),
      number({ label: "Memory limit", unit: "GB", min: 0.1, slider: false, step: 0.5, adv: true, ...P("memory_limit") }),
      number({ label: "Distance safety", min: 0.1, max: 1, step: 0.05, adv: true, ...P("de_safety") }),
      check({ label: "Exact interior test", adv: true, ...P("exact_interior") }),
      check({ label: "Estimate before baking", adv: true, ...P("preflight") }),
      !defaults && select({ label: "Draft resolution", options: [[96, "96 (fastest)"], [160, "160"], [256, "256"], [384, "384 (sharpest)"]], adv: true, get: () => pref("draft"), set: v => { setPref("draft", +v); refresh(); } }),
      !defaults && buttons([{ label: "Copy as a command", hint: "The same bake, for a terminal", do: async () => { const q = s => /^[\w./:=#,+-]+$/.test(s) ? s : "'" + s.replace(/'/g, "'\\''") + "'", s = fractalSettings(); if (outputPath()) s.output = outputPath(); await navigator.clipboard.writeText("quasivol bake " + Object.entries(s).map(([k, v]) => q(`--${k}=${v === true ? "on" : v === false ? "off" : v}`)).join(" ")); toast("Copied."); } }], { adv: true }),
    ]),
  ].filter(Boolean);
}
export { bytes, duration, num, remember, lookFrom };
