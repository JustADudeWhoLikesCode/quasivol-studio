// The settings of the app as a .json file: to keep them, or to have the same ones on another computer.
import { S, h, api, clone, dialog, toast, pick, baseName } from "./core.js";
import { FACTORY, home, putAll, saveDefaults } from "./prefs.js";
import { SHORTCUTS } from "./shortcuts.js";
import { MODES } from "./curves.js";
import { SPEC } from "./channels.js";

// These name programs and folders of this computer, so they stay here.
const HERE = ["blender", "python", "cpp", "lean", "denoiser", "folder"], FILES = ["output", "frames", "config", "kernel", "mesh"];
const PARTS = ["render", "output", "bloom", "timeline", "camera", "environment"];
const object = v => v !== null && typeof v === "object" && !Array.isArray(v), alike = (a, b) => typeof a === typeof b && Array.isArray(a) === Array.isArray(b) && (typeof a !== "number" || Number.isFinite(a));
const oneOf = (...l) => v => l.includes(v), from = (a, b) => v => v >= a && v <= b;
// What a setting may be, where its type alone doesn't say it.
const CHECK = {
  scale: from(50, 200), accent: v => /^#[0-9a-f]{6}$/i.test(v), startPage: oneOf("fractal", "bake", "scene", "shading", "render"), startPreview: oneOf("sketch", "volume"), tips: from(0, 10000),
  threads: from(0, 1024), quality: oneOf("half", "standard", "full"), draft: from(32, 512), sketch: oneOf("fast", "standard", "sharp"), turnSpeed: from(5, 1000), zoomSpeed: from(5, 1000),
  keyMode: v => MODES.includes(v), keyHandles: oneOf("free", "aligned", "vector", "auto", "auto_clamped"), autosave: from(0, 86400), undoMB: from(0.5, 1000), undoSteps: from(10, 100000), unbaked: oneOf("ask", "bake", "draft"), codeSize: from(8, 40),
  quiet: v => v.every(x => typeof x === "string"),
};
// Keeps the fields of `v` that the pattern knows, if they are of the same kind.
function fitting(v, pattern) {
  const out = {};
  if (object(v)) for (const [k, x] of Object.entries(v)) if (Object.hasOwn(pattern, k) && alike(x, pattern[k])) out[k] = object(pattern[k]) && Object.keys(pattern[k]).length ? { ...pattern[k], ...fitting(x, pattern[k]) } : x;
  return out;
}
function cleanStart(v) {
  const base = S.hello.defaults.scene, out = {};
  if (!object(v)) return out;
  for (const k of PARTS) { const d = fitting(v[k], base[k]); if (k === "output") delete d.folder; if (k === "environment" && d.hdriPath) { delete d.hdriPath; if (d.mode === "hdri") delete d.mode; } if (Object.keys(d).length) out[k] = d; }
  if (Array.isArray(v.lights) && v.lights.every(object) && base.lights.length) out.lights = v.lights.map((l, i) => ({ ...base.lights[0], ...fitting(l, base.lights[0]), id: typeof l.id === "string" ? l.id : "light" + (i + 1), keys: [] }));
  if (object(v.graph) && Array.isArray(v.graph.nodes) && Array.isArray(v.graph.links) && [...v.graph.nodes, ...v.graph.links].every(object)) out.graph = v.graph;
  const f = object(v.fractal) ? Object.fromEntries(Object.entries(v.fractal).filter(([k, x]) => SPEC[k] && !FILES.includes(k) && ["string", "number", "boolean"].includes(typeof x))) : {};
  if (Object.keys(f).length) out.fractal = f;
  if (v.animated === true) out.animated = true;
  return out;
}
// The settings in a file that this version understands: { settings, dropped: the names of the others }.
export function readSettings(data) {
  if (!object(data) || data.app !== "QuasiVol Studio" || data.kind !== "settings" || !object(data.settings)) throw new Error("This isn't a settings file of QuasiVol Studio.");
  const settings = {}, dropped = [];
  for (const [k, v] of Object.entries(data.settings)) {
    if (HERE.includes(k)) continue;
    if (!Object.hasOwn(FACTORY, k) || !alike(v, FACTORY[k]) || (CHECK[k] && !CHECK[k](v))) dropped.push(k);
    else if (k === "start") { const s = cleanStart(v); if (Object.keys(s).length) settings.start = s; }
    else if (k === "keys") settings.keys = Object.fromEntries(Object.entries(v).filter(([n, l]) => SHORTCUTS.some(c => c.name === n) && Array.isArray(l) && l.every(x => typeof x === "string")));
    else if (k === "pack") settings.pack = { ...FACTORY.pack, ...fitting(v, FACTORY.pack) };
    else settings[k] = v;
  }
  return { settings, dropped };
}
// The same for writing them: what differs from the factory's, without anything of this computer.
export const settingsFile = () => ({ app: "QuasiVol Studio", kind: "settings", version: S.hello.version, settings: readSettings({ app: "QuasiVol Studio", kind: "settings", settings: Object.fromEntries(Object.keys(FACTORY).filter(k => S.settings[k] !== undefined && S.settings[k] !== null).map(k => [k, clone(S.settings[k])])) }).settings });

export async function exportSettings() {
  const path = await pick({ mode: "save", title: "Export the settings", types: ["json"], name: "QuasiVol settings.json", start: home() });
  if (!path) return;
  const r = await api("settings-file", { path, save: settingsFile() });
  toast(`The settings are saved in “${baseName(r.path)}”. Folders and programs of this computer are left out.`, "good");
}
export async function installSettings() {
  const path = await pick({ title: "Install settings from a file", types: ["json"], start: home() });
  if (!path) return false;
  const { settings, dropped } = readSettings((await api("settings-file", { path })).data), n = Object.keys(settings).length;
  const go = await dialog("Install these settings?", [
    h("p", {}, `“${baseName(path)}” has ${n} setting${n === 1 ? "" : "s"} that ${n === 1 ? "differs" : "differ"} from the factory settings. They replace yours, with your shortcuts and how new projects start, and are kept for the next start.`),
    h("p", { class: "note" }, "The open project, and the folders and programs you chose, stay as they are."),
    dropped.length ? h("p", { class: "note warn" }, `Not understood by this version, so left out: ${dropped.join(", ")}.`) : null,
  ].filter(Boolean), [["Cancel", undefined], ["Install", true, "primary"]]);
  if (!go) return false;
  for (const k of HERE) if (S.settings[k] !== undefined) settings[k] = S.settings[k];
  putAll(settings);
  await saveDefaults();
  toast("The settings are installed.", "good");
  return true;
}
