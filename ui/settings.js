// The settings panel. The defaults for new projects are edited with the very
// same controls as the Fractal and Render pages, so none is missing here.
import { S, h, api, clone, scoped, dialog, toast, complain, bytes, on, refresh, history } from "./core.js";
import { Panel, allPanels, number, select, check, path, note, buttons, custom } from "./controls.js";
import { FACTORY, accent, pref, setPref, unsaved, saveDefaults, revertPrefs, factoryPrefs } from "./prefs.js";
import { codeOptions } from "./page_code.js";
import { SHORTCUTS, AREAS, keysOf, setKeys, clashes, comboOf, pretty } from "./shortcuts.js";
import { renderPanels } from "./page_render.js";
import { fractalPanels } from "./page_fractal.js";
import { bakePanels } from "./page_bake.js";
import { configPanels } from "./page_config.js";
import { packPanel } from "./pack.js";
import { quieted, allWarnings } from "./checks.js";
import { fractalVolume } from "./viewport.js";
import { CHANNELS, SPEC, isMoving } from "./channels.js";
import { MODES } from "./curves.js";
import { HINTS, COMMAND_HINTS } from "./hints.js";
import { modeName, HANDLE_OPTS } from "./graph.js";
import { resetLayout } from "./layout.js";
import { exportSettings, installSettings } from "./settings_file.js";

// ---------- what a new project starts with ----------
const PARTS = ["render", "output", "bloom", "timeline", "camera", "environment"];
const differs = (a, b) => JSON.stringify(a) !== JSON.stringify(b);
// The scene and settings of a new project: the factory's, with the person's changes.
export function startDoc() {
  const s = pref("start"), scene = clone(S.hello.defaults.scene);
  for (const k of PARTS) Object.assign(scene[k], clone(s[k] || {}));
  if (s.lights) scene.lights = clone(s.lights);
  return { fractal: { settings: { ...s.fractal }, curves: {}, animated: !!s.animated }, scene };
}
// Keeps how new projects begin: only what differs from the factory settings.
function keepStart(doc, more = {}) {
  const base = S.hello.defaults.scene, out = { ...pref("start"), ...more };
  for (const k of PARTS) { const d = Object.fromEntries(Object.entries(doc.scene[k]).filter(([n, v]) => differs(v, base[k][n]))); if (Object.keys(d).length) out[k] = d; else delete out[k]; }
  if (differs(doc.scene.lights, base.lights)) out.lights = clone(doc.scene.lights); else delete out.lights;
  const f = Object.fromEntries(Object.entries(doc.fractal.settings).filter(([k, v]) => SPEC[k] && v !== "" && String(v) !== SPEC[k].default));
  if (Object.keys(f).length) out.fractal = f; else delete out.fractal;
  if (doc.fractal.animated) out.animated = true; else delete out.animated;
  setPref("start", out);
}
// Makes the open project's settings the start of new ones.
function takeValues() {
  const d = clone(S.doc), now = startDoc();
  now.fractal.settings = Object.fromEntries(Object.entries(d.fractal.settings).filter(([k]) => !["output", "frames", "config"].includes(k) && !(CHANNELS[k] && isMoving(k))));
  for (const k of ["render", "output", "bloom"]) now.scene[k] = d.scene[k];
  now.scene.output.folder = "";
  now.scene.timeline = { ...now.scene.timeline, ...Object.fromEntries(["fps", "interpolation", "playback", "speed", "display"].map(k => [k, d.scene.timeline[k]])) };
  keepStart(now);
  toast("New projects will start with the values of this one.", "good");
}
function takeScene() {
  const d = clone(S.doc.scene), now = startDoc(), v = fractalVolume();
  for (const k of ["camera", "environment"]) now.scene[k] = d[k];
  now.scene.camera.keys = []; now.scene.lights = d.lights.map(l => ({ ...l, keys: [] }));
  keepStart(now, v ? { graph: clone(v.graph) } : {});
  toast("New projects will start with these lights, camera, surroundings and material.", "good");
}

// ---------- the panel ----------
const P = (key, make, o) => make({ ...o, get: () => pref(key), set: v => { setPref(key, typeof FACTORY[key] === "number" ? +v : v); refresh(); } });
const seconds = [[0, "Off"], [5, "Every 5 seconds"], [20, "Every 20 seconds"], [60, "Every minute"], [300, "Every 5 minutes"]];
const found = (what, missing) => note(() => { const p = what(); return p ? "Found: " + p : missing; });

// The list of shortcuts, in which each can be changed.
function keyboard() {
  const box = h("div", {});
  let waiting = null;
  const stop = () => { waiting = null; draw(); };
  function catchKey(c, i, e) {
    e.preventDefault(); e.stopPropagation();
    if (e.key === "Escape" && !e.shiftKey) return stop();
    const k = comboOf(e), keys = [...keysOf(c)];
    if (!k) return;
    if ((k === "Backspace" || k === "Delete") && keys[i] !== undefined && !c.keys.includes(k)) keys.splice(i, 1); else keys[i] = k;
    waiting = null;
    const other = clashes(c, k);
    setPref("keys", setKeys(c, keys.filter((x, n) => x && keys.indexOf(x) === n)));
    if (keys.includes(k) && other.length) toast(`${pretty(k)} is also used for “${other[0].label.replace("…", "")}”${other[0].area !== c.area ? " in the " + AREAS.find(a => a[0] === other[0].area)[1].toLowerCase() : ""}.`);
    draw();
  }
  function draw() {
    box.replaceChildren(...AREAS.flatMap(([area, title]) => [h("p", { class: "keyhead" }, title), ...SHORTCUTS.filter(c => c.area === area).map(c => {
      const keys = keysOf(c), own = !!pref("keys")[c.name];
      const key = (k, i) => { const on = waiting === c.name + i; const b = h("button", { type: "button", class: (on ? "wait " : "") + (own ? "own" : ""), title: "Click, then press the new keys. Backspace removes it, Esc leaves it.", "aria-label": `${c.label}: ${k ? pretty(k) : "no key"}`, onclick: () => { waiting = c.name + i; draw(); }, onkeydown: e => on && catchKey(c, i, e), onblur: () => { if (waiting === c.name + i) { waiting = null; setTimeout(draw); } } }, on ? "Press keys…" : k ? pretty(k) : "+"); if (on) setTimeout(() => b.focus()); return b; };
      return h("div", { class: "keyrow", title: COMMAND_HINTS[c.name] }, h("span", {}, c.label), ...keys.map(key), waiting === c.name + keys.length || !keys.length ? key("", keys.length) : h("button", { type: "button", class: "small", title: "Another shortcut for the same", "aria-label": "Add a shortcut for " + c.label, onclick: () => { waiting = c.name + keys.length; draw(); } }, "+"),
        own ? h("button", { type: "button", class: "small", title: "The usual shortcut again", "aria-label": "Reset the shortcut for " + c.label, onclick: () => { setPref("keys", setKeys(c, null)); draw(); } }, "↺") : null);
    })]));
  }
  let shown = "";
  return custom(box, () => { const k = JSON.stringify(pref("keys")); if (k !== shown || !box.childElementCount) { shown = k; if (!waiting) draw(); } });
}

// The parts of the settings window: [title, explanation, panels].
function sections() {
  const mac = !!window.webkit?.messageHandlers?.quasivol, U = { bytes: 0, count: 0 };
  const askUndo = () => api("history", {}).then(r => { Object.assign(U, r); redraw(); }).catch(() => {});
  askUndo();
  const scope = { doc: startDoc(), changed: () => keepStart(scope.doc) };
  resync = () => { if (differs(startDoc(), scope.doc)) scope.doc = startDoc(); };
  const make = fn => scoped(scope, fn), key = (p, k) => Object.assign(p, { key: k });
  const named = (title, rows, o = {}) => new Panel(title, rows, { key: "settings " + title, ...o });
  return [
    ["Look", "How the app looks and what it shows first.", [
      named("Appearance", [
        select({ label: "Color", options: [["usual", "Lime green"], ["custom", "Your own"]], get: () => accent() === FACTORY.accent ? "usual" : "custom", set: v => v === "usual" ? setPref("accent", FACTORY.accent) : own.el.querySelector("input").click() }),
        own,
        mac ? P("scale", select, { label: "Size of everything", options: [75, 90, 100, 110, 125, 150].map(x => [x, x + "%"]) }) : note("To make everything larger or smaller, use your browser's zoom."),
        P("motion", check, { label: "Small animations" }),
        P("tips", select, { label: "Descriptions like this one", options: [[150, "At once"], [500, "After a moment"], [1200, "After a longer rest"], [0, "Never"]] }),
      ]),
      named("Layout", [
        P("startPage", select, { label: "Start on the page", options: [["fractal", "Fractal"], ["bake", "Bake"], ["scene", "Scene"], ["shading", "Shading"], ["render", "Render"]] }),
        P("startPreview", select, { label: "Fractal page shows", options: [["sketch", "The instant sketch"], ["volume", "The real volume"]] }),
        P("allAdvanced", check, { label: "Always show every advanced setting" }), P("outlines", check, { label: "Show outlines and handles in the scene" }),
        P("editOverlay", check, { label: "Edit overlay: show what each edit changed" }),
        note("Drag the lines between the panels to resize them. Their sizes are remembered by themselves."), buttons([{ label: "Reset the panel sizes", do: resetLayout }]),
      ]),
    ]],
    ["Live view", "What runs while you work. Final renders and bakes have their own settings.", [
      named("Speed and sharpness", [
        P("device", select, { label: "Calculate on", options: () => [["auto", "Automatic"], ...S.hello.devices.map(d => [d.id, d.name])] }),
        P("threads", number, { label: "Processor threads", names: "app.threads", none: 0, some: 4, min: 0, slider: false, step: 1, whole: true, hint: `0 uses all ${S.hello.cpus}.`, show: true }),
        P("quality", select, { label: "Sharpness of the scene", options: [["half", "Half (fastest)"], ["standard", "Standard"], ["full", "Full"]] }),
        select({ label: "Draft of the fractal", options: [[96, "96 (fastest)"], [160, "160"], [256, "256"], [384, "384 (sharpest)"], [512, "512 (slow)"]], get: () => pref("draft"), set: v => { setPref("draft", +v); refresh(); } }),
        P("sketch", select, { label: "Sketch of the fractal", options: [["fast", "Fast"], ["standard", "Standard"], ["sharp", "Sharp"]] }),
      ]),
      named("Mouse", [P("turnSpeed", number, { label: "Turning speed", min: 20, max: 300, step: 5, whole: true, unit: "%" }), P("zoomSpeed", number, { label: "Zooming speed", min: 20, max: 300, step: 5, whole: true, unit: "%" })]),
      named("Keyframes", [
        P("keyMode", select, { label: "New keyframes are", options: MODES.map(m => [m, modeName(m)]) }), P("keyHandles", select, { label: "With handles", options: HANDLE_OPTS }),
        P("autoKey", check, { label: "Automatic keyframes" }), P("keySnap", check, { label: "Keep keyframes on whole frames" }), P("allHandles", check, { label: "Show the handles of every keyframe" }),
      ]),
    ]],
    ["New projects", "The fractal's settings and bake options every new project starts with. The open project stays as it is.", [
      named("Take over from the open project", [note("Set up a project the way you like it, then make it the starting point."), buttons([{ label: "Use its settings", do: () => { takeValues(); resync(); redraw(); } }, { label: "Use its scene", do: () => { takeScene(); resync(); redraw(); } }, { label: "Factory start", do: () => { setPref("start", {}); resync(); redraw(); } }])]),
      ...make(() => configPanels(true)).map(p => key(p, "defaults " + p.title)), ...make(() => [...allPanels(fractalPanels(true)).filter(p => p.rows.length), ...allPanels(bakePanels(true)).filter(p => p.rows.length)]).map(p => key(p, "defaults " + p.title)),
    ]],
    ["Rendering", "The image, quality and look every new project starts with.", [
      ...make(() => renderPanels(true)).map(p => key(p, "defaults " + p.title)),
      named("When you render", [P("unbaked", select, { label: "If the fractal isn't baked", options: [["ask", "Ask"], ["bake", "Bake it first"], ["draft", "Render the draft"]] })]),
      named("Without the window", [P("terminal", check, { label: "Show the progress in a terminal" })]),
    ]],
    ["Files and undo", "", [
      named("Saving", [
        P("folder", path, { label: "Folder that file windows open in", mode: "folder", placeholder: S.hello.documents }),
        select({ label: "Rescue copy of unsaved work", options: seconds, get: () => pref("autosave"), set: v => setPref("autosave", +v) }),
      ]),
      key(make(() => [packPanel(p => setPref("pack", p))])[0], "defaults pack"),
      named("Warnings", [note(() => quieted() ? `${quieted()} kind${quieted() === 1 ? " of warning is" : "s of warnings are"} switched off.` : "Every warning is on. A bake, render or save tells you first if something looks wrong."), buttons([{ label: "Show all warnings again", when: () => quieted() > 0, do: () => { allWarnings(); redraw(); } }])]),
      named("Undo", [
        P("undoKeep", check, { label: "Keep the undo steps for the next time a project is opened" }),
        P("undoMB", number, { label: "Undo cache, at most", min: 0.5, max: 50, step: 0.5, hardMax: 1000, unit: "MB" }),
        P("undoSteps", number, { label: "Steps, at most", min: 10, max: 2000, step: 10, whole: true }),
        note(() => `This project: ${history.past.length} steps, ${kb(history.size)}. Kept on this computer: ${kb(U.bytes)} for ${U.count} project${U.count === 1 ? "" : "s"}.`),
        buttons([{ label: "Empty the undo cache", do: async () => { await api("history", { clear: true }); askUndo(); } }]),
      ]),
    ]],
    ["Programs", "Found by themselves. Choose one only to use another.", [
      named("Blender", [P("blender", path, { label: "Program", types: S.hello.system === "macos" ? ["app"] : [], placeholder: "Found automatically" }), found(() => S.hello.blender, "Blender wasn't found."), P("openBlender", check, { label: "Open Blender when the file is made" })]),
      named("Formulas in other languages", [
        P("python", path, { label: "Python 3, with NumPy", placeholder: "Found automatically" }), found(() => S.hello.tools.python, "Python wasn't found. Install it from python.org."),
        P("cpp", path, { label: "C++ compiler", placeholder: "Found automatically" }), found(() => S.hello.tools.cpp, "No C++ compiler was found. Install Clang or GCC."),
        P("lean", path, { label: "Lean 4", placeholder: "Found automatically" }), found(() => S.hello.tools.lean, "Lean wasn't found. Install it with elan (see lean-lang.org)."),
        note(() => S.hello.trusted ? `${S.hello.trusted} formula file${S.hello.trusted === 1 ? " is" : "s are"} allowed to run without asking.` : "No formula files besides the included ones are allowed to run without asking."),
        buttons([{ label: "Ask again for all of them", when: () => S.hello.trusted > 0, do: async () => { const r = await api("settings", { forget: ["trusted", "followed"] }); Object.assign(S.hello, r.found); redraw(); } }]),
      ]),
      named("Code page", codeOptions()),
      named("Noise removal", [P("denoiser", path, { label: "Open Image Denoise library", placeholder: "Found automatically" }), found(() => S.hello.denoiser, "Open Image Denoise wasn't found, so noise can't be removed. The README explains how to add it."), note("A change here is used after the next start.")]),
    ]],
    ["Keyboard", "Click a shortcut and press other keys to change it.", [named("Shortcuts", [keyboard(), buttons([{ label: "All usual shortcuts again", when: () => Object.keys(pref("keys")).length > 0, do: () => setPref("keys", {}) }])])]],
  ];
}
const kb = n => n < 1e6 ? Math.round((n || 0) / 1000) + " KB" : bytes(n);
// The color picker for an accent of one's own.
const own = { label: "Your own color", el: h("div", { class: "row" }, h("span", { class: "gate" }), h("label", { for: "own_color" }, "Your own color"), h("input", { type: "color", id: "own_color", oninput: e => setPref("accent", e.target.value) })), refresh() { this.el.querySelector("input").value = pref("accent"); } };

let redraw = () => {}, resync = () => {};
// The rows of every section, for the search under Help: [section, panel, label, description].
export const settingRows = () => sections().flatMap(([title, , panels]) => panels.flatMap(p => (p.rows || []).filter(r => typeof r.label === "string" && r.label).map(r => [title, p.title, r.label, r.hint || HINTS[r.label] || ""])));
// Opens the settings window, at a section or with a search.
export function openSettings(where, find = "") {
  if (document.querySelector("dialog.settings")) return;
  const all = sections().map(([title, about, panels]) => ({ title, panels, el: h("section", { "aria-label": title }, h("h3", {}, title), about ? h("p", { class: "note" }, about) : null, panels.map(p => p.el)) }));
  const nav = h("nav", { "aria-label": "Sections" }), list = h("div", { class: "sections" }, all.map(s => s.el)), search = h("input", { type: "search", placeholder: "Find a setting", "aria-label": "Find a setting" }), state = h("p", { class: "note", role: "status" });
  const revert = h("button", { type: "button", title: HINTS["Revert settings"], onclick: () => { revertPrefs(); resync(); redraw(); toast("Back to your saved defaults."); } }, "Revert settings"), save = h("button", { type: "button", class: "primary", title: HINTS["Save defaults"], onclick: () => saveDefaults().then(() => { redraw(); toast("Saved. The app and new projects start with these settings.", "good"); }).catch(complain) }, "Save defaults");
  const factory = h("button", { type: "button", title: HINTS["Factory settings"], onclick: async () => { if (await dialog("Back to the factory settings?", h("p", {}, "Every setting here, with your shortcuts, goes back to how the app came. Your saved defaults stay until you press Save defaults."), [["Cancel", undefined], ["Factory settings", true, "primary"]])) { factoryPrefs(); resync(); redraw(); } } }, "Factory settings");
  const give = h("button", { type: "button", title: HINTS["Export settings…"], onclick: () => exportSettings().catch(complain) }, "Export settings…"), take = h("button", { type: "button", title: HINTS["Install settings…"], onclick: () => installSettings().then(done => { if (done) { resync(); redraw(); } }).catch(complain) }, "Install settings…");
  const d = h("dialog", { class: "settings", "aria-label": "Settings" }, h("header", {}, h("h2", {}, "Settings"), search, h("button", { type: "button", "aria-label": "Close", title: "Close the settings", onclick: () => close() }, "✕")), nav, list, h("footer", {}, factory, give, take, state, revert, save));
  const close = () => { stops.forEach(f => f()); redraw = () => {}; d.close(); d.remove(); if (unsaved().length) toast("These settings last until you quit. “Save defaults” keeps them."); refresh(true); };
  nav.append(...all.map(s => h("button", { type: "button", onclick: () => { search.value = ""; filter(); s.el.scrollIntoView(); mark(s); } }, s.title)));
  const mark = s => [...nav.children].forEach((b, i) => b.setAttribute("aria-current", all[i] === s));
  list.onscroll = () => { const top = list.getBoundingClientRect().top + 60; mark([...all].reverse().find(s => s.el.offsetParent && s.el.getBoundingClientRect().top <= top) || all[0]); };
  function filter() {
    const q = search.value.trim().toLowerCase();
    redraw();
    if (!q) return;
    for (const s of all) {
      let any = false;
      for (const p of s.panels) {
        const whole = p.title.toLowerCase().includes(q);
        let some = false;
        for (const r of p.rows) { const hit = whole || (r.el.textContent + " " + (r.el.dataset.tip || "")).toLowerCase().includes(q); r.el.classList.toggle("hidden", !hit); some ||= hit; for (const k of r.el.querySelectorAll?.(".keyrow") || []) k.classList.toggle("hidden", !whole && !k.textContent.toLowerCase().includes(q)); }
        p.el.classList.toggle("hidden", !some); if (some) p.el.open = true;
        any ||= some;
      }
      s.el.classList.toggle("hidden", !any);
    }
  }
  redraw = () => {
    for (const s of all) { s.el.classList.remove("hidden"); for (const p of s.panels) { p.el.classList.remove("hidden"); p.refresh(); for (const k of p.el.querySelectorAll(".keyrow.hidden")) k.classList.remove("hidden"); } }
    const n = unsaved().length;
    state.textContent = n ? "Changed. This lasts until you quit, unless you save it." : "These are your saved defaults."; save.disabled = !n; revert.disabled = !n; factory.disabled = !Object.keys(FACTORY).some(k => S.settings[k] !== undefined);
    for (const r of d.querySelectorAll("input[type=range]")) r.style.setProperty("--p", `${100 * (r.value - r.min) / (r.max - r.min || 1)}%`);
  };
  search.oninput = filter;
  const again = () => { if (!d.open) return; search.value ? filter() : redraw(); };
  const stops = [on("prefs", again), on("found", again)];
  d.addEventListener("cancel", e => { e.preventDefault(); close(); });
  document.body.append(d); d.showModal(); redraw();
  const first = all.find(s => s.title === where) || all[0];
  mark(first); if (where) first.el.scrollIntoView(); search.focus();
  if (find) { search.value = find; filter(); }
}
