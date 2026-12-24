// Starts the page and ties its parts together.
import { S, $, api, on, emit, edit, refresh, listen, complain, bytes, toast } from "./core.js";
import { C, T, F, initSpecs, isAnim, frameRange, setFrame, jumpKey, syncCurves } from "./channels.js";
import { initGraph, refreshGraph, fitView, graphModal } from "./graph.js";
import { initSketch, drawSketch, lookFrom } from "./sketch.js";
import { View, initViewport, update, frames, frameSelected, toggleCamera, overlay, viewModal, selected, isBaked } from "./viewport.js";
import { initCatalog, initNodes, refreshNodes, fitNodes } from "./nodes.js";
import { fractalPanels, bake } from "./page_fractal.js";
import { scenePanels, removeObject, duplicateObject } from "./page_scene.js";
import { renderPanels, shadingPanels, drawJobs, render } from "./page_render.js";
import { initFiles, newProject, open, offerRestore, mayLeave } from "./files.js";
import { openSettings } from "./settings.js";
import { initLayout, paintSliders, toggle, hidden, fullScreen, resetLayout } from "./layout.js";
import { provide, press, comboOf } from "./shortcuts.js";
import { pref, setPref, applyPrefs } from "./prefs.js";

let panels = [], shape = "", playing = false, preview = "sketch";
const customFormula = () => (F().settings.engine || "cpp") !== "cpp" || !!F().settings.kernel;
const showsSketch = () => S.page === "fractal" && preview === "sketch" && !customFormula();
const opened = {};

function setPage(p) {
  S.page = p;
  for (const b of $("tabs").children) { b.setAttribute("aria-selected", b.dataset.page === p); b.tabIndex = b.dataset.page === p ? 0 : -1; }
  shape = "";
  refresh(true);
  if (p === "shading") requestAnimationFrame(() => requestAnimationFrame(fitNodes));
}
function buildPanels() {
  const s = selected(), key = [S.page, S.selection, s && s.kind, s && s.o.kind, S.project].join();
  if (key === shape) return;
  shape = key;
  for (const p of panels) opened[S.lastPage + p.title] = p.el.open;
  S.lastPage = S.page;
  panels = { fractal: fractalPanels, scene: scenePanels, shading: shadingPanels, render: renderPanels }[S.page]();
  for (const p of panels) if (opened[S.page + p.title] !== undefined) p.el.open = opened[S.page + p.title];
  $("panels").replaceChildren(...panels.map(p => p.el));
}
on("structure", () => S.doc && buildPanels());
on("select", () => buildPanels());
on("page", setPage);
on("change", () => {
  if (!S.doc) return;
  syncCurves();
  const sketch = showsSketch(), graph = S.page === "fractal" && isAnim(), nodes = S.page === "shading";
  const was = $("view").classList.contains("hidden");
  $("sketchbox").classList.toggle("hidden", !sketch); $("view").classList.toggle("hidden", sketch);
  $("graphdock").classList.toggle("hidden", !graph); $("nodes").classList.toggle("hidden", !nodes);
  $("dock").classList.toggle("off", !graph && !nodes); $("splitter").classList.toggle("off", !graph && !nodes);
  const moves = graph || S.page !== "fractal";
  $("time").classList.toggle("hidden", !moves);
  $("seg_preview").classList.toggle("hidden", S.page !== "fractal" || customFormula()); $("sk_view").classList.toggle("hidden", !sketch);
  for (const id of ["seg_tool", "b_camera", "b_frame", "b_overlay", "b_pass"]) $(id).classList.toggle("hidden", sketch || (S.page === "fractal" && id !== "b_frame"));
  for (const b of $("seg_preview").children) b.setAttribute("aria-pressed", b.dataset.v === preview);
  for (const b of $("seg_tool").children) b.setAttribute("aria-pressed", b.dataset.v === View.tool);
  $("b_camera").setAttribute("aria-pressed", View.camera); $("b_overlay").setAttribute("aria-pressed", View.overlays); $("b_pass").value = View.pass;
  for (const p of panels) p.refresh();
  paintSliders();
  $("project").textContent = S.name + (S.dirty ? " · not saved" : ""); $("project").title = S.path;
  document.title = (S.dirty ? "• " : "") + S.name + " – QuasiVol Studio";
  drawTime();
  if (sketch) drawSketch(playing);
  if (graph) refreshGraph();
  if (nodes) refreshNodes();
  if (!sketch && was) { update(); frames(); }
  liveText();
});
function liveText() {
  const l = S.live, t = $("live_text"), m = $("view_msg"), view = !$("view").classList.contains("hidden");
  const problem = l.error || (S.draft.error && !S.draft.busy && !isBaked() ? S.draft.error : "") || (S.draft.ask && !isBaked() ? "This formula hasn't been allowed to run." : "");
  const waiting = l.paused ? "Paused while the final render runs" : "";
  m.textContent = problem || waiting; m.classList.toggle("hidden", !view || !(problem || waiting));
  if (!view) { t.textContent = ""; return; }
  const draft = S.doc?.scene.volumes.some(v => v.id === "fractal" && v.visible) && !isBaked();
  t.textContent = [S.draft.busy && draft ? "Calculating a draft…" : draft ? "Draft" : "", l.phase && !l.paused ? l.phase + (l.fraction ? ` ${Math.round(l.fraction * 100)}%` : "") : "", l.samples ? `${l.samples} / ${l.target} samples` : "", l.memory ? bytes(l.memory) : "", l.device || ""].filter(Boolean).join(" · ");
}
on("live", liveText);

// ---------- time ----------
function drawTime() {
  const [a, b] = frameRange(), same = (id, v) => { if ($(id) !== document.activeElement) $(id).value = v; };
  same("t_frame", S.frame); same("t_a", T().start); same("t_b", T().end); same("t_fps", T().fps);
  $("t_play").textContent = playing ? "⏸" : "▶"; $("t_play").setAttribute("aria-label", playing ? "Pause" : "Play"); $("t_play").disabled = b <= a;
  const cv = $("track"), W = cv.clientWidth, H = cv.clientHeight, d = devicePixelRatio || 1;
  if (!W) return;
  if (cv.width !== Math.round(W * d)) { cv.width = Math.round(W * d); cv.height = Math.round(H * d); }
  const g = cv.getContext("2d"), css = getComputedStyle(document.documentElement), x = f => 8 + (W - 16) * (b > a ? (f - a) / (b - a) : 0);
  g.setTransform(d, 0, 0, d, 0, 0); g.clearRect(0, 0, W, H);
  g.fillStyle = css.getPropertyValue("--raised"); g.beginPath(); g.roundRect(0, 5, W, H - 10, 5); g.fill();
  g.fillStyle = "#ffb52e";
  for (const f of keyFrames()) if (f >= a && f <= b) { g.save(); g.translate(x(f), H / 2); g.rotate(Math.PI / 4); g.fillRect(-3.4, -3.4, 6.8, 6.8); g.restore(); }
  g.fillStyle = css.getPropertyValue("--accent"); g.fillRect(x(Math.min(Math.max(S.frame, a), b)) - 1, 0, 2, H);
}
function keyFrames() {
  const s = S.page !== "fractal" && selected(), all = new Set(s ? s.o.keys.map(k => k.frame) : []);
  if (S.page === "fractal") for (const c of Object.values(C())) for (const k of c.keys) all.add(Math.round(k.f));
  return [...all];
}
let t0 = 0, f0 = 1;
function play(yes) {
  const [a, b] = frameRange();
  playing = yes && b > a; t0 = performance.now(); f0 = S.frame;
  if (playing) requestAnimationFrame(tick);
  refresh();
}
function tick(now) {
  if (!playing) return;
  const [a, b] = frameRange(), n = b - a + 1, f = a + (((f0 - a + Math.floor((now - t0) / 1000 * (T().fps || 24))) % n) + n) % n;
  if (f !== S.frame) { S.frame = f; refresh(); }
  requestAnimationFrame(tick);
}
on("pause", () => play(false));
on("loaded", () => { playing = false; requestAnimationFrame(() => requestAnimationFrame(() => S.doc && isAnim() && fitView())); });
on("prefs", () => refresh());

// ---------- keyboard ----------
let over = "";
const PAGES = ["fractal", "scene", "shading", "render"];
provide("app", {
  ...Object.fromEntries(PAGES.map(p => ["page." + p, () => setPage(p)])),
  "view.preview": () => { if (S.page !== "fractal") setPage("fractal"); preview = preview === "sketch" ? "volume" : "sketch"; refresh(); },
  "view.side": () => toggle("hideSide"), "view.dock": () => toggle("hideDock"), "view.full": fullScreen, "view.reset": resetLayout, "view.advanced": () => setPref("allAdvanced", !pref("allAdvanced")),
  "time.play": () => play(!playing), "time.previous": () => setFrame(S.frame - 1), "time.next": () => setFrame(S.frame + 1), "time.first": () => setFrame(frameRange()[0]), "time.last": () => setFrame(frameRange()[1]),
  "time.keyNext": () => jumpKey(1, keyFrames()), "time.keyPrevious": () => jumpKey(-1, keyFrames()),
  "run.bake": () => bake(), "run.estimateBake": () => bake({ estimate: true }), "run.render": () => render(), "run.estimateRender": () => render({ estimate: true }),
  "run.stop": () => { const on = Object.values(S.jobs).filter(j => j.state === "running"); if (!on.length) return toast("Nothing is running."); return Promise.all(on.map(j => api("stop", { id: j.id }))); },
});
provide("view", { duplicate: duplicateObject, delete: removeObject });
// On the Fractal page the view only shows the draft: there is nothing to select or move.
const LOOKING = new Set(["focus", "all", "front", "side", "top"]);
const inReach = c => c.area !== "view" || S.page !== "fractal" || LOOKING.has(c.id);
const TEXT_KEYS = /^(Shift\+)?Mod\+[ZYXCVA]$/;
function onKey(e) {
  if (document.querySelector("dialog[open]")) return;
  const el = document.activeElement, typing = el && (["SELECT", "TEXTAREA"].includes(el.tagName) || (el.tagName === "INPUT" && !["range", "checkbox", "color"].includes(el.type)));
  if (el?.closest?.(".menu, .popup, #menu")) return;
  const combo = comboOf(e);
  if (!combo) return;
  if (!typing && (graphModal(e) || viewModal(e))) return e.preventDefault();
  if (typing) { if (!(/Mod\+/.test(combo) && !TEXT_KEYS.test(combo)) && !/^F\d+$/.test(combo)) return; }
  // Keys that the focused control needs itself.
  else if ((combo === "Space" || combo === "Enter") && (["BUTTON", "SUMMARY"].includes(el?.tagName) || el?.type === "checkbox" || el?.getAttribute?.("role") === "option")) return;
  else if (/^(Shift\+)?(Left|Right|Up|Down)$/.test(combo) && (el?.type === "range" || el?.getAttribute?.("role") === "separator")) return;
  const shown = { graph: "graphdock", nodes: "nodes", view: "view" }[over], here = shown && !$(shown).classList.contains("hidden") ? over : "";
  if ((here && !typing && press(here, combo, inReach)) || press("app", combo)) e.preventDefault();
}

async function start() {
  S.hello = await api("hello");
  S.settings = S.hello.settings; S.saved = S.hello.saved;
  applyPrefs(); preview = pref("startPreview");
  initSpecs(S.hello.params); initCatalog(S.hello.nodes);
  initFiles(); initSketch(); initGraph(); initViewport(); initNodes();
  for (const b of $("tabs").children) b.onclick = () => setPage(b.dataset.page);
  $("tabs").onkeydown = e => { const l = [...$("tabs").children], i = l.indexOf(document.activeElement), n = e.key === "ArrowRight" ? l[(i + 1) % 4] : e.key === "ArrowLeft" ? l[(i + 3) % 4] : null; if (n) { n.focus(); n.click(); e.stopPropagation(); e.preventDefault(); } };
  for (const b of $("seg_preview").children) b.onclick = () => { preview = b.dataset.v; refresh(); };
  for (const b of $("seg_tool").children) b.onclick = () => { View.tool = b.dataset.v; refresh(); };
  $("sk_view").onchange = e => lookFrom(e.target.value);
  $("b_camera").onclick = toggleCamera; $("b_frame").onclick = frameSelected;
  $("b_overlay").onclick = () => { View.overlays = !View.overlays; refresh(); }; $("b_pass").onchange = e => { View.pass = e.target.value; refresh(); };
  $("t_play").onclick = () => play(!playing); $("t_start").onclick = () => setFrame(frameRange()[0]); $("t_end").onclick = () => setFrame(frameRange()[1]);
  $("t_prev").onclick = () => jumpKey(-1, keyFrames()); $("t_next").onclick = () => jumpKey(1, keyFrames());
  $("t_frame").oninput = e => e.target.value !== "" && setFrame(+e.target.value, true);
  for (const [id, key, lo] of [["t_a", "start", -1e6], ["t_b", "end", -1e6], ["t_fps", "fps", 1]]) $(id).onchange = e => { const v = Math.round(+e.target.value); if (Number.isFinite(v) && v >= lo) edit(null, () => { T()[key] = v; if (key === "start" && T().end < v) T().end = v; if (key === "end" && T().start > v) T().start = v; }); };
  const track = $("track"), scrub = e => { const [a, b] = frameRange(), r = track.getBoundingClientRect(); play(false); setFrame(a + (e.clientX - r.left - 8) / (r.width - 16) * (b - a)); };
  track.onpointerdown = e => { track.setPointerCapture(e.pointerId); scrub(e); track.onpointermove = scrub; }; track.onpointerup = () => { track.onpointermove = null; };
  $("job_chip").onclick = () => { if (hidden("hideSide")) toggle("hideSide"); $("side").scrollTop = 0; };
  initLayout();
  for (const [id, name] of [["view", "view"], ["graphdock", "graph"], ["nodes", "nodes"]]) { $(id).addEventListener("pointerenter", () => { over = name; }); $(id).addEventListener("pointerleave", () => { if (over === name) over = ""; }); $(id).addEventListener("focusin", () => { over = name; }); }
  document.addEventListener("keydown", onKey);
  document.addEventListener("pointerdown", e => { const m = $("menu"); if (m && !m.contains(e.target) && e.target !== $("gc")) m.remove(); });
  window.addEventListener("resize", () => { refresh(); overlay(); });
  window.addEventListener("beforeunload", e => { if (S.dirty && !window.webkit?.messageHandlers?.quasivol) e.preventDefault(); });
  // For the Mac app: files opened from the Finder, and closing the window.
  window.quasivol = { open: p => open(p), mayClose: () => mayLeave(), dirty: () => S.dirty, settings: () => openSettings() };
  listen();
  setPage(PAGES.includes(pref("startPage")) ? pref("startPage") : "fractal");
  if (!(await offerRestore())) {
    await newProject();
    if (S.hello.open) await open(S.hello.open).catch(complain);
  }
  drawJobs();
  document.body.classList.add("ready");
}
start().catch(e => { document.body.classList.add("ready"); complain(e); });
export { emit };
