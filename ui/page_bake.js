// The Bake page: turns the fractal into a volume file. Its resolution and format,
// what it will cost, and how far it is.
import { home, pref, setPref } from "./prefs.js";
import { S, h, api, edit, touch, refresh, toast, complain, pick, num, bytes, duration, baseName, dirName, on, emit, bind, quietly, fingerprint, snapshot } from "./core.js";
import { Panel, number, select, check, text, path, note, buttons, custom, estimateCard } from "./controls.js";
import { F, T, GRIDS, get, put, isAnim, isMoving, CHANS, anyMoves, meshMoves, setAnimated } from "./channels.js";
import { fractalSettings, contentKey, isBaked, usesOwn, retryDraft } from "./viewport.js";
import { P, channelRow } from "./page_fractal.js";
import { askKernel } from "./formula.js";
import { effectsKey, effectsChanged, effectPanels, effectAdd, mergedKey, mergedInBake, hasFlow } from "./effects.js";
import { projectPlace, projectToBake } from "./files.js";
import { jobBoxes } from "./jobs.js";
import { costBar } from "./costs.js";
import { readyToLeave, leave } from "./headless.js";
import { checkBake, keyLoose } from "./checks.js";
import { meshExportPanel, exportMesh } from "./mesh_export.js";
import { ownPanel, useVolumes } from "./own_volumes.js";

const running = () => Object.values(S.jobs).some(j => ["bake", "bake-estimate"].includes(j.kind) && j.state === "running");
// Everything that changes the size or the time.
const settingsKey = () => { const s = fractalSettings(); delete s.output; if (s.weights) s.weights = fingerprint(s.weights); return JSON.stringify(s); };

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
// Whether each frame goes into the project file and is deleted, before the next one is made.
const packs = () => isAnim() && !!F().packFrames;
// Starts a bake or an estimate, after the checks. then: what to do when it is done.
// headless: without the window, which closes for it and opens again afterwards.
export async function bake({ estimate, then, headless } = {}) {
  try {
    const into = packs() && !estimate ? await projectPlace() : "";
    if (into === null || (!into && !F().output && !estimate && !(await chooseOutput()))) return null;
    if (!estimate) {
      if (running()) throw new Error("A bake is already running. Stop it first, or wait for it to finish.");
      const same = isBaked() && (into ? F().baked.path.startsWith(into + "::") : F().baked.path === outputPath()) && F().baked.of === fingerprint(settingsKey());
      const go = await checkBake({ path: into ? "" : outputPath(), same, settingsKey, estimate: () => bake({ estimate: true }) });
      if (go?.path) edit(null, () => { F().output = go.path.replace(/_#+(?=\.vdb$)/i, ""); });
      else if (go === "key") keyLoose();
      else if (go === "one") edit(null, () => setAnimated(false));
      else if (go === "use") { if (await useVolumes(outputPath()) && then) emit("baked", then); return null; }
      else if (go === "smaller") { emit("page", "bake"); emit("open-panel", "Volume"); return null; }
      else if (go !== true) return null;
    }
    if (headless && !(await readyToLeave())) return null;
    const settings = fractalSettings();
    settings.output = estimate ? "" : outputPath();
    if (estimate) { delete settings.output; settings.preflight = true; settings.output = (packs() ? S.path && S.path + "_####.vdb" : outputPath()) || S.hello.data + "/work/estimate" + (isAnim() ? "_####" : "") + ".vdb"; }
    const [a, b] = [T().start, Math.max(T().start, T().end)], body = { settings, estimate, title: estimate ? "Estimating the bake" : `Baking ${baseName(settings.output)}`, info: { key: contentKey(), path: settings.output, animated: isAnim(), first: a, last: b, project: S.project, then, of: settingsKey(), lightning: effectsKey(), merged: mergedKey() } };
    if (into) Object.assign(body, { title: `Baking into ${baseName(into)}`, pack: await projectToBake(into) });
    if (headless) Object.assign(body, { headless: true, terminal: pref("terminal"), project: S.path });
    const at = into && { project: S.project, doc: snapshot() };
    let r = await api("bake", body);
    if (r.ask) { if (!(await askKernel(r))) return null; r = await api("bake", body); }
    if (r.headless) return void await leave(r, "Baking");
    if (into) begun.set(r.job, at);
    return r.job;
  } catch (e) { complain(e); return null; }
}
const begun = new Map();  // the project as it was when a bake into it began, by job
on("job-end", j => {
  const into = j.kind === "bake" && j.info.pack, packed = j.result.packed;
  if (into && packed && !packed.complete) toast(`Finished frames, ${packed.frames} of them, are kept in “${baseName(packed.path)}”. The project itself is as it was.`);
  if (j.kind === "bake" && j.state === "done" && j.info.project === S.project) {
    const done = j.result.done || {}, baked = { path: into ? "" : done.path || j.info.path, key: j.info.key, animated: j.info.animated, first: j.info.first, last: j.info.last, of: fingerprint(j.info.of) };
    if (j.info.lightning) baked.lightning = j.info.lightning;
    if (j.info.merged) baked.merged = j.info.merged;
    quietly(() => { F().baked = baked; });
    // The bake has saved the project too, as it was when it began.
    const at = begun.get(j.id) || (j.info.headless && into && { project: S.project, doc: snapshot() });
    if (into && packed && at) { at.doc.fractal.baked = structuredClone(baked); emit("saved-by-bake", { r: packed, at }); }
    touch(true);
    if (done.voxels === 0) toast("The bake is empty: nothing in this area belongs to the fractal. Look at the area to bake, the inputs and the escape distance.", "bad");
    else if (!into) toast(`The volume is baked and placed in the scene: ${named(F().baked.path)}`, "good");
    if (j.info.then) emit("baked", j.info.then);
  }
  begun.delete(j.id);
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
const bakeCard = () => estimateCard({ at: "estimate", settings: settingsKey, again: () => bake({ estimate: true }), lines: (d, line, many) => d.small ? [] : [
  line(many ? "All files" : "File size", bytes(d.files + (d.zips || 0)) + (d.zips ? " with ZIP files" : ""), "The space the finished files take, usually within 10%."),
  many ? line("Each frame", range(d.fileMin, d.fileMax, bytes), "The smallest and the largest frame.") : null,
  line("Time", seconds(d.seconds) + (many ? `, ${range(d.secondsMin, d.secondsMax, seconds)} per frame` : ""), "How long the bake takes on this computer."),
  many ? line("Frames", d.different < d.frames ? `${d.frames}, ${d.different} of them different` : String(d.frames), "Frames that look the same are calculated only once.") : null,
  line("Memory to bake", bytes(d.ram), "The most memory the bake needs."),
  line("Memory in Blender", bytes(d.ramOpen), "What Blender needs to open one frame. It is more than the file's size."),
  line("Filled voxels", million(d.voxels), "Voxels that aren't empty. They decide the size."),
  d.free >= 0 ? line("Free on the disk", bytes(d.free), "The space that is left where the file goes.") : null,
], more: e => [e.data.small ? h("p", { class: "note" }, e.data.seconds > 5 ? `The files are small. The bake takes about ${duration(e.data.seconds)}.` : "This is small: it bakes in a moment.") : null, e.data.costs ? costBar(e.data.costs).el : null, ...e.log.filter(l => l.startsWith("Warning: ")).map(l => h("p", { class: "note bad" }, l.slice(9)))].filter(Boolean) });

// ---------- the page ----------
// defaults: for the settings panel, without the parts that need a project.
export function bakePanels(defaults) {
  const channel = channelRow(defaults), animated = defaults ? () => true : isAnim, single = () => !animated() || (!defaults && packs()), noZip = () => single() || !(+get("zip_every") || +get("zip_every_gb"));
  const size = { label: "Resolution", min: 64, max: 2048, step: 16, whole: true, hardMin: 16, hardMax: 8192, ...P("resolution") };
  const grids = custom(h("div", { class: "row" }, h("span", { class: "gate" }), h("label", {}, "What to store"), h("div", { class: "checks" }, ["density", "trap", "iteration", "glow"].map(g => {
    const b = h("input", { type: "checkbox", value: g });
    b.onchange = bind({ f: () => edit(null, () => { const now = get("grids").split(/[\s,]+/).filter(Boolean), next = ["density", "trap", "iteration", "glow"].filter(x => x === g ? b.checked : now.includes(x)); put("grids", next.join(",") || "density"); }) }).f;
    return h("label", { title: { density: "How thick the volume is.", trap: "How close each point came to a chosen shape on its way; makes color patterns.", iteration: "How many steps the point took; good for color.", glow: "A soft halo around the surface, for light. Makes files much larger." }[g] }, b, " " + GRIDS[g]);
  }))), () => { const now = get("grids").split(/[\s,]+/); for (const b of grids.el.querySelectorAll("input")) b.checked = now.includes(b.value) || now.includes("all"); }, { label: "What to store" });
  const status = note(() => {
    const b = F().baked;
    if (usesOwn()) return "The scene shows volumes you already have. Baking makes new ones of the fractal and shows those.";
    if (S.draft.ask && !isBaked()) return "This project's formula hasn't run yet. Draw it to be asked about it.";
    if (S.draft.error && !isBaked()) return S.draft.error.split("\n\n")[0];
    if (isBaked()) return b.path.includes("::") ? "Baked, and packed in the project file." : `Baked: ${named(b.path)}`;
    return b && b.path ? "Settings changed since the last bake. The scene shows a quick draft." : "Not baked yet. The scene shows a quick draft at low resolution.";
  });
  return [
    new Panel("Bake", [
      !defaults && status,
      !defaults && note(() => usesOwn() ? "Not all effects are in these files. This app adds them; Blender and Maya don't show them." : "The effects changed since this bake. This app shows them as they are now; bake again to have them in Blender and Maya.", { how: "warn", when: () => isBaked() && effectsChanged() }),
      !defaults && note(() => `Each frame is packed into ${S.path ? baseName(S.path) : "the project file"}, checked, and its loose file deleted. This also saves the project.`, { when: packs }),
      !defaults && path({ label: "Save the volume as", when: () => !packs(), mode: "save", types: ["vdb"], placeholder: "Chosen when you bake", get: () => F().output || "", set: v => edit(null, () => { F().output = v; }), name: () => S.name + ".vdb", start: () => S.path ? dirName(S.path) : home() }),
      !defaults && buttons([{ label: "Bake", how: "primary", do: () => bake(), off: () => running() }, { label: "Bake headlessly", off: () => running(), do: () => bake({ headless: true }) }, { label: "Estimate size and time", off: () => running(), do: () => bake({ estimate: true }) }, { label: "Show file", when: isBaked, do: () => api("reveal", { path: F().baked.path }) }, { label: "Draw the draft again", when: () => !isBaked() && !!(S.draft.error || S.draft.ask), do: () => S.draft.ask ? askKernel(S.draft.ask) : retryDraft() }]),
      !defaults && custom(jobBoxes.bake),
      !defaults && bakeCard(),
      check({ label: "Estimate before baking", adv: true, ...P("preflight") }),
      !defaults && select({ label: "Draft resolution", options: [[96, "96 (fastest)"], [160, "160"], [256, "256"], [384, "384 (sharpest)"]], adv: true, get: () => pref("draft"), set: v => { setPref("draft", +v); refresh(); } }),
      !defaults && buttons([{ label: "Copy as a command", do: async () => { const q = s => /^[\w./:=#,+-]+$/.test(s) ? s : "'" + s.replace(/'/g, "'\\''") + "'", s = fractalSettings(); if (outputPath()) s.output = outputPath(); await navigator.clipboard.writeText("quasivol bake " + Object.entries(s).map(([k, v]) => q(`--${k}=${v === true ? "on" : v === false ? "off" : v}`)).join(" ")); toast("Copied."); } }], { adv: true }),
    ]),
    !defaults && ownPanel(),
    new Panel("In-House Effects", [
      check({ label: "Merge drips and smoke into the fractal", ...P("merge_effects") }),
      !defaults && note("Drips or smoke are part of these volumes. Bake again to change them.", { when: () => usesOwn() && hasFlow() && mergedInBake().length > 0 }),
    ], { inside: effectPanels(defaults), after: defaults ? null : effectAdd() }),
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
      note(() => isAnim() ? `Frames ${T().start} to ${Math.max(T().start, T().end)} are baked, ${!defaults && packs() ? "one after the other" : "one file for each"}.` : "One file is baked. Animate the fractal on the Fractal page to bake a sequence.", { when: () => !defaults }),
      note("Nothing moves yet, so all of them will be the same.", { when: () => !defaults && isAnim() && !anyMoves() }),
      !defaults && buttons([{ label: "Bake one file instead", do: () => edit(null, () => setAnimated(false)) }], { when: () => isAnim() && !anyMoves() }),
      !defaults && note("Only the rotation moves. The same can be had with one file: bake without animation, then turn the volume with keyframes on the Scene page.", { when: () => { const m = isAnim() ? CHANS.filter(isMoving) : []; return m.length && !meshMoves() && m.every(k => k.startsWith("rotation_")); } }),
      !defaults && check({ label: "Pack each frame, then delete it", names: "fractal.packFrames", off: () => !isAnim(), get: () => !!F().packFrames, set: v => edit(null, () => { F().packFrames = v; }) }),
      number({ label: "Every Nth frame", none: 1, some: 2, min: 1, slider: false, step: 1, whole: true, off: () => !animated(), ...P("step") }),
      check({ label: "Skip frames that are already there", off: single, ...P("resume") }),
      check({ label: "Write a table of the results (.csv)", adv: true, off: single, ...P("report") }),
      number({ label: "ZIP every … frames", none: 0, some: 24, min: 0, slider: false, step: 1, whole: true, adv: true, off: single, ...P("zip_every") }),
      number({ label: "ZIP every … GB", none: 0, some: 10, min: 0, slider: false, step: 1, adv: true, off: single, ...P("zip_every_gb") }),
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
