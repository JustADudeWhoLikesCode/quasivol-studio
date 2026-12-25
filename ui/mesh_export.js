// Makes a mesh of a baked volume, for programs that can't use volumes and for 3D printing.
// The settings are kept in the project; the work itself is done by `quasivol export`.
import { S, api, edit, refresh, toast, complain, pick, bytes, duration, baseName, dirName, on, h, dialog } from "./core.js";
import { home } from "./prefs.js";
import { Panel, number, select, check, note, buttons, custom } from "./controls.js";
import { F, T } from "./channels.js";
import { jobBoxes } from "./jobs.js";
import { liveScene, isBaked, fractalVolume } from "./viewport.js";

// The same as in engine/studio/mesh_export.h.
const USUAL = { type: "glb", every: false, resolution: 384, level: 0.5, smooth: 4, keep: 100, colors: "auto", compression: "none", pictures: "png", quality: 90, pixels: 4096, blur: 0.6, tiny: 0.5, hollows: true, round: true, place: true, size: 0, up: "auto", all: false, volume: "" };
const get = k => (F().mesh_export || {})[k] ?? USUAL[k];
const X = key => ({ names: "export." + key, get: () => get(key), set: v => edit("export" + key, () => { (F().mesh_export ||= {})[key] = v; }) });
const percent = key => { const x = X(key); return { ...x, get: () => +(x.get() * 100).toFixed(3), set: v => x.set(v / 100) }; };

const settings = () => ({ ...USUAL, ...F().mesh_export });
const zipped = () => get("compression").includes("zip");
// What an export and its estimate depend on.
const settingsKey = () => { const s = settings(), v = chosen(); delete s.path; return JSON.stringify([s, v && v.path, F().baked?.key, T().start, T().end]); };

// Volumes that are files. The fractal counts once it is baked.
const ready = () => S.doc.scene.volumes.filter(v => (v === fractalVolume() ? isBaked() : v.path));
const chosen = () => ready().find(v => v.id === get("volume")) || ready().find(v => v.id === S.selection) || ready()[0];
const running = () => Object.values(S.jobs).some(j => ["export", "export-estimate"].includes(j.kind) && j.state === "running");
const TYPES = [["glb", "GLB (one file, with colors)"], ["obj", "OBJ (with colors beside it)"], ["ply", "PLY (colors in the points)"], ["stl", "STL (3D printing, no colors)"]];

export async function exportMesh(bake) {
  try {
    if (!chosen()) {
      const go = await dialog("The fractal isn't baked yet", h("p", {}, "A mesh is made from the baked volume. Bake it first, then export?"), [["Cancel", undefined], ["Bake, then export", "bake", "primary"]]);
      if (go) await bake({ then: "mesh" });
      return;
    }
    const v = chosen(), type = get("type"), ending = zipped() ? "zip" : type, ends = new RegExp(`\\.${ending}$`, "i"), before = get("path") || "";
    let path = await pick({ mode: "save", title: "Save the mesh as", types: [ending], name: (before ? baseName(before) : S.name === "Untitled" ? "fractal" : S.name).replace(/\.(glb|obj|ply|stl|zip)$/i, "") + "." + ending, start: before ? dirName(before) : S.path ? dirName(S.path) : home() });
    if (!path) return;
    if (!ends.test(path)) path += "." + ending;
    edit(null, () => { (F().mesh_export ||= {}).path = path; });
    await api("export-mesh", { scene: liveScene(true), volume: v.id, settings: settings(), path, title: "Exporting " + baseName(path), info: { path } });
  } catch (e) { complain(e); }
}
export const estimateMesh = () => api("export-mesh", { estimate: true, scene: liveScene(true), volume: chosen().id, settings: settings(), title: "Estimating the mesh", info: { project: S.project, of: settingsKey() } }).catch(complain);
on("job-end", j => {
  if (j.kind === "export-estimate" && j.state === "done") {
    S.meshEstimate = { ...j.info, data: j.result.estimate };
    api("forget", { id: j.id });
    return refresh();
  }
  if (j.kind === "export-estimate" && j.state === "failed") return toast(j.result.error || "The estimate failed.", "bad");
  if (j.kind !== "export") return;
  if (j.state === "failed") return toast(j.result.error || "The mesh could not be made.", "bad");
  if (j.state !== "done") return;
  const d = j.result.done || {};
  toast(`Saved ${baseName(d.path || j.info.path)}: ${Math.round(d.triangles || 0).toLocaleString("en")} triangles${d.frames > 1 ? " in each of " + d.frames + " files" : ""}, ${bytes(d.bytes)}.`, "good");
  for (const l of j.log.filter(l => l.startsWith("Warning: "))) toast(l.slice(9));
});

const count = n => (n >= 1e6 ? (n / 1e6).toFixed(1) + " million" : (n >= 1000 ? Math.round(n / 100) * 100 : Math.round(n)).toLocaleString("en"));
function estimateCard() {
  const el = h("div", { class: "estimate" });
  let shown = null;
  return custom(el, () => {
    const e = S.meshEstimate?.project === S.project ? S.meshEstimate : null, old = !!e && e.of !== settingsKey(), key = e && JSON.stringify(e.data) + old;
    el.classList.toggle("hidden", !e);
    if (!e || key === shown) return;
    shown = key;
    const d = e.data, many = d.frames > 1, line = (name, value, hint) => [h("dt", { title: hint }, name), h("dd", { title: hint }, value)];
    el.className = "estimate" + (old ? " old" : "");
    el.replaceChildren(h("div", { class: "jobhead" }, h("b", {}, old ? "Estimate for the settings before" : "Estimate"), ...(old ? [h("button", { type: "button", title: "Estimates again with the settings you have now.", onclick: estimateMesh }, "Again")] : []), h("button", { type: "button", "aria-label": "Close the estimate", title: "Close the estimate", onclick: () => { S.meshEstimate = null; shown = null; refresh(); } }, "✕")),
      h("dl", {}, [
        line(many ? "All files" : "File size", "about " + bytes(d.bytes), "The space the finished files take, usually within 15%."),
        ...(many ? [line("Each frame", "about " + bytes(d.each), "Measured on a frame in the middle of the animation."), line("Frames", String(d.frames), "One file for each.")] : []),
        line("Triangles", count(d.triangles) + (many ? " in each" : ""), "How many triangles the mesh gets. Most programs work well with up to a few million."),
        line("Time", d.seconds < 1 ? "less than 1 s" : "about " + duration(d.seconds), "How long the export takes on this computer."),
        line("Colors", d.colors === "pictures" ? `pictures, ${d.pixels} pixels wide` : d.colors === "points" ? "in the points" : "none", "Where the fractal's shading is stored."),
      ].flat()));
  });
}

const isStl = () => get("type") === "stl", pictured = () => ["glb", "obj"].includes(get("type")) && ["auto", "pictures"].includes(get("colors"));
export const meshExportPanel = bake => new Panel("Export as a mesh", [
  note(() => chosen() ? "Makes a surface of the baked volume, for programs that can't use volumes and for 3D printing." : "Bake the fractal first. The mesh is made from the finished volume."),
  buttons([{ label: "Export as a mesh…", how: "primary", do: () => exportMesh(bake), off: running }, { label: "Estimate size and time", do: estimateMesh, off: () => running() || !chosen() }]),
  custom(jobBoxes.export),
  estimateCard(),
  select({ label: "Volume to export", options: () => ready().map(v => [v.id, v.name]), when: () => ready().length > 1, ...X("volume"), get: () => chosen()?.id || "" }),
  select({ label: "File type", options: TYPES, ...X("type") }),
  check({ label: "Use every voxel", ...X("every") }),
  number({ label: "Mesh resolution", min: 32, max: 2048, step: 16, whole: true, hardMin: 8, hardMax: 16384, off: () => get("every"), ...X("resolution") }),
  number({ label: "Smoothing", min: 0, max: 50, step: 1, whole: true, hardMax: 500, unit: "rounds", ...X("smooth") }),
  number({ label: "Surface at density", min: 1, max: 99, step: 1, hardMin: 0.1, hardMax: 99.9, unit: "%", ...percent("level") }),
  number({ label: "Triangles to keep", min: 1, max: 100, step: 1, hardMin: 0.01, hardMax: 100, unit: "%", ...X("keep") }),
  select({ label: "Fractal's shading", options: () => [["auto", "Include it"], ...(get("type") === "ply" ? [] : [["pictures", "Include it as pictures"], ["points", "Include it in the points"]]), ["none", "Leave it out"]], when: () => !isStl(), ...X("colors") }),
  note("STL files can't hold colors. Choose GLB to include the shading.", { when: isStl }),
  select({ label: "Compression", options: () => [["none", "None (opens everywhere)"], ...(get("type") === "glb" ? [["compact", "Compact numbers"], ["zip", "ZIP archive"], ["compact+zip", "Compact numbers and ZIP"]] : [["zip", "ZIP archive"]])], ...X("compression"), get: () => get("type") === "glb" ? get("compression") : zipped() ? "zip" : "none" }),
  select({ label: "Pictures saved as", options: [["png", "PNG (exact)"], ["jpeg", "JPEG (smaller)"]], when: () => pictured(), ...X("pictures") }),
  number({ label: "Picture quality", min: 30, max: 100, step: 1, whole: true, hardMin: 1, hardMax: 100, unit: "%", when: () => pictured() && get("pictures") === "jpeg", ...X("quality") }),
  note("Compact files are about half as large, but not every program can open them. Blender can.", { when: () => get("type") === "glb" && get("compression").includes("compact") }),
  note("Unpack the ZIP file before you open the mesh in another program.", { when: zipped }),
  check({ label: "One mesh for every frame", when: () => T().end > T().start, ...X("all") }),
  number({ label: "Smooth the volume first", min: 0, max: 4, step: 0.1, hardMax: 8, unit: "steps", adv: true, ...X("blur") }),
  number({ label: "Leave out pieces under", min: 0, max: 20, step: 0.1, hardMax: 100, unit: "%", adv: true, ...X("tiny") }),
  check({ label: "Fill closed hollows", adv: true, ...X("hollows") }),
  select({ label: "Size of the pictures", options: [[1024, "1024"], [2048, "2048"], [4096, "4096"], [8192, "8192"], [16384, "16384 (very large)"]], adv: true, when: () => pictured(), ...X("pixels"), set: v => X("pixels").set(+v) }),
  check({ label: "Rounded shading", adv: true, ...X("round") }),
  check({ label: "Use its place in the scene", adv: true, ...X("place") }),
  number({ label: "Longest side", min: 0, slider: false, step: 1, adv: true, ...X("size") }),
  select({ label: "Up direction", options: [["auto", "Usual for the file type"], ["y", "Y"], ["z", "Z"]], adv: true, ...X("up") }),
], { open: isBaked() });
