// Sizes of the panels: dragging, keys, hiding, and remembering them.
import { S, $, on, tip, refresh, saveState } from "./core.js";
import { isAnim } from "./channels.js";

// CSS keeps every part inside the window (see "layout" in style.css). What is
// stored here is the size the person asked for, so it returns when there is room again.
const PARTS = {
  side: { bar: "side_split", low: 240, start: 340, up: false },
  dock: { bar: "splitter", low: 120, start: 300, up: true },
  key: { bar: "key_split", low: 150, start: 220, up: false },
  code: { bar: "code_split", low: 260, start: 600, up: false, right: true },
  chan: { bar: "chan_split", low: 110, start: 190, up: false, right: true },
};
const boxOf = { side: "side", dock: "dock", key: "keypanel", chan: "chanlist", code: "codebox" };
const HIDE = { hideSide: "noside", hideKey: "nokey", hideChannels: "nochan" };
const sizes = () => S.settings.layout ||= {};

function applyLayout() {
  const l = sizes(), root = document.documentElement;
  for (const [k, p] of Object.entries(PARTS)) root.style.setProperty("--" + k, (l[k] || p.start) + "px");
  for (const [k, c] of Object.entries(HIDE)) document.body.classList.toggle(c, !!l[k]);
  for (const [part, id] of Object.entries(boxOf)) {
    $(PARTS[part].bar).setAttribute("aria-valuenow", Math.round(measure(part, id)));
  }
}
const measure = (part, id = boxOf[part]) => { const r = $(id).getBoundingClientRect(); return PARTS[part].up ? r.height : r.width; };
function set(part, size) {
  sizes()[part] = Math.round(Math.max(size, PARTS[part].low));
  applyLayout(); refresh();
}
export function hidden(what) { return !!sizes()[what]; }
export function toggle(what) { sizes()[what] = !sizes()[what]; keep(); }
export function resetLayout() { S.settings.layout = {}; keep(); }

// Which editor is open below the picture, for each page. Without a choice of the
// person's own: the graph editor while the fractal moves, the timeline while objects do, the nodes on Shading.
const objectsMove = () => { const s = S.doc?.scene; return !!s && [...s.volumes, ...s.lights, s.camera].some(o => o.keys?.length); };
const usual = page => (page === "shading" ? "nodes" : page === "fractal" && S.doc && isAnim() ? "graph" : page === "scene" && objectsMove() ? "timeline" : "");
export const editorOf = (page = S.page) => sizes().editor?.[page] ?? usual(page);
export function showEditor(which, page = S.page) { sizes().editor = { ...sizes().editor, [page]: which }; keep(); }
export const switchEditor = which => showEditor(editorOf() === which ? "" : which);
// Closes what is open, or opens what was open last.
let last = {};
export function toggleEditor() { const now = editorOf(); if (now) last[S.page] = now; showEditor(now ? "" : last[S.page] || (S.page === "shading" ? "nodes" : S.page === "fractal" ? "graph" : "timeline")); }
// Somebody who starts to animate wants to see the curve.
on("animate", () => { const e = sizes().editor; if (e?.fractal === "") delete e.fractal; });

function keep() { applyLayout(); refresh(true); saveState({}); }

// A bar between two parts of the window, to drag or to move with the arrow keys.
function splitter(part) {
  const bar = $(PARTS[part].bar);
  tip(bar, "Drag to resize. Double-click for the usual size.");
  bar.onpointerdown = e => {
    if (e.button) return;
    e.preventDefault(); bar.focus({ preventScroll: true });
    const { up, right } = PARTS[part], sign = right ? -1 : 1, from = up ? e.clientY : e.clientX, size = measure(part);
    bar.setPointerCapture(e.pointerId); bar.classList.add("on");
    bar.onpointermove = m => set(part, size + sign * (from - (up ? m.clientY : m.clientX)));
    bar.onpointerup = bar.onpointercancel = () => {
      bar.onpointermove = bar.onpointerup = bar.onpointercancel = null; bar.classList.remove("on");
      // Keep what is really shown, not how far the pointer went.
      set(part, measure(part)); saveState({});
    };
  };
  bar.ondblclick = () => { delete sizes()[part]; keep(); };
  bar.onkeydown = e => {
    const { up, right } = PARTS[part], d = (right ? -1 : 1) * { [up ? "ArrowUp" : "ArrowLeft"]: 20, [up ? "ArrowDown" : "ArrowRight"]: -20 }[e.key] || 0;
    if (e.key === "Enter") bar.ondblclick(); else if (d) { set(part, measure(part) + d); saveState({}); } else return;
    e.preventDefault(); e.stopPropagation();
  };
}

export function fullScreen() { return document.fullscreenElement ? document.exitFullscreen() : document.documentElement.requestFullscreen(); }

// The filled part of the sliders. Only Firefox can do this in CSS alone.
const fill = r => r.style.setProperty("--p", `${100 * (r.value - r.min) / (r.max - r.min || 1)}%`);
export function paintSliders() { for (const r of document.querySelectorAll("input[type=range]")) fill(r); }

export function initLayout() {
  for (const p of Object.keys(boxOf)) splitter(p);
  document.addEventListener("input", e => e.target.type === "range" && fill(e.target));
  addEventListener("resize", applyLayout);
  applyLayout();
}
