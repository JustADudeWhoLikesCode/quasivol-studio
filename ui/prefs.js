// The settings of the app. They work as soon as they are changed; "Save
// defaults" keeps them for the next start and "Revert" goes back to that.
import { S, api, emit, complain, limits } from "./core.js";

export const FACTORY = {
  // look
  scale: 100, accent: "#32cd32", startPage: "fractal", startPreview: "sketch", allAdvanced: false, editOverlay: false, motion: true, tips: 500,
  // live view and drafts
  device: "auto", threads: 0, quality: "standard", draft: 160, sketch: "standard", outlines: true, turnSpeed: 100, zoomSpeed: 100,
  // keyframes
  keyMode: "bezier", keyHandles: "auto_clamped", keySnap: true, allHandles: false, autoKey: false,
  // files
  folder: "", pack: { volumes: false, compression: "balanced", precision: "exact" }, autosave: 20, undoKeep: true, undoMB: 5, undoSteps: 500, unbaked: "ask", terminal: true,
  // the warnings that "Never show again" was ticked for
  quiet: [],
  // the Code page
  codeSize: 13, codeAuto: false,
  // other programs
  blender: "", openBlender: true, python: "", cpp: "", lean: "", denoiser: "",
  // what a new project starts with: only what differs from the factory's
  start: {},
  // the person's own shortcuts: "area:command" -> ["Mod+K"]
  keys: {},
};
// Where file windows open when nothing better is known.
export const home = () => pref("folder") || S.hello.documents;
export const pref = k => { const v = S.settings[k]; return v === undefined || v === null ? FACTORY[k] : v; };
const sameAs = (a, b) => JSON.stringify(a ?? null) === JSON.stringify(b ?? null);

let queue = null;
function send(change) {
  if (!queue) { queue = {}; setTimeout(() => { const q = queue; queue = null; api("settings", { change: q }).then(r => { Object.assign(S.hello, r.found); emit("found"); }).catch(complain); }, 150); }
  Object.assign(queue, change);
}
export function setPref(k, v) {
  if (sameAs(v, FACTORY[k])) v = undefined;
  if (sameAs(v, S.settings[k])) return;
  if (v === undefined) delete S.settings[k]; else S.settings[k] = v;
  send({ [k]: v ?? null });
  applyPrefs(); emit("prefs", k);
}
export const unsaved = () => Object.keys(FACTORY).filter(k => !sameAs(S.settings[k], S.saved[k]));
export async function saveDefaults() {
  const all = {};
  for (const k of Object.keys(FACTORY)) all[k] = S.settings[k] ?? null;
  queue = null;
  const r = await api("settings", { change: all, keep: true });
  S.saved = structuredClone(Object.fromEntries(Object.entries(all).filter(([, v]) => v !== null)));
  Object.assign(S.hello, r.found); emit("found"); emit("prefs");
}
export function putAll(from) {
  const all = {};
  for (const k of Object.keys(FACTORY)) { if (from[k] === undefined) delete S.settings[k]; else S.settings[k] = structuredClone(from[k]); all[k] = from[k] ?? null; }
  send(all); applyPrefs(); emit("prefs");
}
export const revertPrefs = () => putAll(S.saved);
export const factoryPrefs = () => putAll({});

// The reds of the look before 0.1.35 were choices then; they mean the usual color now.
const OLD_REDS = ["#c4183c", "#a3123a", "#e0403a", "#c2185b"];
export const accent = () => { const a = pref("accent"); return /^#[0-9a-f]{6}$/i.test(a) && !OLD_REDS.includes(a) ? a : FACTORY.accent; };
// Applies the preferences that change the look: size, accent color and movement.
export function applyPrefs() {
  const r = document.documentElement, a = accent();
  window.webkit?.messageHandlers?.quasivol?.postMessage({ mode: "zoom", value: pref("scale") / 100 });
  if (a === FACTORY.accent) for (const v of ["--accent", "--hover", "--bright", "--on-accent"]) r.style.removeProperty(v);
  else {
    const c = [1, 3, 5].map(i => parseInt(a.slice(i, i + 2), 16)), light = c[0] * 0.3 + c[1] * 0.59 + c[2] * 0.11, mix = (x, t) => `rgb(${c.map(v => Math.round(v + (x - v) * t)).join()})`;
    r.style.setProperty("--accent", a); r.style.setProperty("--hover", mix(255, 0.14)); r.style.setProperty("--bright", mix(255, light < 150 ? 0.38 : 0.1)); r.style.setProperty("--on-accent", light > 120 ? "#050805" : "#fff");
  }
  document.body.classList.toggle("calm", !pref("motion"));
  limits.bytes = pref("undoMB") * 1e6; limits.steps = pref("undoSteps");
}
