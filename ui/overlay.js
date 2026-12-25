// The edit overlay: after each edit it shows for a few seconds what changed and
// how long it took until the picture showed it. View > Edit overlay switches it on.
import { S, $, h, on, history } from "./core.js";
import { diff } from "./history.js";
import { describe } from "./changes.js";
import { pref } from "./prefs.js";
import { CHANNELS, GRIDS, SPEC } from "./channels.js";
import { toHex } from "./controls.js";
import { modeName } from "./graph.js";
import { MATERIALS, materialOf } from "./materials.js";
import { pending } from "./viewport.js";
import { sketchWaits } from "./sketch.js";

const STAYS = 4500, FADES = 700, MOST = 6;
let now = null, last = null, timer = 0, ticking = 0;  // the edit under way and the one shown before it
const spell = ms => ms < 1000 ? Math.max(1, Math.round(ms)) + " ms" : (ms / 1000).toFixed(ms < 1e4 ? 2 : 1) + " s";

function hide() { clearTimeout(timer); clearInterval(ticking); now = last = null; $("edits").classList.add("hidden"); $("edits").classList.remove("fading"); }
// The changes of the last edit, in words.
function lines() {
  const list = describe(diff(now.from, S.doc), {
    doc: S.doc, channels: CHANNELS, grids: GRIDS, spec: SPEC, hex: toHex, modes: modeName, inNodes: now.inNodes,
    nodes: Object.fromEntries(S.hello.nodes.map(n => [n.type, n])), material: g => MATERIALS.find(m => m.id === materialOf(g))?.name || "",
  });
  const value = (l, i) => [l.color?.[i] ? h("i", { class: "dot", style: { background: l.color[i] } }) : null, h("span", {}, i ? l.to : l.from)];
  const rows = list.slice(0, MOST).map(l => h("p", {}, h("span", { class: "where" }, l.where), h("b", {}, l.name), h("span", { class: "vals" }, l.note ? l.note : [...value(l, 0), h("span", { class: "to", "aria-label": "to" }, "→"), ...value(l, 1)])));
  if (list.length > MOST) rows.push(h("p", { class: "more" }, `and ${list.length - MOST} more`));
  return rows;
}
// What took how long. The parts are only told when there is more than one. A new
// draft begins after a short wait, in case the slider goes on moving.
function spent() {
  const t = now.took, parts = [["window", t.page], ["sketch", t.sketch], ["wait for more changes", t.wait], ["new draft", t.draft], ["picture", t.picture]].filter(p => p[1] >= 1.5);
  return `${spell(t.all)}${parts.length > 1 ? ` (${parts.map(([n, ms]) => `${n} ${spell(ms)}`).join(", ")})` : ""}`;
}
function foot() {
  if (!now) return;
  const f = $("edits").querySelector(".foot");
  if (f) f.textContent = now.done ? (now.done === "problem" ? "It couldn't be calculated" : `Processed in ${spent()}`) : `${{ draft: "Calculating a new draft", picture: "Drawing the picture", sketch: "Drawing the sketch" }[now.step] || "Working"}… ${spell(performance.now() - now.at)}`;
}
// Looks whether everything that shows the project has caught up with the edit.
function look() {
  if (!now || now.done || !now.drawn) return;
  const t = performance.now(), step = sketchWaits() ? "sketch" : pending(), took = now.took;
  if (step !== now.step) {
    if (now.step === "sketch") took.sketch = t - now.since;
    else if (now.step === "draft") { took.draft = Math.min(S.draft.took || Infinity, t - now.since); took.wait = t - now.since - took.draft; }
    else if (now.step === "picture") took.picture = (took.picture || 0) + t - now.since;
    now.step = step; now.since = t;
  }
  if (step) return foot();
  took.all = t - now.at;
  const v = !$("view").classList.contains("hidden");
  now.done = v && (S.live.error || S.draft.error || S.draft.ask) ? "problem" : "yes";
  clearInterval(ticking);
  foot();
  fade();
}
const fade = () => { clearTimeout(timer); timer = setTimeout(() => { $("edits").classList.add("fading"); timer = setTimeout(hide, FADES); }, STAYS); };
// Shows each edit, and how long it took until its picture was there.
export function initOverlay() {
  on("edit", e => {
    if (!pref("editOverlay")) return;
    if (now && !now.drawn) return;  // several in the same moment are one
    clearTimeout(timer);
    last = now;
    now = { at: e.at, from: e.from || history.mark || S.doc, how: e.how || "Edited", inNodes: /^node/.test(e.key || ""), took: {}, step: "", since: 0, drawn: false, done: "" };
  });
  on("drawn", () => {
    if (!now || now.drawn) return look();
    const rows = lines();
    if (!rows.length) {  // moved back to where it was, or an edit that changed nothing
      if (!last || last.from === now.from) return hide();
      now = last;
      return now.done ? fade() : look();
    }
    now.drawn = true; now.took.page = performance.now() - now.at; now.since = performance.now();
    $("edits").replaceChildren(h("strong", {}, now.how), ...rows, h("p", { class: "foot" }));
    $("edits").classList.remove("hidden", "fading");
    clearInterval(ticking); ticking = setInterval(look, 100);
    look();
  });
  for (const e of ["sketched", "picture", "live"]) on(e, look);
  on("loaded", hide);
  on("prefs", k => { if (k === "editOverlay" || k === undefined) if (!pref("editOverlay")) hide(); });
}
