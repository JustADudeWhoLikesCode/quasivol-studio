// Volumes that are there already, in the place of a new bake: the person chooses
// their folder, and the scene shows them instead of the fractal's own bake.
import { S, h, api, edit, refresh, dialog, toast, complain, pick, baseName } from "./core.js";
import { home } from "./prefs.js";
import { F, T } from "./channels.js";
import { Panel, path, note, buttons } from "./controls.js";
import { frameSoon, fractalVolume, isBaked, usesOwn } from "./viewport.js";
import { volumeSets, folderOfVolumes } from "./volume_sets.js";
import { effectOf } from "./effect_values.js";
import { cleanRate } from "./time.js";
import { addFractal } from "./page_scene.js";

const frames = s => s.count > 1 ? `${s.name}, frames ${s.first} to ${s.last}` : s.name;
// The grids the fractal's material reads.
const read = () => [...new Set((fractalVolume()?.graph?.nodes || []).filter(n => n.type === "grid").map(n => n.options.grid))];
const unread = () => { if (!usesOwn()) return false; const have = F().baked.grids || [], want = read(); return have.length > 0 && want.length > 0 && !want.some(g => have.includes(g)); };
const offRange = () => usesOwn() && F().baked.animated && (T().start !== F().baked.first || T().end !== F().baked.last);
const fitTimeline = () => edit(null, () => { T().start = F().baked.first; T().end = F().baked.last; }, true);

// Frames that exist only in the project file would be gone with the next save.
const mayReplace = async () => !(isBaked() && F().baked.path.includes("::")) || !!(await dialog("The project's frames are replaced",
  h("p", {}, "The volumes that are packed in the project now are left out when you save it the next time. To keep them, copy them out first with File > Unpack the volumes."), [["Cancel", undefined], ["Go on", true, "primary"]]));

// Asks for a folder, and for one of its animations if there are several. at: what to use, without asking.
// True once the scene shows them.
export async function useVolumes(at) {
  try {
    if (!at) {
      const b = F().baked, folder = await pick({ mode: "folder", title: "Choose the folder with your volumes", start: usesOwn() && !b.path.includes("::") ? folderOfVolumes(b.path) : F().output ? folderOfVolumes(F().output) : home() });
      return folder ? await useFolder(folder) : false;
    }
    const info = await api("volume", { path: at });
    if (!(await mayReplace())) return false;
    if (!fractalVolume()) await addFractal();
    const grids = info.grids.map(g => g.name), effects = grids.filter(g => effectOf(g) && !effectOf(g).key), merged = info.grids.flatMap(g => (g.merged || "").split(" ").filter(Boolean)), named = l => JSON.stringify([l.map(g => [g, "on"]), 0]), f = info.frames;
    frameSoon();
    if (isBaked() && !usesOwn()) earlier = { project: S.project, baked: F().baked };
    edit(null, () => {
      F().baked = { path: at, own: true, animated: info.sequence, first: f.first, last: f.last, count: f.count, grids, standard: !!info.own, ...(effects.length ? { lightning: named(effects) } : {}), ...(merged.length ? { merged: named(merged) } : {}) };
      if (info.sequence && T().end <= T().start) { T().start = f.first; T().end = f.last; if (info.fps) T().fps = cleanRate(info.fps); }
    }, true);
    if (offRange()) toast(`The volumes are frames ${f.first} to ${f.last}. The timeline is ${T().start} to ${T().end}.`, "", ["Fit the timeline", fitTimeline]);
    else toast(`The scene shows ${info.sequence ? `${f.count} frames` : "the volume"} from “${baseName(folderOfVolumes(at))}”. Nothing has to be baked.`, "good");
    return true;
  } catch (e) { complain(e); return false; }
}
// path: a folder, or one of the files in it.
async function useFolder(path) {
  try {
    if (/\.(vdb|zip)$/i.test(path)) return await useVolumes(path);
    const d = await api("list", { path }), bare = p => p.replace(/\\/g, "/").replace(/\/$/, "");
    // For a folder that isn't there, the list is that of the one around it.
    if (!path.startsWith("~") && bare(d.path) !== bare(path)) throw new Error(`The folder “${baseName(bare(path))}” can't be found.`);
    const sets = volumeSets(d.path, d.files);
    if (!sets.length) throw new Error(`There are no volumes in “${baseName(d.path)}”. Choose the folder that the .vdb or .zip files are in.`);
    let one = sets[0];
    if (sets.length > 1) {
      const list = h("select", { "aria-label": "Volumes" }, sets.map((s, i) => h("option", { value: i }, frames(s) + (s.zipped ? " (ZIP)" : ""))));
      if (!(await dialog("Which volumes?", [h("p", {}, `“${baseName(d.path)}” has ${sets.length} different ones.`), list], [["Cancel", undefined], ["Use these", true, "primary"]]))) return false;
      one = sets[+list.value];
    }
    return await useVolumes(one.path);
  } catch (e) { complain(e); return false; }
}
// The fractal's own bake from before, if there was one.
let earlier = null;
export async function backToFractal() {
  if (await mayReplace()) edit(null, () => { if (earlier?.project === S.project && !earlier.baked.path.includes("::")) F().baked = structuredClone(earlier.baked); else delete F().baked; }, true);
}
// The material that a volume of these grids gets when it is new.
async function newMaterial() {
  const b = F().baked, graph = await api("standard-material", { grids: b.grids });
  if (b.standard) for (const n of graph.nodes) if (n.type === "math" && n.options.op === "Multiply") n.values.b = [40];
  edit(null, () => { fractalVolume().graph = graph; }, true);
}
const place = () => F().baked.path.includes("::") ? "the project file" : `“${baseName(folderOfVolumes(F().baked.path))}”`;
// For the Fractal page, whose settings change nothing that is seen meanwhile.
export const ownNote = () => [
  note(() => `The scene shows volumes from ${place()}. What you change here shows once you go back to the fractal.`, { how: "warn", when: usesOwn }),
  buttons([{ label: "Back to the fractal", do: backToFractal }], { when: usesOwn }),
];
const said = () => {
  const b = F().baked, gaps = b.last - b.first + 1 - b.count, name = b.path.includes("::") ? "Packed in the project file" : baseName(b.path);
  if (!b.animated) return name;
  return `${name}: ${b.count} frames, ${b.first} to ${b.last}.` + (gaps > 1 ? ` ${gaps} frames in between are missing, so the ones before them are shown.` : gaps ? " A frame in between is missing, so the one before it is shown." : "");
};
export const ownPanel = () => new Panel("Volumes You Already Have", [
  path({ label: "Folder", mode: "folder", names: "volumes.folder", get: () => usesOwn() && !F().baked.path.includes("::") ? folderOfVolumes(F().baked.path) : "", set: async p => { await (p ? useFolder(p) : usesOwn() && backToFractal()); refresh(); }, start: () => F().output ? folderOfVolumes(F().output) : home() }),
  note("Choose a folder of .vdb files, and the scene, renders and exports use them. Nothing is baked again.", { when: () => !usesOwn() }),
  note(said, { when: usesOwn }),
  note(() => `The timeline is ${T().start} to ${T().end}.`, { when: offRange }),
  note(() => `The material uses “${read().join(", ")}”, and these files have ${F().baked.grids.map(g => `“${g}”`).join(", ")}.`, { how: "warn", when: unread }),
  buttons([{ label: "Back to the fractal", do: backToFractal }, { label: "Fit the timeline", when: offRange, do: fitTimeline }, { label: "Set up the material", when: unread, do: newMaterial }], { when: usesOwn }),
]);
