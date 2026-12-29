// The menu that a right click on the fractal opens: how it is shown, what it is, and where to change it.
import { S, h, on, emit, api, edit, dialog, refresh, bytes, num, complain } from "./core.js";
import { F, T, get, isAnim } from "./channels.js";
import { View, SHOWS, PASSES, isBaked, usesOwn, frameSelected } from "./viewport.js";
import { openMenu } from "./menu.js";
import { entry } from "./shortcuts.js";
import { showEditor } from "./layout.js";
import { weightGroups } from "./weights.js";
import { solidProblem } from "./solid.js";
import { duplicateObject, removeObject } from "./page_scene.js";
import { effects } from "./effects.js";
import { EFFECTS, prefix, effectTitle } from "./effect_values.js";

const volumeOf = id => S.doc.scene.volumes.find(v => v.id === id);
const pathOf = v => v.id !== "fractal" ? v.path : isBaked() ? F().baked.path : S.draft.path;
function editMaterial(v) {
  S.selection = v.id; View.show = "image"; View.pass = "beauty";
  showEditor("nodes", "shading"); emit("page", "shading"); emit("select");
}
// Everything there is to know about a volume.
async function info(v) {
  const own = v.id === "fractal", path = pathOf(v), b = S.bounds[v.id], rows = [], add = (name, value) => value && rows.push(h("dt", {}, name), h("dd", {}, value));
  const r = path ? await api("volume", { path }).catch(() => null) : null, density = r?.grids.find(g => g.name === "density") || r?.grids[0];
  if (own) {
    add("Kind", get("mesh") ? "Mesh with fractals: " + get("mesh").replace(/.*[\\/]/, "") : get("kernel") ? "Own formula: " + get("kernel").replace(/.*[\\/]/, "") : String(get("julia")) === "true" ? "Julia set" : "Mandelbulb");
    if (!get("mesh")) add("Power and detail", `${num(get("power"), 2)}, ${num(get("iterations"), 2)} iterations`);
    add("State", usesOwn() ? "Volumes from a folder, instead of a bake" : isBaked() ? "Baked" : F().baked?.path ? "Draft. The settings changed since the last bake." : "Draft. Not baked yet.");
  }
  if (path && (!own || isBaked())) add("File", path.includes("::") ? "Packed in the project" : path);
  if (r) add(r.sequence ? "Size of a frame" : "Size", bytes(r.bytes));
  if (density?.size) add("Resolution", density.size.join(" × ") + " voxels");
  if (density) add("Filled voxels", Math.round(density.voxels).toLocaleString("en"));
  if (b) add("Box", b.hi.map((x, k) => num(x - b.lo[k], 2)).join(" × ") + " units");
  if (r) add("Grids", r.grids.map(g => g.name).join(", "));
  add("Frames", r?.sequence ? `${r.frames.first} to ${r.frames.last}` : own && isAnim() ? `${T().start} to ${T().end}` : "One, it stands still");
  if (own) add("Effects", Object.keys(EFFECTS).flatMap(k => effects(k).filter(n => get(prefix(k, n))).map(n => effectTitle(k, n))).join(", ") || "None");
  if (own) add("Painted weights", weightGroups().map(g => g.name).join(", ") || "None");
  if (S.live.memory) add("Memory of the view", bytes(S.live.memory));
  const go = await dialog(v.name || "Fractal", h("dl", { class: "facts" }, rows), [own && !isBaked() ? ["Go to Bake", "bake"] : null, path && !path.includes("::") && (!own || isBaked()) ? ["Show the file", "file"] : null, ["Close", undefined, "primary"]].filter(Boolean), { wide: true });
  if (go === "bake") emit("page", "bake"); else if (go === "file") api("reveal", { path: path.replace(/#+/, m => String(r?.frames.first ?? 1).padStart(m.length, "0")) }).catch(complain);
}
const display = how => { View.show = how; View.pass = "beauty"; emit("show-volume"); };
function openView({ x, y, id, sketch }) {
  if (!S.doc) return;
  const v = volumeOf(id), own = v?.id === "fractal", scene = !["fractal", "bake", "code"].includes(S.page), bad = solidProblem();
  if (v && scene && S.selection !== v.id) { S.selection = v.id; emit("select"); refresh(true); }
  const shown = k => !sketch && View.show === k && (k !== "image" || View.pass === "beauty");
  openMenu([
    { title: v ? v.name || "Fractal" : "View" },
    ...(v ? [{ label: "Information…", hint: "Size, resolution, file, grids and frames of this volume.", do: () => info(v) }, { label: "Edit the material", hint: "Opens the Shading page with the nodes of this volume.", do: () => editMaterial(v) }] : []),
    own ? entry("app", "view.paint", { label: "Paint weights…" }) : null,
    "-", { title: "Show as" },
    sketch || (S.page === "fractal" && !get("mesh") && !get("kernel")) ? { label: "Sketch", one: true, on: !!sketch, hint: "The quick drawing of the Fractal page.", do: () => emit("show-sketch") } : null,
    ...SHOWS.map(([k, label, hint]) => ({ label, hint, one: true, on: shown(k), off: (k !== "image" && !!bad) || (k === "weights" && !weightGroups().length), do: () => display(k) })),
    ...PASSES.map(([k, label, hint]) => ({ label, hint, one: true, on: !sketch && View.show === "image" && View.pass === k, do: () => { View.show = "image"; View.pass = k; emit("show-volume"); } })),
    sketch ? null : entry("view", "outlines", { label: "Outlines", on: View.overlays }),
    "-",
    sketch ? null : entry("view", "focus", { label: v ? "Look at it" : "Show everything", do: () => { const was = S.selection; S.selection = v ? v.id : ""; frameSelected(); S.selection = was; } }),
    scene ? entry("view", "camera", { label: View.camera ? "Leave the camera" : "Through the camera" }) : null,
    own && !isBaked() ? entry("app", "run.bake") : null, own ? entry("app", "run.mesh") : null,
    ...(v && scene ? ["-", { label: "Duplicate", hint: "Adds the same volume once more.", do: duplicateObject, off: own && !isBaked() }, { label: v.visible ? "Hide" : "Show", hint: "Hides the volume in the view and in renders.", do: () => edit(null, () => { v.visible = !v.visible; }, true) }, own ? null : { label: "Delete", hint: "Takes the volume out of the scene. Its file stays.", do: removeObject }] : []),
  ], { x, y });
}
on("view-menu", x => openView(x));
