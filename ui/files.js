// Opening, saving and importing projects, and the menus at the top.
import { openGuide } from "./guide.js";
import { home, pref } from "./prefs.js";
import { hidden, editorOf } from "./layout.js";
import "./hints.js";
import { entry, provide, shortcutList } from "./shortcuts.js";
import { openSettings, startDoc } from "./settings.js";
import { S, $, h, api, emit, dialog, toast, complain, pick, clearUndo, undo, redo, canUndo, canRedo, baseName, dirName, bytes, touch, refresh, on, history, limits, quietly, snapshot, markSaved, markChanged } from "./core.js";
import { View, thumbnail, liveScene, ensureDraft, isBaked, contentKey } from "./viewport.js";
import { addFractal, addVolume } from "./page_scene.js";
import { importCube, applyCube, importMesh, renewMesh } from "./page_fractal.js";
import { SPEC, A, T } from "./channels.js";
import { hasEffects, effectsKey } from "./effects.js";
import { cleanRate } from "./time.js";
import { codeShown } from "./code.js";
import { openFind } from "./find.js";
import { packing, packChoices, packsLarge, useWhole, projectFiles } from "./pack.js";
import { checkPack, checkExport, keyLoose } from "./checks.js";

let session = 0;
// Fills in what an older or hand-written project leaves out.
function complete(d) {
  const f = d.fractal ||= {};
  f.settings ||= {}; f.curves ||= {}; f.animated ||= false;
  if (renewMesh(f)) setTimeout(() => toast("This project was made with an older Fractalize. Its mesh now uses the closest of the new reliefs."), 400);
  for (const k of Object.keys(f.settings)) if (!SPEC[k] && !k.startsWith("in_")) delete f.settings[k];
  d.scene ||= structuredClone(S.hello.defaults.scene);
  return d;
}
// Makes a project the open one.
export function use(d, { path = "", name = "Untitled", dirty = false } = {}) {
  S.doc = complete(d); S.path = path; S.name = name; S.project = ++session;
  if (d.view) Object.assign(View, d.view, { camera: false, lock: false });
  S.frame = S.doc.scene.timeline.current || S.doc.scene.timeline.start;
  S.selection = S.doc.scene.volumes[0]?.id || "camera";
  emit("loaded");
  clearUndo();
  dirty ? markChanged() : markSaved();
  S.savedAt = 0;
  refresh(true);
}
// plain: without the person's own defaults, for files that expect the factory's.
export async function newProject(plain) {
  const d = plain ? { fractal: {}, scene: structuredClone(S.hello.defaults.scene) } : startDoc(), graph = !plain && pref("start").graph;
  use({ app: "QuasiVol Studio", format: 1, ...d });
  await addFractal();
  if (graph) S.doc.scene.volumes[0].graph = structuredClone(graph);
  clearUndo();
  markSaved();
  if (!plain) emit("page", pref("startPage"));
  refresh(true);
}
export async function mayLeave() {
  if (!S.dirty) return true;
  const a = await dialog("Save your changes?", h("p", {}, `“${S.name}” has changes that aren't saved.`), [["Cancel", undefined], ["Don't save", "no"], ["Save", "yes", "primary"]]);
  return a === "no" || (a === "yes" && await save());
}
// Opens a project or a .config file. asked: changes to the open one were already asked about.
export async function open(path, asked) {
  try {
    if (!asked && !(await mayLeave())) return;
    path ||= await pick({ title: "Open a project", types: ["quasi", "voltracer", "config"], start: S.path ? dirName(S.path) : home() });
    if (!path) return;
    if (/\.config$/i.test(path)) return void (await importConfig(path));
    const r = await api("open", { path }), title = r.example ? r.doc.title || baseName(path) : baseName(path).replace(/\.\w+$/, "");
    if (r.example) delete r.doc.view;
    use(r.doc, { path: r.doc.path || "", name: title, dirty: false });
    if (S.path && pref("undoKeep")) await api("history", { path: S.path }).then(h => { if (h.data && history.load(S.doc, h.data)) refresh(); }).catch(() => {});
    if (r.example && r.doc.about) toast(r.doc.about);
    for (const n of r.notes) toast(n);
    if (!S.doc.scene.volumes.length && Object.keys(S.doc.fractal.settings).length) { await addFractal(); markSaved(); }
  } catch (e) { complain(e); }
}
// Settings files of BulbC++, the first version of the fractal part of this app.
async function importConfig(path) {
  const d = await api("cube", { path });
  await newProject(true);
  S.name = baseName(path).replace(/\.\w+$/, "");
  const st = d.settings || {}, f = S.doc.fractal;
  for (const [k, v] of Object.entries(st)) if ((SPEC[k] || k.startsWith("in_")) && v !== "" && !["output", "config", "frames", "fps"].includes(k)) f.settings[k] = v;
  if (st._mode === "anim") {
    const m = /(-?\d+)\D+(-?\d+)/.exec(st.frames || "") || [0, 1, 120], t = S.doc.scene.timeline;
    f.animated = true; t.start = +m[1]; t.end = +m[2]; t.fps = cleanRate(+st.fps);
  }
  for (const [k, c] of Object.entries(d.editor?.curves || {})) if (SPEC[k] || k.startsWith("in_")) f.curves[k] = c;
  emit("loaded");
  if (d.placement) applyPlacement(d.placement, !!d.settings);
  if (d.volume?.path) f.output = d.volume.path;
  markChanged();
  refresh(true);
  toast("Imported the settings. Save the project to keep them as a .quasi file.", "good");
}
function applyPlacement(p, hasSettings) {
  const keep = structuredClone(S.doc.fractal);
  applyCube({ placement: p });
  // The file's own rotation settings may be formulas or curves, which say more than sampled keyframes.
  if (hasSettings) for (const k of ["rotation_x", "rotation_y", "rotation_z"]) { S.doc.fractal.settings[k] = keep.settings[k]; if (keep.settings[k] === undefined) delete S.doc.fractal.settings[k]; if (keep.curves[k]) S.doc.fractal.curves[k] = keep.curves[k]; else delete S.doc.fractal.curves[k]; }
  if (hasSettings) S.doc.fractal.animated = keep.animated;
  emit("loaded");
}

// Saves the project, and packs what is chosen in Scene Config. as: under another name.
export async function save(as) {
  try {
    const has = S.doc.scene.volumes.some(v => v.path) || isBaked() || S.doc.scene.environment.hdriPath || S.doc.fractal.settings.mesh || S.doc.fractal.settings.kernel;
    if (await losesPacked(packing()) && !(await unpack("They exist only inside a project file. To save without packing, copy them out first."))) return false;
    let path = S.path, pack = packing();
    if (as || !path) {
      if (has) {
        const choices = packChoices(pack);
        if (!(await dialog("Save the project", choices.el, [["Cancel", undefined], ["Continue", true, "primary"]]))) return false;
        pack = choices.read();
      }
      path = await pick({ mode: "save", title: "Save the project", types: ["quasi"], name: S.name + ".quasi", start: S.path ? dirName(S.path) : home() });
      if (!path) return false;
    }
    if (packsLarge(pack) && (await checkPack(pack)) !== true) return false;
    const doc = withView(whole());
    doc.pack = pack;
    quietly(() => { S.doc.pack = pack; });
    const at = { project: S.project, doc: snapshot() };
    S.saving = true; refresh();
    const r = await api("save", { path, doc, pack, thumbnail: thumbnail() });
    if (r.job) return await new Promise(done => { waiting.set(r.job, ok => { done(ok); }); savedInfo.set(r.job, at); });
    saved(r, at);
    return true;
  } catch (e) { complain(e); return false; } finally { S.saving = false; refresh(); }
}
// ---- baking into the project file, frame by frame (from the Bake page)
// Where the project is. One without a file gets one first. null: the person changed their mind.
export async function projectPlace() {
  if (S.path) return S.path;
  const p = await pick({ mode: "save", title: "Save the project with its frames as", types: ["quasi"], name: S.name + ".quasi", start: home() });
  return p ? p.replace(/(\.quasi)?$/i, ".quasi") : null;
}
// The project as the bake will save it: like save(), but the fractal is what is being made.
export async function projectToBake(path) {
  quietly(() => { S.doc.pack = { ...packing(), sequences: true }; });
  if (await losesPacked(packing())) throw new Error("A packed volume would be left out. Tick its kind under What to pack in Scene Config.");
  const doc = whole(), f = doc.scene.volumes.find(v => v.id === "fractal");
  if (!f) throw new Error("The fractal isn't in the scene. Add it on the Scene page first.");
  f.path = "baking:";
  const [a, b] = [T().start, Math.max(T().start, T().end)];
  doc.fractal.baked = { path: "", key: contentKey(), animated: true, first: a, last: b };
  if (hasEffects()) doc.fractal.baked.lightning = effectsKey();
  return { path, doc: withView(doc), what: packing(), thumbnail: thumbnail() };
}
on("save-quietly", () => { if (S.path && S.dirty) save(); });
on("saved-by-bake", ({ r, at }) => { saved(r, at, `${r.frames} frames are baked and packed into ${baseName(r.path)} (${bytes(r.bytes)}).`); if (!S.dirty) api("autosave", { clear: true }).catch(() => {}); });
const withView = doc => { doc.scene.timeline.current = S.frame; doc.view = { target: View.target, distance: View.distance, angles: View.angles, focal: View.focal, hidden: [...A.hidden], locked: [...A.locked], closed: [...A.closed] }; return doc; };
const waiting = new Map(), savedInfo = new Map();
// After saving: takes over the new name and the new places of packed files.
function saved(r, at, say = `Saved ${baseName(r.path)} (${bytes(r.bytes)}).`) {
  if (at.project !== S.project) return;
  S.path = r.path; S.name = baseName(r.path).replace(/\.quasi$/i, ""); S.savedAt = Date.now();
  // Packed volumes are read from the project from now on.
  takePaths(r.doc); putPaths(r.doc, at.doc);
  markSaved(at.doc);
  if (pref("undoKeep")) api("history", { path: S.path, data: history.save(S.doc), limit: limits.bytes }).catch(complain);
  toast(say, "good");
  refresh(true);
}
on("job-end", j => {
  if (j.kind !== "save" && j.kind !== "unpack") return;
  if (j.kind === "save" && j.state === "done") saved(j.result, savedInfo.get(j.id));
  if (j.state === "done") api("forget", { id: j.id });
  waiting.get(j.id)?.(j.state === "done", j); waiting.delete(j.id);
});
on("loaded", () => {
  // Reopening: the fractal's file in the scene is the baked one, also when it is packed.
  const v = S.doc.scene.volumes.find(x => x.id === "fractal"), b = S.doc.fractal.baked;
  if (v && v.path) { if (b) b.path = v.path; v.path = ""; }
});

const packedOnes = () => [...S.doc.scene.volumes.map(v => v.path), isBaked() ? S.doc.fractal.baked.path : "", S.doc.scene.environment.hdriPath].filter(p => p && p.includes("::"));
// The project as a file has it: the baked fractal is a volume like the others.
function whole() {
  const doc = structuredClone(S.doc), f = doc.scene.volumes.find(v => v.id === "fractal");
  if (f) f.path = isBaked() ? doc.fractal.baked.path : "";
  return doc;
}
useWhole(whole);
// Whether something would be left out that exists only inside the project file.
async function losesPacked(pack) {
  return packedOnes().length > 0 && (await projectFiles()).some(f => f.inside && !pack[f.kind]);
}
// Copies the packed volumes out of the project, into files other programs can read.
async function unpack(why) {
  if (!packedOnes().length) return true;
  if (why && !(await dialog("The volumes are packed", h("p", {}, why), [["Cancel", undefined], ["Choose a folder…", true, "primary"]]))) return false;
  const folder = await pick({ mode: "folder", title: "Unpack the volumes into this folder", start: S.path ? dirName(S.path) : home() });
  if (!folder) return false;
  const at = S.project, r = await api("unpack", { doc: whole(), folder });
  return new Promise(done => waiting.set(r.job, (ok, j) => {
    if (ok && at === S.project) {
      takePaths(j.result.doc);
      
      touch(true);
      toast("Unpacked. The project uses these files once you save it.", "good");
    }
    done(ok && at === S.project);
  }));
}
const takePaths = doc => quietly(() => putPaths(doc, S.doc));
function putPaths(doc, to) {
  for (const v of doc.scene.volumes) { const mine = to.scene.volumes.find(x => x.id === v.id); if (!mine) continue; if (v.id === "fractal") { if (v.path && to.fractal.baked) to.fractal.baked.path = v.path; } else mine.path = v.path; }
  if (doc.scene.environment) to.scene.environment.hdriPath = doc.scene.environment.hdriPath;
}

// The rotation a volume was baked with is in the volume, where the other programs' scripts can't see it.
const placed = () => { const s = liveScene(true); for (const v of s.volumes) v.bakedRotation = S.bounds[v.id]?.baked || [0, 0, 0]; return s; };
// False: the person wants to look at something first.
async function readyFor(program) {
  const go = await checkExport(program);
  if (go === "key") keyLoose();
  return go === true || go === "key";
}
// Builds the scene in Blender and saves it as a .blend.
async function toBlender() {
  if (!(await readyFor("Blender"))) return;
  if (!(await unpack("Blender can only read volumes that are files of their own. Copy them out of the project first?"))) return;
  const p = await pick({ mode: "save", title: "Save as a Blender file", types: ["blend"], name: S.name + ".blend", start: S.path ? dirName(S.path) : home() });
  if (!p) return;
  await ensureDraft();
  const s = placed();
  if (!isBaked() && s.volumes.some(v => v.id === "fractal") && !(await dialog("The fractal isn't baked yet", h("p", {}, "Blender would get the low-resolution draft, which is deleted when this app closes. Bake first for the real one."), [["Cancel", undefined, "primary"], ["Use the draft", true]]))) return;
  await api("blender", { scene: s, frame: S.frame, path: /\.blend$/i.test(p) ? p : p + ".blend", open: pref("openBlender") });
  if (!pref("openBlender")) toast("Making the Blender file…");
}
async function getTools(what) {
  const blender = what === "blender", p = await pick({ mode: "save", title: blender ? "Save the Blender add-on" : "Save the Maya tools", types: [blender ? "zip" : "py"], name: blender ? "quasivol_blender_addon.zip" : "quasivol_maya.py", start: home() });
  if (!p) return;
  const { path } = await api("tools", { for: what, path: p });
  const steps = blender ? ["In Blender, choose Edit > Preferences > Add-ons.", "Open the small menu at the top right, choose Install from Disk…, and pick this file.", "File > Import now opens QuasiVol projects, and the sidebar (N) has a QuasiVol tab."]
    : ["In Maya, open Windows > General Editors > Script Editor.", "Load this file in a Python tab and run it.", "A QuasiVol menu appears. It opens projects and saves a cube."];
  if (await dialog(`Saved ${baseName(path)}`, h("ol", {}, steps.map(s => h("li", {}, s))), [["Show the file", "show"], ["Done", undefined, "primary"]])) api("reveal", { path });
}
// Saves a script that builds the scene in Maya.
async function toMaya() {
  if (!(await readyFor("Maya"))) return;
  if (!(await unpack("Maya can only read volumes that are files of their own. Copy them out of the project first?"))) return;
  await ensureDraft();
  const s = placed();
  const p = await pick({ mode: "save", title: "Save a script for Maya", types: ["py"], name: S.name + "_maya.py", start: S.path ? dirName(S.path) : home() });
  if (!p) return;
  await api("maya", { scene: s, path: /\.py$/i.test(p) ? p : p + ".py" });
  toast("Saved. In Maya, open the Script Editor, load this file in a Python tab and run it.", "good");
}
// A menu of the top bar. items: a function, so that it is up to date each time it opens.
function menu(id, items) {
  const b = $(id);
  const show = () => {
    closeMenus();
    const m = h("div", { class: "popup menu", role: "menu" }, items().filter(Boolean).map(i => i === "-" ? h("hr") : i.title ? h("b", {}, i.title) : h("button", { type: "button", role: i.on === undefined ? "menuitem" : "menuitemcheckbox", "aria-checked": i.on === undefined ? null : String(i.on), disabled: i.off, title: i.hint || "", onclick: () => { closeMenus(); Promise.resolve(i.do()).catch(complain); } }, h("span", {}, i.on === undefined ? null : h("i", { class: "tick", "aria-hidden": "true" }), i.label), i.keys ? h("kbd", {}, i.keys) : null)));
    document.body.append(m);
    const r = b.getBoundingClientRect();
    m.style.left = Math.min(r.left, innerWidth - m.offsetWidth - 8) + "px"; m.style.top = r.bottom + 4 + "px"; m.style.maxHeight = innerHeight - r.bottom - 16 + "px";
    b.setAttribute("aria-expanded", "true"); m.dataset.of = id;
    m.querySelector("button:not(:disabled)")?.focus();
    m.onkeydown = e => { const l = [...m.querySelectorAll("button:not(:disabled)")], k = l.indexOf(document.activeElement); if (e.key === "ArrowDown") l[(k + 1) % l.length].focus(); else if (e.key === "ArrowUp") l[(k - 1 + l.length) % l.length].focus(); else if (e.key === "Escape") { closeMenus(); b.focus(); } else return; e.preventDefault(); e.stopPropagation(); };
  };
  b.onclick = () => document.querySelector(`.menu[data-of="${id}"]`) ? closeMenus() : show();
}
function closeMenus() { document.querySelectorAll(".menu").forEach(m => { $(m.dataset.of).setAttribute("aria-expanded", "false"); m.remove(); }); }
provide("app", {
  "file.new": async () => { if (await mayLeave()) await newProject(); }, "file.open": () => open(), "file.save": () => save(), "file.saveAs": () => save(true),
  "file.unpack": () => packedOnes().length ? unpack() : toast("This project has no packed volumes."),
  "file.volume": () => { emit("page", "scene"); return addVolume(); }, "file.cube": () => { emit("page", "fractal"); return importCube(); }, "file.mesh": () => { emit("page", "fractal"); return importMesh(); },
  "file.code": () => emit("page", "code"), "file.blender": toBlender, "file.maya": toMaya, "edit.undo": undo, "edit.redo": redo, "edit.settings": () => openSettings(), "help.find": openFind, "help.guide": () => openGuide(), "help.keys": keysHelp, "help.blender": () => getTools("blender"), "help.maya": () => getTools("maya"),
});
const e = (id, more) => entry("app", id, more);
// The menus of the top bar.
export function initFiles() {
  menu("m_file", () => [e("file.new"), e("file.open"), "-", e("file.save"), e("file.saveAs"), packedOnes().length ? e("file.unpack") : null, "-",
    e("file.mesh"), e("file.volume"), e("file.cube"), "-", e("file.code"), codeShown() ? { label: "Hide the Code page", hint: "Takes the Code page out of the row at the top. Open files and their text are kept.", do: () => emit("hide-code") } : null, "-", e("run.mesh"), e("file.blender"), e("file.maya"),
    ...(S.settings.recent?.length ? ["-", { title: "Recent" }, ...S.settings.recent.slice(0, 6).map(p => ({ label: baseName(p), hint: p, do: () => open(p) }))] : [])]);
  menu("m_edit", () => [e("edit.undo", { off: !canUndo() }), e("edit.redo", { off: !canRedo() }), "-", e("edit.settings")]);
  menu("m_view", () => [e("view.config", { on: !!S.config }), "-", e("view.timeline", { on: editorOf() === "timeline" }), e("view.graph", { on: editorOf() === "graph" }), e("view.nodes", { on: editorOf() === "nodes" }), e("view.edits", { on: pref("editOverlay") }), "-", e("view.side", { label: hidden("hideSide") ? "Show the side panel" : "Hide the side panel" }), e("view.dock", { label: editorOf() ? "Hide the bottom editor" : "Show the bottom editor" }), e("view.advanced", { label: pref("allAdvanced") ? "Show advanced settings only where ticked" : "Show every advanced setting" }), "-",
    e("view.preview"), document.fullscreenEnabled ? e("view.full", { label: document.fullscreenElement ? "Leave full screen" : "Full screen" }) : null, e("view.reset"), "-", ...["fractal", codeShown() && "code", "bake", "scene", "shading", "render"].filter(Boolean).map(p => e("page." + p))]);
  menu("m_examples", () => [...S.hello.examples.map(x => ({ label: x.title, hint: x.about, do: () => open(x.path) }))]);
  menu("m_help", () => [e("help.find"), "-", e("help.guide"), e("help.keys"), "-", e("help.blender"), e("help.maya"), "-", { label: `About QuasiVol Studio ${S.hello.version}`, hint: "Version, license and what the app found on this computer.", do: about }]);
  document.addEventListener("pointerdown", e => { if (!e.target.closest(".menu, .menubutton")) closeMenus(); });
  // A rescue copy of work that isn't saved, with its undo steps.
  let kept = "", at = Date.now();
  setInterval(() => {
    const every = pref("autosave");
    if (!every || Date.now() - at < every * 1000 - 500) return;
    at = Date.now();
    if (!S.dirty || !S.doc) return;
    const t = JSON.stringify(S.doc);
    if (t !== kept) { kept = t; const doc = whole(); doc.path = S.path; api("autosave", { doc, name: S.name, time: Date.now(), history: pref("undoKeep") ? history.save(S.doc) : null }).catch(() => {}); }
  }, 1000);
}
// Offers the work that wasn't saved when the app last closed.
export async function offerRestore() {
  const a = S.hello.autosave;
  if (!a) return false;
  const yes = await dialog("Restore your work?", h("p", {}, `“${a.name}” wasn't saved when the app closed on ${new Date(a.time).toLocaleString()}.`), [["Discard", false], ["Restore", true, "primary"]]);
  if (!yes) { api("autosave", { clear: true }); return false; }
  const r = await api("open", { autosave: true });
  use(r.doc, { path: r.doc.path || "", name: a.name, dirty: true });
  if (r.history) history.load(S.doc, r.history);
  return true;
}
function keysHelp() {
  dialog("Keyboard and mouse", [h("p", { class: "note" }, "An editor's shortcuts work while the pointer is over it. You can change them all in the settings."), ...shortcutList().flat()], [["Change shortcuts…", "settings"], ["Close", undefined, "primary"]], { wide: true }).then(a => a && openSettings("Keyboard"));
}
function about() {
  dialog("QuasiVol Studio", [h("p", {}, `Version ${S.hello.version}. Fractals as volumes: calculate them, light them, render them.`), h("p", { class: "note" }, "Free software under the MIT license. The notices for the parts made by others are in the guide, under “Work by others”."), h("p", { class: "note" }, `Runs on: ${S.hello.devices.map(d => d.name).join(", ")}. Denoiser: ${S.hello.denoiser ? "found" : "not installed"}. Blender: ${S.hello.blender ? "found" : "not installed"}.`)], [["Close", undefined, "primary"]]);
}
export { closeMenus };
