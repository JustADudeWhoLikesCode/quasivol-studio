// Starts the page and ties its parts together.
import { headlessProject, showHeadless } from "./headless.js";
import { KEY_COLOR, S, $, h, tip, api, on, emit, edit, refresh, listen, complain, bytes, toast, saveState } from "./core.js";
import { C, T, F, CHANS, isMoving, initSpecs, isAnim, frameRange, setFrame, jumpKey, syncCurves, put, setAnimated } from "./channels.js";
import { allPanels } from "./controls.js";
import { hasEffects, effectCount } from "./effects.js";
import { initGraph, refreshGraph, fitView, graphModal, graphReady } from "./graph.js";
import { initSketch, drawSketch, lookFrom } from "./sketch.js";
import { View, initViewport, update, frames, frameSelected, toggleCamera, overlay, viewModal, selected, isBaked, usesOwn, surfaceProblem } from "./viewport.js";
import { initCatalog, initNodes, refreshNodes, fitNodes } from "./nodes.js";
import { fractalPanels } from "./page_fractal.js";
import { bakePanels, bake } from "./page_bake.js";
import { exportMesh } from "./mesh_export.js";
import { configPanels, forget } from "./page_config.js";
import { initTimeline, drawTimeline, timelineModal } from "./timeline.js";
import { setRange, setRate, rate, timecode, seconds } from "./time.js";
import { scenePanels, removeObject, duplicateObject } from "./page_scene.js";
import { renderPanels, shadingPanels, render, bakeThenRender } from "./page_render.js";
import { codePanels } from "./page_code.js";
import { initCode, enterCode, editUsed, codeShown } from "./code.js";
import { drawJobs } from "./jobs.js";
import { initFiles, newProject, open, offerRestore, mayLeave } from "./files.js";
import { openSettings } from "./settings.js";
import { initLayout, paintSliders, toggle, hidden, fullScreen, resetLayout, editorOf, switchEditor, toggleEditor } from "./layout.js";
import { provide, press, run, comboOf, keysOf, command } from "./shortcuts.js";
import { pref, setPref, applyPrefs } from "./prefs.js";
import { initPaint, painting, paintPanels, paintModal, stopPainting } from "./paint.js";
import "./view_menu.js";
import { initViewSettings, drawViewSettings } from "./view_settings.js";
import { surfaceOf } from "./solid.js";
import { initTips } from "./tips.js";
import { initFind } from "./find.js";
import { checkOldCopy } from "./checks.js";
import { initOverlay } from "./overlay.js";

let panels = [], shape = "", playing = false, preview = "sketch";
const customFormula = () => (F().settings.engine || "cpp") !== "cpp" || !!F().settings.kernel || !!F().settings.mesh;  // the sketch only knows the built-in formula
const showsSketch = () => S.page === "fractal" && preview === "sketch" && !customFormula() && !painting();
// On these pages the picture is only for looking: there is nothing to select or move.
const onShape = () => ["fractal", "code", "bake"].includes(S.page);
const opened = {};

let borrowed = false;  // the camera's view was only switched on for the Render page
// Goes to a page. The Render page looks through the camera, and gives the view back afterwards.
function setPage(p) {
  if (painting()) stopPainting();
  if (p === "render" && S.page !== "render" && !View.camera && S.doc) View.camera = borrowed = true;
  else if (p !== "render" && borrowed) { if (View.camera) View.camera = false; borrowed = false; }
  if (p === "code" && !codeShown()) { S.settings.layout = { ...S.settings.layout, codeTab: true }; saveState({}); }
  S.page = p; S.config = false;
  shape = "";
  refresh(true);
  if (editorOf() === "nodes") requestAnimationFrame(() => requestAnimationFrame(fitNodes));
  if (p === "code") enterCode().catch(complain);
}
function hideCode() {
  S.settings.layout = { ...S.settings.layout, codeTab: false }; saveState({});
  if (S.page === "code") setPage("fractal"); else refresh();
}
on("hide-code", hideCode); on("edit-formula", () => editUsed().catch(complain));
on("loaded", () => { borrowed = S.page === "render"; if (borrowed) View.camera = true; });
const MAKERS = { fractal: fractalPanels, code: codePanels, bake: bakePanels, scene: scenePanels, shading: shadingPanels, render: renderPanels, config: configPanels, paint: paintPanels };
// Makes the side panel anew, if the page or the selection changed. Panels stay open or closed as they were.
function buildPanels() {
  const s = selected(), place = painting() ? "paint" : S.config ? "config" : S.page, key = [place, S.selection, s && s.kind, s && s.o.kind, S.project, effectCount()].join();
  if (key === shape) return;
  shape = key;
  for (const p of allPanels(panels)) opened[S.lastPage + (p.as || p.title)] = p.el.open;
  S.lastPage = place;
  panels = MAKERS[place]();
  for (const p of allPanels(panels)) { const o = opened[place + (p.as || p.title)]; if (o !== undefined) p.el.open = o; }
  $("panels").replaceChildren(...panels.map(p => p.el));
  if (place === "paint") $("side_title").textContent = "Weight Paint";
  for (const b of $("tabs").children) {
    const on = b.dataset.page === place;
    b.setAttribute("aria-selected", on); b.tabIndex = on ? 0 : -1;
    b.classList.toggle("behind", !on && b.dataset.page === S.page);  // Scene Config is open over this page
    if (on) $("side_title").textContent = b.getAttribute("aria-label");
  }
}
// What comes next, at the foot of the side panel.
const AFTER = { fractal: "bake", code: "bake", bake: "scene", scene: "shading", shading: "render" }, SAYS = { bake: "Bake the volume", scene: "Place it in the scene", shading: "Give it colors", render: "Make the picture" };
function drawNext() {
  const to = AFTER[S.page], n = $("next");
  n.classList.toggle("hidden", !to || !!S.config || painting());
  if (!to || n.dataset.to === to) return;
  n.dataset.to = to;
  $("next_what").textContent = SAYS[to]; $("b_next").firstElementChild.textContent = "Next: " + to[0].toUpperCase() + to.slice(1);
}
// The strip of icons: a page, or the settings of the whole scene.
function openTab(p) {
  if (hidden("hideSide")) toggle("hideSide");
  if (p === "config") showConfig(true); else { setPage(p); $("side").scrollTop = 0; }
}
// The side panel shows the settings of the page, or those of the whole scene.
function showConfig(yes) {
  if (painting()) stopPainting();
  S.config = yes;
  if (yes && hidden("hideSide")) toggle("hideSide");
  refresh(true); $("side").scrollTop = 0;
}
on("structure", () => S.doc && buildPanels());
on("select", () => buildPanels());
on("page", p => setPage(PAGES.includes(p) ? p : "fractal"));
on("open-panel", t => { opened[S.page + t] = true; const open = list => list.some(p => { const here = p.title === t || open(p.inside); if (here) p.el.open = true; return here; }); open(panels); });
on("show-volume", () => { preview = "volume"; refresh(); });
on("show-sketch", () => { preview = "sketch"; refresh(); });
on("change", () => {
  if (!S.doc) return;
  syncCurves();
  const sketch = showsSketch(), open = editorOf(), graph = open === "graph", nodes = open === "nodes", line = open === "timeline";
  const hadNodes = !$("nodes").classList.contains("hidden"), was = $("view").classList.contains("hidden");
  $("sketchbox").classList.toggle("hidden", !sketch); $("view").classList.toggle("hidden", sketch);
  $("graphdock").classList.toggle("hidden", !graph); $("nodes").classList.toggle("hidden", !nodes); $("tldock").classList.toggle("hidden", !line);
  for (const id of ["dock", "splitter"]) $(id).classList.toggle("off", !graph && !nodes && !line);
  const moves = isAnim() || hasEffects() || !onShape() || (usesOwn() && F().baked.animated), count = isAnim() ? CHANS.filter(isMoving).length : 0;
  for (const b of $("editors").querySelectorAll("button")) b.setAttribute("aria-expanded", b.dataset.v === open);
  $("ed_count").textContent = count || ""; tip($("ed_count"), count === 1 ? "One setting moves" : `${count} settings move`);
  $("ed_hint").textContent = !open && !count && !moves && S.page === "fractal" ? "Make any setting move over time" : "";
  $("time").classList.toggle("hidden", !moves);
  $("seg_preview").classList.toggle("hidden", S.page !== "fractal" || customFormula() || painting()); $("sk_view").classList.toggle("hidden", !sketch);
  for (const id of ["seg_tool", "b_camera", "b_frame", "b_overlay", "b_pass"]) $(id).classList.toggle("hidden", sketch || ((onShape() || painting()) && id !== "b_frame" && (id !== "b_pass" || painting())));
  for (const b of $("seg_preview").children) b.setAttribute("aria-pressed", b.dataset.v === preview);
  for (const b of $("seg_tool").children) b.setAttribute("aria-pressed", b.dataset.v === View.tool);
  $("b_camera").setAttribute("aria-pressed", View.camera); $("b_overlay").setAttribute("aria-pressed", View.overlays); $("b_pass").value = View.show === "image" ? View.pass : View.show;
  drawViewSettings(sketch);
  for (const p of panels) p.refresh();
  drawNext();
  paintSliders();
  drawTime();
  if (sketch) drawSketch(playing);
  if (graph) refreshGraph();
  if (line) drawTimeline(playing);
  if (nodes) { refreshNodes(); if (!hadNodes) requestAnimationFrame(() => requestAnimationFrame(fitNodes)); }
  if (!sketch && was) { update(); frames(); }
  liveText();
});
// Whether the project is saved, next to its name. A click saves.
const shownSurface = () => { const v = S.doc.scene.volumes.find(x => x.id === S.selection && x.visible) || S.doc.scene.volumes.find(x => x.visible); return v && surfaceOf(v).mesh; };
let told = "";
on("drawn", () => {
  const m = $("savemark"), state = S.saving ? "saving" : S.dirty ? "changed" : S.path ? "saved" : "new", at = S.savedAt ? new Date(S.savedAt).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" }) : "";
  $("project").textContent = S.name; tip($("project"), S.path || "This project has no file yet.");
  if (m.dataset.state !== state) { m.dataset.state = state; m.textContent = { saving: "Saving…", changed: "Not saved", saved: "Saved", new: "New" }[state]; }
  tip(m, { saving: "The file is being written. You can go on working.", changed: `${S.path ? "There are changes that aren't in the file yet" : "This project has no file yet"}. Click to save.${pref("autosave") ? ` Until then a rescue copy is kept every ${pref("autosave")} seconds.` : ""}`,
    saved: `Everything is in the file${at ? `, saved at ${at}` : ""}.`, new: "Nothing has been changed yet, so there is nothing to lose. Click to save it as a file." }[state], m.textContent);
  document.title = (S.dirty ? "• " : "") + S.name + " – QuasiVol Studio";
  const now = JSON.stringify([S.name, S.dirty, S.path]);
  if (now !== told) { told = now; window.webkit?.messageHandlers?.quasivol?.postMessage({ mode: "project", name: S.name, changed: S.dirty, path: S.path }); }
});
// The line above the view, and the message in it when something keeps it from drawing.
function liveText() {
  const l = S.live, t = $("live_text"), m = $("view_msg"), view = !$("view").classList.contains("hidden");
  const problem = surfaceProblem() || l.error || (S.draft.error && !S.draft.busy && !isBaked() ? S.draft.error : "") || (S.draft.ask && !isBaked() ? "This formula hasn't been allowed to run." : "");
  const waiting = l.paused ? "Paused while the final render runs" : "";
  // The first part of a long message says it; the rest is what a compiler wrote.
  const say = (problem || waiting).split("\n\n")[0], fix = (F().settings.engine !== undefined || F().settings.kernel) && (/^The formula /.test(say) ? ["Edit the formula", "Opens the formula on the Code page, at the line with the mistake.", () => emit("edit-formula")] : /isn't installed/.test(say) ? ["Use C++ instead", "Calculates with the built-in C++ formula, which needs nothing else.", () => edit(null, () => { put("engine", "cpp"); put("kernel", ""); put("kernel_tool", ""); })] : null);
  if (m.dataset.say !== say + !!fix) {
    m.dataset.say = say + !!fix;
    const [first, ...rest] = say.split("\n");
    m.replaceChildren(first, ...(rest.length ? [h("code", {}, rest.join("\n"))] : []), ...(fix ? [h("button", { type: "button", title: fix[1], onclick: fix[2] }, fix[0])] : []));
  }
  m.classList.toggle("hidden", !view || !(problem || waiting));
  if (!view) { t.textContent = ""; return; }
  if (View.show !== "image") { const m = shownSurface(); t.textContent = S.draft.busy ? "Calculating a draft…" : m ? `${(m.c.length / 3).toLocaleString("en")} triangles` : "Finding the surface…"; return; }
  const draft = S.doc?.scene.volumes.some(v => v.id === "fractal" && v.visible) && !isBaked();
  t.textContent = [S.draft.busy && draft ? "Calculating a draft…" : draft ? "Draft" : "", l.phase && !l.paused ? l.phase + (l.fraction ? ` ${Math.round(l.fraction * 100)}%` : "") : "", l.samples ? `${l.samples} / ${l.target} samples` : "", l.memory ? bytes(l.memory) : "", l.device || ""].filter(Boolean).join(" · ");
  t.title = t.scrollWidth > t.clientWidth ? t.textContent : "";  // all of it, where there is no room
}
on("live", liveText); on("surface", liveText);

// ---------- time ----------
function drawTime() {
  $("t_auto").setAttribute("aria-pressed", !!pref("autoKey"));
  const [a, b] = frameRange(), same = (id, v) => { if ($(id) !== document.activeElement) $(id).value = v; };
  same("t_frame", S.frame); same("t_a", T().start); same("t_b", T().end); same("t_fps", T().fps);
  const other = T().display === "frames" ? "seconds" : T().display; $("t_time").textContent = b > a ? (other === "seconds" ? seconds : timecode)(S.frame) : "";
  if ($("t_play").dataset.on !== String(playing)) { $("t_play").dataset.on = playing; $("t_play").innerHTML = `<svg viewBox="0 0 16 16" aria-hidden="true"><path d="${playing ? "M4 2.500h3v11H4zM9 2.500h3v11H9z" : "M4 2.500v11l9-5.500z"}"/></svg>`; } $("t_play").setAttribute("aria-label", playing ? "Pause" : "Play"); $("t_play").disabled = b <= a;
  const cv = $("track"), W = cv.clientWidth, H = cv.clientHeight, d = devicePixelRatio || 1;
  if (!W) return;
  if (cv.width !== Math.round(W * d)) { cv.width = Math.round(W * d); cv.height = Math.round(H * d); }
  const g = cv.getContext("2d"), css = getComputedStyle(document.documentElement), x = f => 8 + (W - 16) * (b > a ? (f - a) / (b - a) : 0);
  g.setTransform(d, 0, 0, d, 0, 0); g.clearRect(0, 0, W, H);
  g.fillStyle = css.getPropertyValue("--raised"); g.beginPath(); g.rect(0, H / 2 - 4, W, 8); g.fill();
  g.fillStyle = KEY_COLOR;
  for (const f of keyFrames()) if (f >= a && f <= b) { g.save(); g.translate(x(f), H / 2); g.rotate(Math.PI / 4); g.fillRect(-3.4, -3.4, 6.8, 6.8); g.restore(); }
  g.fillStyle = css.getPropertyValue("--accent"); g.fillRect(x(Math.min(Math.max(S.frame, a), b)) - 1, 0, 2, H);
}
function keyFrames() {
  const s = !onShape() && selected(), all = new Set(s ? s.o.keys.map(k => k.frame) : []);
  if (onShape()) for (const c of Object.values(C())) for (const k of c.keys) all.add(Math.round(k.f));
  return [...all];
}
let t0 = 0, f0 = 1, shown = 0;  // when and where it started, and the frame that playing showed last
function play(yes) {
  const [a, b] = frameRange();
  playing = yes && b > a; t0 = performance.now(); f0 = Math.min(Math.max(S.frame, a), b);
  if (playing && T().playback === "once" && f0 === b) f0 = a;
  shown = S.frame;
  if (playing) requestAnimationFrame(tick);
  refresh();
}
// One moment of playback.
function tick(now) {
  if (!playing) return;
  const [a, b] = frameRange(), n = b - a + 1, how = T().playback;
  // Somebody went to another frame meanwhile, such as back to the start: it plays on from there.
  if (S.frame !== shown) { f0 = shown = Math.min(Math.max(S.frame, a), b); t0 = now; }
  const gone = Math.max(0, f0 - a + Math.floor((now - t0) / 1000 * rate() * (T().speed || 1)));
  if (n < 2) return play(false);
  const turn = 2 * n - 2, f = a + (how === "once" ? Math.min(gone, n - 1) : how === "bounce" ? (gone % turn < n ? gone % turn : turn - gone % turn) : gone % n);
  if (f !== S.frame) { S.frame = shown = f; refresh(); }
  if (how === "once" && f === b) return play(false);
  requestAnimationFrame(tick);
}
on("pause", () => play(false));
on("loaded", () => { playing = false; forget(); requestAnimationFrame(() => requestAnimationFrame(() => S.doc && isAnim() && fitView())); });
on("prefs", () => refresh());

// ---------- keyboard ----------
let over = "";
const PAGES = ["fractal", "code", "bake", "scene", "shading", "render"];  // in the order of the work
provide("app", {
  ...Object.fromEntries(PAGES.map(p => ["page." + p, () => setPage(p)])),
  "view.preview": () => { if (S.page !== "fractal") setPage("fractal"); preview = preview === "sketch" ? "volume" : "sketch"; refresh(); },
  "view.side": () => toggle("hideSide"), "view.dock": toggleEditor, "view.config": () => showConfig(!S.config || hidden("hideSide")), "view.timeline": () => switchEditor("timeline"), "view.graph": () => switchEditor("graph"), "view.nodes": () => switchEditor("nodes"), "view.full": fullScreen, "view.reset": resetLayout, "view.advanced": () => setPref("allAdvanced", !pref("allAdvanced")), "view.edits": () => setPref("editOverlay", !pref("editOverlay")), "view.viewopts": () => toggle("hideViewOpts"),
  "time.play": playKey, "time.previous": () => setFrame(S.frame - 1), "time.next": () => setFrame(S.frame + 1), "time.first": () => setFrame(frameRange()[0]), "time.last": () => setFrame(frameRange()[1]),
  "time.keyNext": () => jumpKey(1, keyFrames()), "time.keyPrevious": () => jumpKey(-1, keyFrames()),
  "run.bake": () => { setPage("bake"); return bake(); }, "run.mesh": () => { setPage("bake"); return exportMesh(bake); }, "run.estimateBake": () => { setPage("bake"); return bake({ estimate: true }); }, "run.bakeHeadless": () => { setPage("bake"); return bake({ headless: true }); }, "run.renderHeadless": () => { setPage("render"); return render({ headless: true }); }, "run.render": () => render(), "run.bakeRender": () => { setPage("render"); return bakeThenRender(); }, "run.estimateRender": () => render({ estimate: true }),
  "run.stop": () => { const on = Object.values(S.jobs).filter(j => j.state === "running"); if (!on.length) return toast("Nothing is running."); return Promise.all(on.map(j => api("stop", { id: j.id }))); },
});
provide("view", { duplicate: duplicateObject, delete: removeObject });
const LOOKING = new Set(["focus", "all", "front", "side", "top"]);
const inReach = c => c.area === "graph" ? graphReady() : c.area !== "view" || !(onShape() || painting()) || LOOKING.has(c.id);
// Space plays and pauses wherever the pointer clicked last. Only somebody who goes
// from control to control with Tab uses it to press the one they are on.
let tabbed = false;
const writes = el => !!el && (el.isContentEditable || el.tagName === "TEXTAREA" || (el.tagName === "INPUT" && ["text", "search", "url", "email", "password"].includes(el.type)));
const PRESSED = /^(BUTTON|SUMMARY|SELECT)$/, plays = (e, el) => comboOf(e) === "Space" && !writes(el) && !(tabbed && (PRESSED.test(el?.tagName) || el?.type === "checkbox" || el?.type === "color" || el?.getAttribute?.("role") === "option"));
function playKey() {
  const [a, b] = frameRange();
  if (b > a) return play(!playing);
  toast("There is only one frame, so nothing can play yet.", "", ["Make it 5 seconds long", () => { edit(null, () => { T().end = T().start + Math.round(5 * rate()) - 1; if (S.page === "fractal" || S.page === "bake") setAnimated(true); }); }]);
}
// Text that is there to be read can't be marked by accident; what one may want to copy can.
const COPY = "input, textarea, [contenteditable], pre, code, .log, .guide .content, .toast.bad, .msg";
const TEXT_KEYS = /^(Shift\+)?Mod\+[ZYXCVA]$/;
// Finds the command of a key. Text fields keep the keys they need.
function onKey(e) {
  if (document.querySelector("dialog[open]")) return;
  const el = document.activeElement, typing = el && (["SELECT", "TEXTAREA"].includes(el.tagName) || (el.tagName === "INPUT" && !["range", "checkbox", "color"].includes(el.type)));
  if (el?.closest?.(".menu, .popup, #menu")) return;
  const combo = comboOf(e);
  if (!combo) return;
  if (keysOf(command("app", "time.play")).includes("Space") && plays(e, el)) { if (!e.repeat) playKey(); return e.preventDefault(); }
  // Inside the code, its own commands come first; other keys only write.
  const code = S.page === "code" && el?.closest?.("#codebox");
  if (code && (!typing || /Mod\+|^(Shift\+)?F\d+$|^Alt\+(Up|Down)$/.test(combo)) && press("code", combo)) return e.preventDefault();
  if (S.page === "code" && !code && keysOf(command("code", "run")).includes(combo)) { press("code", combo); return e.preventDefault(); }
  if (!typing && (paintModal(e) || graphModal(e) || viewModal(e) || timelineModal(e))) return e.preventDefault();
  if (typing) { if (!(/Mod\+/.test(combo) && !TEXT_KEYS.test(combo)) && !/^F\d+$/.test(combo)) return; }
  // Keys that the focused control needs itself.
  else if ((combo === "Space" || combo === "Enter") && (["BUTTON", "SUMMARY"].includes(el?.tagName) || el?.type === "checkbox" || el?.getAttribute?.("role") === "option")) return;
  else if (/^(Shift\+)?(Left|Right|Up|Down)$/.test(combo) && (el?.type === "range" || el?.getAttribute?.("role") === "separator")) return;
  const shown = { timeline: "tldock", graph: "graphdock", nodes: "nodes", view: "view", code: "codebox" }[over], here = shown && !$(shown).classList.contains("hidden") ? over : "";
  if ((here === "view" && painting() && !typing && press("paint", combo)) || (here && !typing && press(here, combo, inReach)) || press("app", combo)) e.preventDefault();
}

// Starts the app: asks the program for its settings, then builds the window.
async function start() {
  S.hello = await api("hello");
  S.settings = S.hello.settings; S.saved = S.hello.saved;
  applyPrefs(); preview = pref("startPreview");
  initSpecs(S.hello.params); initCatalog(S.hello.nodes);
  initFiles(); initSketch(); initGraph(); initViewport(); initViewSettings(); initNodes(); initTimeline(); initCode(); initPaint();
  for (const b of $("tabs").children) b.onclick = () => openTab(b.dataset.page);
  $("tabs").onkeydown = e => { const l = [...$("tabs").children].filter(b => b.offsetParent), i = l.indexOf(document.activeElement), n = /^Arrow(Right|Down)$/.test(e.key) ? l[(i + 1) % l.length] : /^Arrow(Left|Up)$/.test(e.key) ? l[(i + l.length - 1) % l.length] : null; if (n) { n.focus(); n.click(); e.stopPropagation(); e.preventDefault(); } };
  for (const b of $("seg_preview").children) b.onclick = () => { preview = b.dataset.v; refresh(); };
  for (const b of $("seg_tool").children) b.onclick = () => { View.tool = b.dataset.v; refresh(); };
  $("sk_view").onchange = e => lookFrom(e.target.value);
  $("b_camera").onclick = toggleCamera; $("b_frame").onclick = frameSelected;
  $("b_overlay").onclick = () => { View.overlays = !View.overlays; refresh(); }; $("b_pass").onchange = e => { const v = e.target.value, surface = ["solid", "wire", "weights"].includes(v); View.show = surface ? v : "image"; View.pass = surface ? "beauty" : v; refresh(); };
  $("t_play").onclick = () => play(!playing); $("t_start").onclick = () => setFrame(frameRange()[0]); $("t_end").onclick = () => setFrame(frameRange()[1]);
  $("t_auto").onclick = () => { setPref("autoKey", !pref("autoKey")); refresh(); };
  $("t_prev").onclick = () => jumpKey(-1, keyFrames()); $("t_next").onclick = () => jumpKey(1, keyFrames());
  $("t_frame").oninput = e => e.target.value !== "" && setFrame(+e.target.value, true);
  $("t_a").onchange = e => setRange("start", +e.target.value); $("t_b").onchange = e => setRange("end", +e.target.value); $("t_fps").onchange = e => { if (+e.target.value >= 1) setRate(+e.target.value); refresh(); };
  const track = $("track"), scrub = e => { const [a, b] = frameRange(), r = track.getBoundingClientRect(); play(false); setFrame(a + (e.clientX - r.left - 8) / (r.width - 16) * (b - a)); };
  track.onpointerdown = e => { track.setPointerCapture(e.pointerId); scrub(e); track.onpointermove = scrub; }; track.onpointerup = () => { track.onpointermove = null; };
  for (const b of $("editors").querySelectorAll("button")) b.onclick = () => switchEditor(b.dataset.v);
  $("job_chip").onclick = e => { if (e.currentTarget.dataset.page) setPage(e.currentTarget.dataset.page); if (hidden("hideSide")) toggle("hideSide"); $("side").scrollTop = 0; };
  $("b_next").onclick = () => { setPage($("next").dataset.to); $("side").scrollTop = 0; };
  $("savemark").onclick = () => run("app", "file.save");
  initLayout(); initTips(); initOverlay();
  initFind({ pages: MAKERS, shown: () => panels, open: openTab });
  for (const [id, name] of [["view", "view"], ["graphdock", "graph"], ["nodes", "nodes"], ["tldock", "timeline"], ["codebox", "code"]]) { $(id).addEventListener("pointerenter", () => { over = name; }); $(id).addEventListener("pointerleave", () => { if (over === name) over = ""; }); $(id).addEventListener("focusin", () => { over = name; }); }
  document.addEventListener("keydown", e => { if (e.key === "Tab") tabbed = true; }, true);
  document.addEventListener("pointerdown", () => { tabbed = false; }, true);
  document.addEventListener("keydown", onKey);
  // Some browsers press a button when Space is let go.
  document.addEventListener("keyup", e => { if (e.key === " " && !document.querySelector("dialog[open]") && !e.target.closest?.(".menu, .popup, #menu") && plays(e, document.activeElement)) e.preventDefault(); }, true);
  document.addEventListener("contextmenu", e => { if (!e.target.closest?.(COPY)) e.preventDefault(); });
  document.addEventListener("dragstart", e => { if (!e.target.closest?.(COPY)) e.preventDefault(); });
  document.addEventListener("pointerdown", e => { const m = $("menu"); if (m && !m.contains(e.target) && e.target !== $("gc")) m.remove(); });
  window.addEventListener("resize", () => { refresh(); overlay(); });
  window.addEventListener("beforeunload", e => { if (S.dirty && !window.webkit?.messageHandlers?.quasivol) e.preventDefault(); });
  // For the Mac app: files opened from the Finder, and closing the window.
  window.quasivol = { open: p => open(p), mayClose: () => mayLeave(), dirty: () => S.dirty, settings: () => openSettings() };
  listen();
  setPage(PAGES.includes(pref("startPage")) ? pref("startPage") : "fractal");
  if (!(await offerRestore())) {
    await newProject();
    const back = await headlessProject().catch(() => "");
    if (S.hello.open || back) await open(S.hello.open || back).catch(complain);
  } else await headlessProject().catch(() => "");
  drawJobs();
  document.body.classList.add("ready");
  showHeadless().catch(complain);
  checkOldCopy().catch(complain);
}
start().catch(e => { document.body.classList.add("ready", "broken"); complain(e); });
export { emit };
