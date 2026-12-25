// Where the fractal comes from: the formula in the app, or a file in Python, C++
// or Lean. Keeps what such a file declares, and notices when it has changed.
import { S, api, edit, quietly, touch, refresh, on, emit, dialog, h, complain, baseName, dirName, pick, fingerprint } from "./core.js";
import { F, get, put, SPEC, isMoving, valueAt, setInputs, syncCurves } from "./channels.js";
import { retryDraft } from "./viewport.js";
import { home } from "./prefs.js";

const LANG = { cpp: "C++", python: "Python", lean: "Lean" };
export const TYPES = ["py", "cpp", "cc", "cxx", "lean"];
export const languageOf = name => ({ py: "python", lean: "lean", cpp: "cpp", cc: "cpp", cxx: "cpp" })[name.split(".").pop().toLowerCase()];

// ---------- the file in use ----------
export const fromFile = () => get("engine") !== "cpp" || !!get("kernel");
const included = () => S.hello.kernels;
const bundled = path => included().some(k => k.path === path);
// Without a file of its own, another language uses the Mandelbulb that comes with the app.
export const filePath = () => get("kernel") || included().find(k => k.language === get("engine") && /^mandelbulb\./i.test(k.name))?.path;
export const ownFile = () => fromFile() && !!get("kernel") && !bundled(get("kernel"));
export const fileChoices = () => {
  const list = included().map(k => [k.path, `${k.name.replace(/\.\w+$/, "").replace(/_/g, " ").replace(/([a-z])([A-Z\d])/g, "$1 $2").replace(/^./, c => c.toUpperCase())} (${LANG[k.language]})`]);
  return ownFile() ? [[get("kernel"), baseName(get("kernel"))], ...list] : list;
};

// Values a formula looks good with, as long as nothing was changed by hand. Those of the one before go back.
export function suggest(path, best = included().find(k => k.path === path)?.suggested || {}) {
  const before = S.suggested || {};
  for (const k of new Set([...Object.keys(before), ...Object.keys(best)])) if (SPEC[k] && !isMoving(k) && [SPEC[k].default, String(before[k])].includes(String(get(k)))) put(k, k in best ? String(best[k]) : "");
  S.suggested = best;
}
// Uses a file as the fractal's formula. Its ending tells the language.
export function chooseFile(path) {
  const language = languageOf(path);
  if (!language) return;
  edit(null, () => {
    if (get("engine") !== language) put("kernel_tool", "");
    put("engine", language);
    put("kernel", bundled(path) && language !== "cpp" && /[\\/]mandelbulb\.\w+$/i.test(path) ? "" : path);
    delete F().kernelRev;
    suggest(path); syncCurves();
  }, true);
}
export async function openFile() {
  const p = await pick({ title: "Choose a formula", types: TYPES, start: ownFile() ? dirName(get("kernel")) : home() });
  if (p) chooseFile(p);
}
// Between the app's own formula and a file; the file that was used last is remembered.
export function setSource(file) {
  if (file === fromFile()) return;
  const kept = F().kept ||= {}, tools = S.hello.tools;
  if (file) {
    const was = kept.file;
    if (was) return edit(null, () => { put("engine", was.engine); put("kernel", was.kernel); delete kept.file; syncCurves(); }, true);
    const first = [["python", /burning_ship/], ["cpp", /mandelbox/], ["lean", /Mandelbulb/]].find(([l]) => tools[l]) || ["cpp", /mandelbox/];
    chooseFile(included().find(k => k.language === first[0] && first[1].test(k.name)).path);
  } else edit(null, () => { kept.file = { engine: get("engine"), kernel: get("kernel") }; put("engine", ""); put("kernel", ""); put("kernel_tool", ""); delete F().kernelRev; suggest(""); syncCurves(); }, true);
}

// ---------- what is in the file ----------
const known = new Map();  // path -> { text, inputs, stamp }, or an empty object while it is read
export const forgetText = path => known.delete(path);
// What is known about the chosen file. Asked once, then kept.
function info() {
  const path = fromFile() && filePath();
  if (!path) return {};
  if (!known.has(path)) {
    known.set(path, {});
    api("kernel", { do: "read", path }).then(k => { known.set(path, k); refresh(); }, () => {});
  }
  return known.get(path);
}
export const inputProblem = () => info().inputs?.problem || "";
export const declared = () => info().inputs?.list || [];
// The settings of the inputs come and go with the file.
on("change", () => {
  const i = info();
  if (!fromFile()) setInputs([]); else if (i.inputs) setInputs(i.inputs.list);
});

// Which settings a formula reads. They reach it by name, so its text tells.
const NAMED = { iterations: /iterations|max_?steps/i, julia_x: /julia_?x/i, julia_y: /julia_?y/i, julia_z: /julia_?z/i, julia_mix: /julia_?mix/i, power: /power/i, phi_phase: /phi_?phase/i, theta_phase: /theta_?phase/i, bailout: /bailout/i };
const LOOP = ["iterations", "bailout", "julia_x", "julia_y", "julia_z", "julia_mix"];  // read by escape_time() in Python
export function reads(key) {
  const text = (info().text || "").replace(/^.*\bsuggested: .*$/m, "");
  if (!text || !NAMED[key] || isMoving(key)) return true;
  const loop = get("engine") === "python" && /\bescape_time\(/.test(text), has = k => NAMED[k].test(text) || (loop && LOOP.includes(k));
  // With a blend, the three Julia numbers only count once it is above 0.
  if (/^julia_[xyz]$/.test(key) && has("julia_mix")) return get("julia") || isMoving("julia_mix") || valueAt("julia_mix") > 0;
  return has(key);
}

// ---------- when the file changes ----------
// The computer remembers which files may run again by themselves, not the project:
// otherwise a project from somebody else could switch it on.
export const Watch = { path: "", stamp: "", follows: false, changed: false, missing: false };
let looking = false;
// Looks whether the file has changed on the disk: runs it again with Autoupdate, or says so without.
export async function look() {
  if (!S.doc) return;  // the app is still starting
  const path = ownFile() ? get("kernel") : "";
  if (path !== Watch.path) Object.assign(Watch, { path, stamp: "", follows: false, changed: false, missing: false });
  if (!path || looking) return;
  looking = true;
  try {
    const r = await api("kernel", { do: "stamp", path }), first = !Watch.stamp, was = Watch.missing;
    if (path !== Watch.path) return;
    const differs = r.stamp !== Watch.stamp;
    Object.assign(Watch, { stamp: r.stamp, follows: r.follows, missing: r.missing });
    if (differs && !first && !r.missing) { if (Watch.follows) await runAgain(true); else Watch.changed = true; }
    if (differs || was !== r.missing) refresh();
  } catch { /* the next look may work */ } finally { looking = false; }
}
setInterval(look, 1500);
addEventListener("focus", look);
on("loaded", () => { Watch.path = ""; look(); });

// Runs the file as it is now. The fractal's draft, and later its bake, come from this version.
export async function runAgain(byItself) {
  const path = get("kernel");
  if (path) {
    const k = await api("kernel", { do: "read", path });
    known.set(path, k);
    const rev = [baseName(path), fingerprint(k.text)];
    if (JSON.stringify(F().kernelRev) !== JSON.stringify(rev)) { quietly(() => { F().kernelRev = rev; }); touch(); }
  }
  Watch.changed = false;
  retryDraft();
  if (byItself) emit("file-ran");
}
export async function follow(yes) {
  try {
    const path = get("kernel"), r = await api("kernel", { do: "follow", path, on: yes });
    if (r.ask) { if (await askKernel(r)) await follow(yes); return; }
    Watch.follows = yes;
    if (yes && Watch.changed) await runAgain();
  } catch (e) { complain(e); } finally { refresh(); }
}

let asking = false;
// Shows a formula from elsewhere and asks whether it may run.
export async function askKernel(r) {
  if (asking) return false;
  asking = true;
  const area = h("textarea", { class: "code", readOnly: true, value: r.text, "aria-label": "Formula" });
  const yes = await dialog("Run this formula?", [h("p", {}, `“${baseName(r.path)}” is a ${LANG[r.engine] || ""} program that came with a project or was changed outside this app. It can do anything you can do on this computer. Run it only if you trust where it comes from.`), area], [["Don't run", false, "primary"], ["I trust it, run it", true]], { wide: true });
  asking = false;
  if (!yes) return false;
  try { await api("kernel", { do: "trust", path: r.path, text: r.text }); retryDraft(); return true; } catch (e) { complain(e); return false; }
}
on("ask-kernel", askKernel);
