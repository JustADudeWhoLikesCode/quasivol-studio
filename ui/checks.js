// Looks for mistakes before a bake, a render, a save or an export starts:
// missing files, very large bakes, files that would be replaced, values without
// a keyframe. Each check can be proceeded past, and silenced for good.
import { S, h, api, on, loose, dialog, bytes, duration, baseName, refresh, toast } from "./core.js";
import { F, T, CHANNELS, nameOf, isAnim, anyMoves, toggleKey } from "./channels.js";
import { isBaked, objectState, selected, toggleObjectKey, cameraSees, fractalVolume } from "./viewport.js";
import { hasEffects, hasLightning } from "./effects.js";
import { projectFiles } from "./pack.js";
import { pref, setPref } from "./prefs.js";

// A finding: {id, text, fix: [label, value], stop, always}. With `stop` there is
// no way past it, and `also` is a second fix; `always` ones can't be silenced, because work could be lost.
// Gives true to go on, a fix's value, or undefined to stop.
export async function ask(title, findings) {
  const quiet = pref("quiet"), list = findings.filter(f => f && (f.stop || f.always || !quiet.includes(f.id)));
  if (!list.length) return true;
  const stop = list.some(f => f.stop), silence = list.filter(f => !f.stop && !f.always), [never, neverRow] = neverAgain();
  const fixes = list.filter(f => f.fix && (!stop || f.stop)).flatMap(f => f.also ? [f.also, f.fix] : [f.fix]);
  const answer = await dialog(title, [h("ul", { class: "findings" }, list.map(f => h("li", { class: f.stop || f.always ? "bad" : "" }, f.text))),
    silence.length && !stop ? neverRow : null],
    [[stop ? "Close" : "Cancel", undefined], ...fixes, ...(stop ? [] : [["Proceed anyway", true, fixes.length ? "" : "primary"]])].map((b, i, all) => i === all.length - 1 && !b[2] && fixes.length === 0 ? [b[0], b[1], "primary"] : b));
  if (answer !== undefined && never.checked) silenceAll(silence.map(f => f.id));
  return answer;
}
// The checkbox under a warning, and the row it is in.
function neverAgain() {
  const box = h("input", { type: "checkbox", id: "never" });
  return [box, h("div", { class: "row check", title: "Leaves out these warnings from now on. Settings > Warnings brings them back." }, box, h("label", { for: "never" }, "Never show again"))];
}
const silenceAll = ids => setPref("quiet", [...new Set([...pref("quiet"), ...ids])]);

// ---------- a second copy of the app ----------
// On Linux an earlier build can still be in the home folder after the package was
// installed. Its entry in the menu opens the old version, so the app offers to remove it.
export async function checkOldCopy() {
  if (S.hello.system !== "linux" || pref("quiet").includes("old-copy")) return;
  const old = await api("old-copy");
  if (!old.path) return;
  const [never, neverRow] = neverAgain();
  const yes = await dialog("There are two copies of QuasiVol Studio", [
    h("p", {}, `${old.version ? `Version ${old.version}` : "Another version"} is still in your home folder. Your applications menu may open it instead of this one, version ${S.hello.version}.`),
    h("p", { class: "note" }, `Removing it deletes ${old.path} and its menu entry. Your projects and settings stay.`), neverRow],
    [["Keep both", false], ["Remove the other copy", true, "primary"]]);
  if (yes) { await api("old-copy", { remove: true }); toast("The other copy was removed. The menu now opens this one."); }
  else if (yes === false && never.checked) silenceAll(["old-copy"]);
}

// ---------- what can be wrong ----------
const names = list => list.length > 3 ? `${list.slice(0, 3).join(", ")} and ${list.length - 3} more` : list.join(" and ");

// Values that were changed at this frame, but not kept with a keyframe.
const looseChannels = () => Object.keys(CHANNELS).filter(k => loose(k));
const looseObjects = () => ["camera", ...S.doc.scene.volumes.map(v => v.id), ...S.doc.scene.lights.map(l => l.id)].filter(id => objectState(selected(id)) === "loose");
function unkeyed(what, objects) {
  const c = looseChannels(), o = objects ? looseObjects() : [], all = [...c.map(nameOf), ...o.map(id => selected(id).o.name || "Camera")];
  return all.length ? { id: "unkeyed", text: `${names(all)} changed at frame ${S.frame} without a keyframe, so the ${what} leaves ${all.length > 1 ? "these changes" : "this change"} out.`, fix: ["Add keyframes", "key"] } : null;
}
export function keyLoose() {
  for (const k of looseChannels()) toggleKey(k);
  for (const id of looseObjects()) toggleObjectKey(selected(id));
  refresh();
}

async function missing(kinds, where) {
  const hidden = new Set(S.doc.scene.volumes.filter(v => !v.visible).map(v => v.path));
  const gone = (await projectFiles()).filter(f => f.missing && kinds.includes(f.kind) && !hidden.has(f.path));
  return gone.length ? { id: "missing", stop: true, text: `${names(gone.map(f => baseName(f.path)))} can't be found. Was ${gone.length > 1 ? "it moved or deleted" : "it moved, renamed or deleted"}? Choose it again ${F().baked?.own && gone.some(f => f.path === F().baked.path) ? "on the Bake page" : where}.` } : null;
}

// ---------- the size of a bake, measured before it starts ----------
const waiting = new Map();
on("job-end", j => { waiting.get(j.id)?.(); waiting.delete(j.id); });
// The estimate for exactly these settings, or null if it takes longer than people like to wait.
async function measured(settingsKey, start) {
  const now = () => S.estimate?.project === S.project && S.estimate.of === settingsKey() ? S.estimate : null;
  if (now()) return now();
  const job = await start();
  if (!job) return null;
  const slow = Symbol(), r = await Promise.race([new Promise(done => waiting.set(job, done)), new Promise(done => setTimeout(() => done(slow), 12000))]);
  if (r === slow) { waiting.delete(job); api("stop", { id: job }).catch(() => {}); return null; }
  return now();
}
// What an estimate warns of: too little disk space, a huge bake, too little memory.
function tooLarge(e) {
  if (!e || !e.data || e.data.small) return [];
  const d = e.data, all = d.disk || d.files || 0, found = [];
  if (d.free >= 0 && all > d.free * 0.97) found.push({ id: "disk", always: true, text: `The files need about ${bytes(all)}, and only ${bytes(d.free)} is free on this disk.` });
  else if (all > 20e9) found.push({ id: "large", text: `This is an extremely large bake: about ${bytes(all)}${d.frames > 1 ? ` in ${d.frames} frames` : ""}.` });
  if (d.ram > S.hello.memory * 0.85) found.push({ id: "memory", text: `Baking needs about ${bytes(d.ram)} of memory. This computer has ${bytes(S.hello.memory)}, so it may become very slow.` });
  else if (d.ramOpen > S.hello.memory * 0.85) found.push({ id: "open", text: `Blender would need about ${bytes(d.ramOpen)} of memory to open one frame. This computer has ${bytes(S.hello.memory)}.` });
  if (d.seconds > 7200) found.push({ id: "time", text: `This takes about ${duration(d.seconds)} on this computer.` });
  if (found.length) found[found.length - 1].fix = ["Change the resolution", "smaller"];
  for (const l of e.log) if (l.startsWith("Warning: ") && !/disk space/.test(l)) found.push({ id: "shape", text: l.slice(9, 10).toUpperCase() + l.slice(10) });
  return found;
}

// ---------- before a bake ----------
// o: {path, settingsKey, same, estimate}, from the Bake page.
export async function checkBake(o) {
  const gone = await missing(["mesh", "meshFrames", "code"], "on the Fractal page");
  if (gone) return ask("This can't be baked", [gone]);
  const range = isAnim() ? [T().start, Math.max(T().start, T().end)] : [0, 0], step = Math.max(1, +F().settings.step || 1);
  // Without a path the frames go into the project file.
  const count = Math.floor((range[1] - range[0]) / step) + 1, look = o.path ? await api("bake-look", { path: o.path, first: range[0], last: range[1], step }) : { count, there: o.same ? count : 0 }, resume = isAnim() && /^(true|on|1)$/.test(String(F().settings.resume)), many = look.count > 1;
  const same = look.there === look.count && o.same, found = [unkeyed("bake")];
  if (same) found.push({ id: "repeat", text: `${!o.path ? "The project has these frames" : many ? `All ${look.count} files are` : "This file is"} there already, baked with exactly these settings. Baking again gives the same result.` });
  else if (look.there && resume) found.push({ id: "mixed", text: `${look.there} of ${look.count} frames are there already and will be skipped. If you changed settings since, old and new frames mix.`, fix: ["Use a new name", "rename"] });
  else if (!o.path && (F().baked?.path || "").includes("::")) found.push({ id: "replace", text: "The frames that are packed in the project now will be replaced once all new ones are done." });
  else if (look.there) found.push({ id: "replace", text: `${many ? `${look.there} files` : `“${baseName(o.path)}”`} from another bake will be replaced.`, fix: ["Use a new name", "rename"], also: look.there === look.count ? [many ? "Use them, don't bake" : "Use it, don't bake", "use"] : null });
  if (isAnim() && range[1] > range[0] && !anyMoves() && !hasEffects()) found.push({ id: "still", text: `Nothing moves, so all ${look.count} files will be the same.`, fix: ["Bake one file", "one"] });
  if (!same) found.push(...tooLarge(await measured(o.settingsKey, o.estimate)));
  const answer = await ask("Before you bake", found);
  return answer === "rename" ? { path: look.free } : answer;
}

// ---------- before a render ----------
export async function checkRender(frames) {
  const s = S.doc.scene, found = [], seen = s.volumes.filter(v => v.visible);
  const gone = await missing(["volumes", "sequences", "images"], "on the Scene page");
  if (gone) return ask("This can't be rendered", [gone]);
  found.push(unkeyed("render", true));
  if (!seen.length) found.push({ id: "nothing", text: "No volume is visible, so the picture shows only the background." });
  else if (!cameraSees()) found.push({ id: "offscreen", text: "The camera doesn't see any volume.", fix: ["Fit the shape in", "fit"] });
  // Light can come from lights, the surroundings, flashes, or the material itself.
  const glows = v => (v.graph?.nodes || []).some(n => /emission|blackbody/.test(n.type) || (n.values?.strength?.[0] || 0) > 0 || (n.values?.blackbody?.[0] || 0) > 0) || (v.graph?.links || []).some(l => l.input === "strength" || l.input === "blackbody");
  if (seen.length && !s.lights.some(l => l.visible && l.power > 0) && !(s.environment.strength > 0) && !seen.some(glows) && !hasLightning()) found.push({ id: "dark", text: "Nothing gives light: no light is on and the surroundings are black. The picture will be black." });
  const pixels = s.output.width * s.output.height * (s.output.percent / 100) ** 2, time = S.live?.speed > 0 && S.live.voxels ? pixels * s.render.samples * frames / S.live.speed : 0;
  if (time > 12 * 3600) found.push({ id: "long", text: `This could take up to ${duration(time)}, judging by the speed of the live view.`, fix: null });
  if (fractalVolume()?.visible && isBaked() && F().baked.animated && s.volumes.length && T().end > F().baked.last) found.push({ id: "short", text: `The ${F().baked.own ? "volumes end" : "bake ends"} at frame ${F().baked.last}, the timeline at ${T().end}.` });
  return ask("Before you render", found);
}

// ---------- before the scene goes to another program ----------
export async function checkExport(where) {
  const gone = await missing(["volumes", "sequences", "images"], "on the Scene page");
  return ask(`Before you go to ${where}`, [gone && { ...gone, stop: false, always: true }, unkeyed("export", true)]);
}

// ---------- before a project with packed files is saved ----------
export async function checkPack(pack) {
  const all = (await projectFiles()).filter(f => pack[f.kind]), sum = all.reduce((n, f) => n + f.bytes, 0), gone = all.filter(f => f.missing);
  return ask("Before you save", [
    gone.length ? { id: "unpackable", always: true, stop: gone.some(f => ["volumes", "sequences", "images"].includes(f.kind)), text: `${names(gone.map(f => baseName(f.path)))} can't be found, so it can't be packed. Choose it again, or turn off packing for it in Scene Config.` } : null,
    sum > 8e9 ? { id: "bigpack", text: `The project file will hold ${bytes(sum)} before compression. Saving it can take a while.` } : null,
  ]);
}
export const quieted = () => pref("quiet").length;
export const allWarnings = () => { setPref("quiet", []); toast("All warnings are on again."); };
