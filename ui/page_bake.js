// The Bake page: turns the fractal into a volume file. Its resolution and format,
// what it will cost, and how far it is.
import { home, pref, setPref } from "./prefs.js";
import { S, h, api, edit, touch, refresh, toast, complain, pick, num, bytes, duration, baseName, dirName, on, emit, bind, quietly, fingerprint } from "./core.js";
import { Panel, number, select, check, text, path, note, buttons, custom } from "./controls.js";
import { F, T, GRIDS, get, put, isAnim, isMoving, CHANS, anyMoves, meshMoves, setAnimated } from "./channels.js";
import { fractalSettings, contentKey, isBaked, retryDraft } from "./viewport.js";
import { P, channelRow } from "./page_fractal.js";
import { askKernel } from "./formula.js";
import { lightningKey, rememberBaked, lightningChanged } from "./lightning.js";
import { jobBoxes } from "./jobs.js";
import { checkBake, keyLoose } from "./checks.js";
import { meshExportPanel, exportMesh } from "./mesh_export.js";

const running = () => Object.values(S.jobs).some(j => ["bake", "bake-estimate"].includes(j.kind) && j.state === "running");
// Everything that changes the size or the time.
const settingsKey = () => { const s = fractalSettings(); delete s.output; return JSON.stringify(s); };

const named = p => (p.includes("#") ? `${baseName(p).replace(/_?#+/, "")}, one file per frame` : baseName(p));
function outputPath() {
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
    if (!estimate) {
      if (running()) throw new Error("A bake is already running. Stop it first, or wait for it to finish.");
      const same = isBaked() && F().baked.path === outputPath() && F().baked.of === fingerprint(settingsKey());
      const go = await checkBake({ path: outputPath(), same, settingsKey, estimate: () => bake({ estimate: true }) });
      if (go?.path) edit(null, () => { F().output = go.path.replace(/_#+(?=\.vdb$)/i, ""); });
      else if (go === "key") keyLoose();
      else if (go === "one") edit(null, () => setAnimated(false));
      else if (go === "smaller") { emit("page", "bake"); emit("open-panel", "Volume"); return null; }
      else if (go !== true) return null;
    }
    const settings = fractalSettings();
    settings.output = estimate ? "" : outputPath();
    if (estimate) { delete settings.output; settings.preflight = true; settings.output = outputPath() || S.hello.data + "/work/estimate" + (isAnim() ? "_####" : "") + ".vdb"; }
    const [a, b] = [T().start, Math.max(T().start, T().end)], body = { settings, estimate, title: estimate ? "Estimating the bake" : `Baking ${baseName(settings.output)}`, info: { key: contentKey(), path: settings.output, animated: isAnim(), first: a, last: b, project: S.project, then, of: settingsKey(), lightning: lightningKey() } };
    let r = await api("bake", body);
    if (r.ask) { if (!(await askKernel(r))) return null; r = await api("bake", body); }
    return r.job;
  } catch (e) { complain(e); return null; }
}
on("job-end", j => {
  if (j.kind === "bake" && j.state === "done" && j.info.project === S.project) {
    const done = j.result.done || {};
    quietly(() => { F().baked = { path: done.path || j.info.path, key: j.info.key, animated: j.info.animated, first: j.info.first, last: j.info.last, of: fingerprint(j.info.of) }; rememberBaked(j.info.lightning); });
    touch(true);
    if (done.voxels === 0) toast("The bake is empty: nothing in this area belongs to the fractal. Look at the area to bake, the inputs and the escape distance.", "bad");
    else toast(`The volume is baked and placed in the scene: ${named(F().baked.path)}`, "good");
    if (j.info.then) emit("baked", j.info.then);
  }
  if (j.kind === "bake-estimate" && j.state === "done") {
    S.estimate = { project: j.info.project, of: j.info.of, data: j.result.estimate || {}, log: j.log };
    api("forget", { id: j.id });
    refresh();
  }
  if (j.state === "failed" && ["bake", "bake-estimate"].includes(j.kind)) toast(j.result.error || "The bake failed.", "bad");
});

on("baked", what => { if (what === "mesh") exportMesh(bake); });

// ---------- what a bake will cost ----------
const range = (a, b, f) => { const x = f(a), y = f(b); return x === y ? x : `${x} to ${y}`; };
const seconds = s => (s < 1 ? "less than 1 s" : duration(s));
const million = n => (n >= 1e9 ? num(n / 1e9, 1) + " billion" : n >= 1e6 ? num(n / 1e6, n < 1e7 ? 1 : 0) + " million" : Math.round(n).toLocaleString("en"));
function estimateCard() {
  const el = h("div", { class: "estimate" });
  let shown = null;
  return custom(el, () => {
    const e = S.estimate?.project === S.project ? S.estimate : null, old = !!e && e.of !== settingsKey(), key = e && e.log.join() + old;
    el.classList.toggle("hidden", !e);
    if (!e || key === shown) return;
    shown = key;
    const d = e.data, many = d.frames > 1, line = (name, value, hint) => [h("dt", { title: hint }, name), h("dd", { title: hint }, value)];
    const list = d.small ? null : h("dl", {}, [
      line(many ? "All files" : "File size", bytes(d.files + (d.zips || 0)) + (d.zips ? " with ZIP files" : ""), "The space the finished files take, usually within 10%."),
      many ? line("Each frame", range(d.fileMin, d.fileMax, bytes), "The smallest and the largest frame.") : null,
      line("Time", seconds(d.seconds) + (many ? `, ${range(d.secondsMin, d.secondsMax, seconds)} per frame` : ""), "How long the bake takes on this computer."),
      many ? line("Frames", d.different < d.frames ? `${d.frames}, ${d.different} of them different` : String(d.frames), "Frames that look the same are calculated only once.") : null,
      line("Memory to bake", bytes(d.ram), "The most memory the bake needs."),
      line("Memory in Blender", bytes(d.ramOpen), "What Blender needs to open one frame. It is more than the file's size."),
      line("Filled voxels", million(d.voxels), "Voxels that aren't empty. They decide the size."),
      d.free >= 0 ? line("Free on the disk", bytes(d.free), "The space that is left where the file goes.") : null,
    ].flat().filter(Boolean));
    el.className = "estimate" + (old ? " old" : "");
    el.replaceChildren(...[h("div", { class: "jobhead" }, h("b", {}, old ? "Estimate for the settings before" : "Estimate"), old ? h("button", { type: "button", title: "Estimates again with the settings you have now.", onclick: () => bake({ estimate: true }) }, "Again") : null, h("button", { type: "button", "aria-label": "Close the estimate", title: "Close the estimate", onclick: () => { S.estimate = null; shown = null; refresh(); } }, "✕")),
      list || h("p", { class: "note" }, "This is small: it bakes in a moment."), ...e.log.filter(l => l.startsWith("Warning: ")).map(l => h("p", { class: "note bad" }, l.slice(9)))].filter(Boolean));
  });
}

// ---------- the page ----------
// defaults: for the settings panel, without the parts that need a project.
export function bakePanels(defaults) {
  const channel = channelRow(defaults), animated = defaults ? () => true : isAnim, noZip = () => !animated() || !(+get("zip_every") || +get("zip_every_gb"));
  const size = { label: "Resolution", min: 64, max: 2048, step: 16, whole: true, hardMin: 16, hardMax: 8192, ...P("resolution") };
  const grids = custom(h("div", { class: "row" }, h("span", { class: "gate" }), h("label", {}, "What to store"), h("div", { class: "checks" }, ["density", "trap", "iteration", "glow"].map(g => {
    const b = h("input", { type: "checkbox", value: g });
    b.onchange = bind({ f: () => edit(null, () => { const now = get("grids").split(/[\s,]+/).filter(Boolean), next = ["density", "trap", "iteration", "glow"].filter(x => x === g ? b.checked : now.includes(x)); put("grids", next.join(",") || "density"); }) }).f;
    return h("label", { title: { density: "How thick the volume is.", trap: "How close each point came to a chosen shape on its way; makes color patterns.", iteration: "How many steps the point took; good for color.", glow: "A soft halo around the surface, for light. Makes files much larger." }[g] }, b, " " + GRIDS[g]);
  }))), () => { const now = get("grids").split(/[\s,]+/); for (const b of grids.el.querySelectorAll("input")) b.checked = now.includes(b.value) || now.includes("all"); }, { label: "What to store" });
  const status = note(() => {
    const b = F().baked;
    if (S.draft.ask && !isBaked()) return "This project's formula hasn't run yet. Draw it to be asked about it.";
    if (S.draft.error && !isBaked()) return S.draft.error.split("\n\n")[0];
    if (isBaked()) return `Baked: ${named(b.path)}`;
    return b && b.path ? "Settings changed since the last bake. The scene shows a quick draft." : "Not baked yet. The scene shows a quick draft at low resolution.";
  });
  return [
    new Panel("Bake", [
      !defaults && status,
      !defaults && note("The lightning changed since this bake. This app shows it as it is now; bake again to have it in Blender and Maya.", { how: "warn", when: () => isBaked() && lightningChanged() }),
      !defaults && path({ label: "Save the volume as", mode: "save", types: ["vdb"], placeholder: "Chosen when you bake", get: () => F().output || "", set: v => edit(null, () => { F().output = v; }), name: () => S.name + ".vdb", start: () => S.path ? dirName(S.path) : home() }),
      !defaults && buttons([{ label: "Bake", how: "primary", do: () => bake(), off: () => running() }, { label: "Estimate size and time", off: () => running(), do: () => bake({ estimate: true }) }, { label: "Show file", when: isBaked, do: () => api("reveal", { path: F().baked.path }) }, { label: "Draw the draft again", when: () => !isBaked() && !!(S.draft.error || S.draft.ask), do: () => S.draft.ask ? askKernel(S.draft.ask) : retryDraft() }]),
      !defaults && custom(jobBoxes.bake),
      !defaults && estimateCard(),
      check({ label: "Estimate before baking", adv: true, ...P("preflight") }),
      !defaults && select({ label: "Draft resolution", options: [[96, "96 (fastest)"], [160, "160"], [256, "256"], [384, "384 (sharpest)"]], adv: true, get: () => pref("draft"), set: v => { setPref("draft", +v); refresh(); } }),
      !defaults && buttons([{ label: "Copy as a command", do: async () => { const q = s => /^[\w./:=#,+-]+$/.test(s) ? s : "'" + s.replace(/'/g, "'\\''") + "'", s = fractalSettings(); if (outputPath()) s.output = outputPath(); await navigator.clipboard.writeText("quasivol bake " + Object.entries(s).map(([k, v]) => q(`--${k}=${v === true ? "on" : v === false ? "off" : v}`)).join(" ")); toast("Copied."); } }], { adv: true }),
    ]),
    new Panel("Volume", [
      number(size), channel("edge"), grids,
      channel("density_scale"), channel("glow_radius", { off: () => !/glow|all/.test(get("grids")) }),
      select({ label: "Color pattern from", options: [["origin", "Distance to the middle"], ["x", "Distance to the X plane"], ["y", "Distance to the Y plane"], ["z", "Distance to the Z plane"], ["sphere", "Distance to a sphere"]], adv: true, off: () => !/trap|all/.test(get("grids")), ...P("trap") }),
      channel("trap_radius", { when: () => /trap|all/.test(get("grids")) && get("trap") === "sphere" }),
      number({ label: "Density cutoff", none: 0, some: 0.001, min: 0, max: 0.1, step: 0.001, adv: true, ...P("threshold") }),
      number({ label: "Voxel size", none: 0, some: 0.005, min: 0, slider: false, step: 0.001, adv: true, ...P("voxel_size") }),
      text({ label: "Area to bake", none: "auto", some: "-1.2,1.2", adv: true, ...P("bounds") }),
      check({ label: "Same box in every frame", adv: true, ...P("cube") }),
      number({ label: "Empty border", none: 0, some: 2, min: 0, slider: false, step: 1, unit: "voxels", adv: true, ...P("padding") }),
      number({ label: "Size of one unit", min: 0.001, slider: false, step: 0.1, adv: true, ...P("scale") }),
    ]),
    new Panel("File", [
      select({ label: "Precision", options: [["half", "16-bit (smaller)"], ["float", "32-bit"]], ...P("precision") }),
      check({ label: "Compress the file", names: "settings.compression", about: P("compression").about, get: () => get("compression") === "zip", set: v => P("compression").set(v ? "zip" : "none") }),
      number({ label: "Compression level", min: 1, max: 9, step: 1, whole: true, adv: true, off: () => get("compression") !== "zip", ...P("zip_level") }),
    ]),
    new Panel("Frames", [
      note(() => isAnim() ? `Frames ${T().start} to ${Math.max(T().start, T().end)} are baked, one file for each.` : "One file is baked. Animate the fractal on the Fractal page to bake a sequence.", { when: () => !defaults }),
      note("Nothing moves yet, so all of them will be the same.", { when: () => !defaults && isAnim() && !anyMoves() }),
      !defaults && buttons([{ label: "Bake one file instead", do: () => edit(null, () => setAnimated(false)) }], { when: () => isAnim() && !anyMoves() }),
      !defaults && note("Only the rotation moves. The same can be had with one file: bake without animation, then turn the volume with keyframes on the Scene page.", { when: () => { const m = isAnim() ? CHANS.filter(isMoving) : []; return m.length && !meshMoves() && m.every(k => k.startsWith("rotation_")); } }),
      number({ label: "Every Nth frame", none: 1, some: 2, min: 1, slider: false, step: 1, whole: true, off: () => !animated(), ...P("step") }),
      check({ label: "Skip frames that are already there", off: () => !animated(), ...P("resume") }),
      check({ label: "Write a table of the results (.csv)", adv: true, off: () => !animated(), ...P("report") }),
      number({ label: "ZIP every … frames", none: 0, some: 24, min: 0, slider: false, step: 1, whole: true, adv: true, off: () => !animated(), ...P("zip_every") }),
      number({ label: "ZIP every … GB", none: 0, some: 10, min: 0, slider: false, step: 1, adv: true, off: () => !animated(), ...P("zip_every_gb") }),
      check({ label: "Delete frames once zipped", adv: true, off: noZip, ...P("zip_delete") }),
      select({ label: "Repeated frames in a ZIP", options: [["link", "Links (macOS, Linux)"], ["copy", "Full copies (Windows)"]], adv: true, off: noZip, ...P("zip_repeats") }),
    ]),
    defaults ? null : meshExportPanel(bake),
    new Panel("Speed and memory", [
      number({ label: "Processor threads", none: 0, some: 4, min: 0, slider: false, step: 1, whole: true, ...P("threads") }),
      number({ label: "Memory limit", unit: "GB", min: 0.1, slider: false, step: 0.5, ...P("memory_limit") }),
      number({ label: "Skip empty space by", min: 0.1, max: 1, step: 0.05, adv: true, ...P("de_safety") }),
      check({ label: "Check every inside point", adv: true, ...P("exact_interior") }),
    ], { open: false }),
  ].filter(Boolean);
}
