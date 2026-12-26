// State shared by every page: the open project, undo, talking to the program.
import { History, diff } from "./history.js";
import { COMMAND_HINTS } from "./hints.js";

export const KEY_COLOR = "#ffe14a";  // keyframes, wherever they are drawn (--key in style.css)
export const $ = id => document.getElementById(id);
// h("div", { class: "a", onclick }, child, "text")
export function h(tag, props, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props || {})) {
    if (v === undefined || v === null || v === false) continue;
    if (k === "class") e.className = v;
    else if (k === "title") tip(e, v);
    else if (k === "style" && typeof v === "object") Object.assign(e.style, v);
    else if (k in e && k !== "list" && k !== "form") e[k] = v;
    else e.setAttribute(k, v === true ? "" : v);
  }
  e.append(...kids.flat().filter(x => x !== null && x !== undefined && x !== false));
  return e;
}
// The description that appears when the pointer rests on something (see tips.js).
// text may also name a command, such as "view:camera".
export function tip(el, text, name) {
  if (!text) { delete el.dataset.tip; return; }
  el.dataset.tip = text;
  if (name) el.dataset.name = name;
  // The same for people who listen to the page.
  const full = COMMAND_HINTS[text] || text, main = el.matches("button, input, select, canvas, [tabindex], [role]") ? el : el.querySelector("[data-main], input, select");
  if (el.tagName === "BUTTON" && !el.textContent.trim() && !el.hasAttribute("aria-label")) el.setAttribute("aria-label", full);
  else if (main && main.getAttribute("aria-label") !== full) main.setAttribute("aria-description", full);
}
export const clone = x => structuredClone(x);
export const clamp = (x, a, b) => Math.min(Math.max(x, a), b);
export const num = (x, d = 3) => Number.isFinite(+x) ? String(+(+x).toFixed(d)) : "";
export function bytes(n) {
  if (!(n > 0)) return "0 MB";
  const u = ["B", "KB", "MB", "GB", "TB"];
  let i = 0;
  while (n >= 1000 && i < 4) { n /= 1000; i++; }
  return (n < 10 && i > 1 ? n.toFixed(1) : Math.round(n)) + " " + u[i];
}
export function duration(s) {
  if (!Number.isFinite(s) || s < 0) return "";
  if (s < 60) return (s < 10 ? s.toFixed(1) : Math.round(s)) + " s";
  if (s < 3600) return `${Math.floor(s / 60)} min ${Math.round(s % 60)} s`;
  return `${Math.floor(s / 3600)} h ${Math.round(s % 3600 / 60)} min`;
}
export const baseName = p => (p || "").replace(/.*[\\/]/, "");
export const dirName = p => (p || "").replace(/[\\/][^\\/]*$/, "");

// ---------- the program ----------
const url = new URL(location.href);
if (url.searchParams.get("k")) sessionStorage.setItem("k", url.searchParams.get("k"));
const token = sessionStorage.getItem("k") || "";
export async function raw(path, body, signal) {
  return fetch("/api/" + path, { method: body === undefined ? "GET" : "POST", headers: { "X-Token": token }, body: body === undefined ? undefined : JSON.stringify(body), signal });
}
export async function api(path, body = {}) {
  const r = await raw(path, body);
  const j = await r.json();
  if (j.error) throw new Error(j.error);
  return j;
}

// ---------- state ----------
export const S = {
  hello: null,        // what the program told us at the start
  settings: {},       // of the app, not of the project (see prefs.js)
  saved: {},          // the settings kept as defaults
  scope: null,        // see within()
  doc: null,          // { fractal: {...}, scene: {...} }
  path: "",           // where the project is saved
  name: "Untitled",
  dirty: false,       // differs from what was saved, opened or begun
  saving: false, savedAt: 0,
  page: "fractal",
  selection: "fractal",  // id of a volume or light, "camera" or "environment"
  frame: 1,
  loose: {},          // values changed at this frame that have no keyframe yet (see loose() below)
  live: {}, bounds: {}, jobs: {},
  draft: { path: "", key: "", busy: false, error: "" },
};
const listeners = {};
// Returns a function that stops listening.
export const on = (what, fn) => { (listeners[what] ||= []).push(fn); return () => { listeners[what] = listeners[what].filter(f => f !== fn); }; };
export const emit = (what, x) => { for (const f of listeners[what] || []) f(x); };

let queued = null, about = null;
// Something in the project changed: refresh the page once, soon.
export function touch(structure = false) {
  if (S.scope) return S.scope.changed();
  S.dirty = true;
  emit("edit", { at: performance.now(), ...about }); about = null;  // for the edit overlay
  refresh(structure);
}
export function refresh(structure = false) {
  if (queued) { queued.structure ||= structure; return; }
  queued = { structure };
  requestAnimationFrame(() => { const q = queued; queued = null; if (!S.doc) return; if (q.structure) emit("structure"); emit("change"); compare(); emit("drawn"); });
}
// The project as it was saved. Undoing everything since then makes it "saved" again.
let kept = null, keepNext = false;
export function markSaved(doc) { kept = doc || null; keepNext = !doc; S.dirty = false; }  // without doc: as it is once the page has settled
export function markChanged() { kept = null; keepNext = false; S.dirty = true; }
const settle = () => { kept = structuredClone(S.doc); keepNext = false; S.dirty = false; };
function compare() {
  if (keepNext) settle();
  else if (kept) S.dirty = diff(kept, S.doc).length > 0;
}

// ---------- undo ----------
// The steps are in history.js. The limits come from the settings.
export const limits = { bytes: 5e6, steps: 500 };
export const history = new History(() => limits);
let lastEdit = { key: null, at: 0 };
export const snapshot = () => structuredClone(S.doc);
export function remember(before) { if (!S.scope) history.begin(S.doc, before); }
// Changes the project. Edits with the same key in quick succession, such as a
// slider being dragged, become one undo step.
let inside = false;  // an edit made of several smaller ones is one step
// Every change to the project goes through here. Changes with the same key in quick succession are one step to undo.
// structure: panels have to be made anew.
export function edit(key, fn, structure = false) {
  if (S.scope) { fn(S.doc); S.scope.changed(); return; }
  if (inside) return void fn(S.doc);
  if (keepNext) settle();  // a change before the page was drawn is not part of what was saved
  const t = performance.now();
  if (key === null || key !== lastEdit.key || t - lastEdit.at > 900) remember();
  lastEdit = { key, at: t };
  inside = true;
  try { fn(S.doc); } finally { inside = false; }
  about = { at: t, key };
  touch(structure);
}
// Puts a whole project back, as undo and a cancelled drag do.
export function restore(doc) {
  history.flush(doc);  // going back to before an edit that was cancelled must not lose the one before it
  S.doc = structuredClone(doc);
  lastEdit.key = null;
  const v = S.doc.scene;
  if (!["camera", "environment", ""].includes(S.selection) && ![...v.volumes, ...v.lights].some(o => o.id === S.selection)) S.selection = v.volumes[0]?.id || "camera";
  emit("restored");
  history.adopt(S.doc);
  touch(true);
}
export const canUndo = () => history.pending || history.past.length > 0, canRedo = () => history.future.length > 0;
const go = back => {
  const at = performance.now(), from = S.doc;
  try { const d = history.step(S.doc, back); if (d) { about = { at, from, how: back ? "Undone" : "Redone" }; restore(d); } } catch (e) { complain(e); history.clear(S.doc); }
  about = null;
};
export const undo = () => { if (isLoose()) { S.loose = {}; refresh(); } else go(true); }, redo = () => go(false);
// ---------- values without a keyframe ----------
// Something that moves only keeps a new value once its diamond is clicked. Until
// then the value counts for the frame it was typed on, and is gone on any other.
export const setLoose = (key, v) => { S.loose[key] = { frame: S.frame, ...v }; refresh(); };
export const loose = (key, frame = S.frame) => { const l = S.loose[key]; return l && l.frame === frame && frame === S.frame ? l : null; };
export const isLoose = () => Object.values(S.loose).some(l => l.frame === S.frame);
export const dropLoose = key => { if (key) delete S.loose[key]; else S.loose = {}; };
on("change", () => { for (const [k, l] of Object.entries(S.loose)) if (l.frame !== S.frame) delete S.loose[k]; });
on("loaded", () => dropLoose()); on("restored", () => dropLoose());
export function clearUndo() { history.clear(S.doc); lastEdit.key = null; }
// For changes that aren't edits, such as a finished bake: undo leaves them alone.
export function quietly(fn) { history.quietly(S.doc, fn); }

// The settings panel uses the same controls for the defaults of new projects.
// While one of those is read or changed, S.doc is that set of defaults.
let building = null;
export function scoped(scope, fn) { const was = building; building = scope; try { return fn(); } finally { building = was; } }
export function within(scope, fn) {
  const doc = S.doc, was = S.scope;
  S.doc = scope.doc; S.scope = scope;
  try { return fn(); } finally { S.doc = doc; S.scope = was; }
}
// Makes every function of a control's description work on the scope it was built for.
export function bind(o) {
  if (!building) return o;
  const scope = building, r = { ...o };
  for (const [k, v] of Object.entries(o)) if (typeof v === "function") r[k] = (...a) => within(scope, () => v(...a));
  return r;
}

// ---------- messages and small windows ----------
// act: ["Label", function] adds a button.
// What the computer says about files, in words that help.
export function plain(text) {
  const t = String(text ?? ""), file = /'([^']+)'/.exec(t)?.[1], folder = file ? `“${baseName(dirName(file))}”` : "this folder";
  if (/Permission denied|Operation not permitted|Read-only file system|Access is denied/i.test(t) && /cannot (write|create)|can't write/i.test(t)) return `Nothing can be saved in the folder ${folder}. Choose another one.`;
  if (/No space left|not enough space/i.test(t)) return "The disk is full. Make room, or choose a folder on another disk.";
  return t;
}
// A short message at the edge of the window. act: [label, function] adds a button.
export function toast(text, how = "", act) {
  if (how === "bad") text = plain(text);
  const t = h("div", { class: "toast " + how, role: how === "bad" ? "alert" : "status" }, h("span", {}, text), act ? h("button", { type: "button", class: "act", onclick: () => { t.remove(); act[1](); } }, act[0]) : null, h("button", { type: "button", "aria-label": "Dismiss", title: "Close this message", onclick: () => t.remove() }, "✕"));
  const box = $("toasts");
  box.append(t);
  // Opened again each time, so that it is also above a dialog.
  if (box.showPopover) { if (box.matches(":popover-open")) box.hidePopover(); box.showPopover(); }
  setTimeout(() => t.remove(), how === "bad" || act ? 12000 : 5000);
}
export const complain = e => { if (e instanceof TypeError || e instanceof ReferenceError) console.error(e); if (e && e.message !== "stopped") toast(e.message || String(e), "bad"); };
// buttons: [["Label", value, "primary"]]. Resolves to the value, or undefined when dismissed.
export function dialog(title, content, buttons, { wide } = {}) {
  return new Promise(done => {
    const end = v => { d.close(); d.remove(); done(v); };
    const d = h("dialog", { class: wide ? "wide" : "", "aria-label": title }, h("h2", {}, title), h("div", { class: "content" }, content),
      h("div", { class: "actions" }, buttons.map(([label, value, how]) => h("button", { type: "button", class: how || "", onclick: () => end(typeof value === "function" ? value() : value) }, label))));
    d.addEventListener("cancel", e => { e.preventDefault(); end(undefined); });
    document.body.append(d);
    d.showModal();
    const first = d.querySelector("input, .primary");
    if (first) first.focus();
  });
}

// ---------- choosing files ----------
// The Mac app shows its own window; otherwise the program asks the system, and
// if there is no file window at all, the page shows a simple list.
export async function pick({ mode = "open", title = "", types = [], start = "", name = "" }) {
  const native = window.webkit?.messageHandlers?.quasivol;
  let r;
  if (native) r = await native.postMessage({ mode, title, types, start, name });
  else r = await api("pick", { mode, title, types, start, name });
  if (r && r.none) r = { path: await browse({ mode, title, types, start, name }) };
  return r && r.path ? r.path.replace(/\/$/, "") || "/" : "";
}
// A file dialog inside the page, for when the system's own can't be used.
async function browse({ mode, title, types, start, name }) {
  const where = h("input", { type: "text", "aria-label": "Folder" }), list = h("div", { class: "files" });
  const file = h("input", { type: "text", value: name, "aria-label": "File name" });
  let folder = "", chosen = "";
  const go = async path => {
    const d = await api("list", { path });
    folder = d.path; where.value = d.path;
    const fits = d.files.filter(f => mode !== "folder" && (!types.length || types.includes(f.split(".").pop().toLowerCase())));
    list.replaceChildren(
      d.parent !== d.path ? h("button", { type: "button", onclick: () => go(d.parent) }, "↑ Up") : "",
      ...d.dirs.map(n => h("button", { type: "button", class: "dir", onclick: () => go(folder.replace(/\/$/, "") + "/" + n) }, "📁 " + n)),
      ...fits.map(n => h("button", { type: "button", onclick: e => { chosen = n; file.value = n; list.querySelectorAll(".on").forEach(x => x.classList.remove("on")); e.currentTarget.classList.add("on"); } }, n)));
  };
  where.onchange = () => go(where.value).catch(complain);
  await go(start);
  const ok = await dialog(title || "Choose", [where, list, mode === "save" ? h("label", {}, "Name ", file) : null], [["Cancel", undefined], [mode === "folder" ? "Choose this folder" : mode === "save" ? "Save" : "Open", () => true, "primary"]], { wide: true });
  if (!ok) return "";
  const base = folder.replace(/\/$/, "");
  return mode === "folder" ? folder : mode === "save" ? (file.value ? base + "/" + file.value : "") : chosen ? base + "/" + chosen : "";
}

// ---------- what the app remembers by itself: sizes, ticked boxes, recent files ----------
let saving = 0;
export function saveState(change) {
  Object.assign(S.settings, change);
  clearTimeout(saving);
  saving = setTimeout(() => api("settings", { change: { advanced: S.settings.advanced || {}, layout: S.settings.layout || {} } }).catch(complain), 250);
}

// ---------- news from the program ----------
export async function listen() {
  let after = 0;
  for (;;) {
    try {
      const r = await raw("events?after=" + after);
      if (r.status === 403) return document.body.classList.add("gone");
      const e = await r.json();
      document.body.classList.remove("gone");
      after = e.seq;
      for (const [k, v] of Object.entries(e.items)) {
        if (k === "live") { S.live = v || {}; emit("live"); }
        else if (k === "bounds") { S.bounds = v || {}; emit("bounds"); }
        else if (k.startsWith("job:")) {
          const id = +k.slice(4), was = S.jobs[id];
          if (v) S.jobs[id] = v; else delete S.jobs[id];
          emit("jobs");
          if (v && v.state !== "running" && (!was || was.state === "running")) emit("job-end", v);
        }
      }
    } catch (e) {
      document.body.classList.add("gone");
      await new Promise(r => setTimeout(r, 1000));
    }
  }
}
// A short number for a text: another text gives another one.
export const fingerprint = t => { let a = 0x811c9dc5, b = 5381; for (let i = 0; i < t.length; i++) { const c = t.charCodeAt(i); a = Math.imul(a ^ c, 16777619); b = Math.imul(b, 33) + c | 0; } return (a >>> 0).toString(36) + (b >>> 0).toString(36); };
