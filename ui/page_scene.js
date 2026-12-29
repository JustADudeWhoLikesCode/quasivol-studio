// The Scene page: what is in the scene and where, lights, camera and surroundings.
import { home } from "./prefs.js";
import { S, h, api, edit, emit, on, refresh, toast, complain, pick, baseName, dirName } from "./core.js";
import { Panel, number, vector, select, check, text, path, color, note, buttons, custom, field } from "./controls.js";
import { selected, transformOf, valueOf, setTransform, toggleObjectKey, objectState, fractalVolume, frameSoon, isBaked, usesOwn, View, toggleCamera, cameraToView, cameraNow, fitCamera, lightPlace, besideOthers, everythingInView, focusDepth } from "./viewport.js";
import { T } from "./channels.js";
import { cleanRate } from "./time.js";

const scene = () => S.doc.scene;
const choose = id => { S.selection = id; emit("select"); refresh(true); };
const freshId = (list, base) => { let i = 1; while (list.some(x => x.id === base + i)) i++; return base + i; };
// Adds a volume file, or a whole numbered sequence, to the scene.
export async function addVolume(file) {
  try {
    file ||= await pick({ title: "Choose a volume: .vdb, .zip, or a frame of a sequence", types: ["vdb", "zip"], start: S.path ? dirName(S.path) : home() });
    if (!file) return;
    // One frame of a numbered sequence stands for all of them.
    let info = await api("volume", { path: file });
    const m = /^(.*?)(\d{2,})(\.vdb)$/i.exec(file);
    if (m) { const p = m[1] + "#".repeat(m[2].length) + m[3]; try { const q = await api("volume", { path: p }); if (q.sequence) { file = p; info = q; } } catch (e) { /* just the one file */ } }
    const graph = await api("standard-material", { grids: info.grids.filter(g => g.supported).map(g => g.name) }), id = freshId(scene().volumes, "volume");
    if (info.own) for (const n of graph.nodes) if (n.type === "math" && n.options.op === "Multiply") n.values.b = [40];
    frameSoon();
    edit(null, () => {
      scene().volumes.push({ ...structuredClone(S.hello.defaults.volume), id, name: baseName(file).replace(/[_#.\- ]*\.\w+$/, "") || "Volume", path: file, graph });
      if (info.sequence && T().end <= T().start) { T().start = info.frames.first; T().end = info.frames.last; if (info.fps) T().fps = cleanRate(info.fps); }
      S.selection = id;
    }, true);
    added = id;
  } catch (e) { complain(e); }
}
let added = "";
on("bounds", () => {
  if (!added || !S.bounds[added]) return;
  const id = added, v = scene().volumes.find(x => x.id === id), p = v && !v.keys.length && besideOthers(id);
  added = "";
  if (p) toast(`“${v.name}” is in the same place as another volume.`, "", ["Put it beside", () => { edit(null, () => { v.transform.position = p; }, true); everythingInView(); }]);
});
export async function addFractal() {
  const graph = await api("standard-material", { grids: ["density"] });
  graph.nodes.find(n => n.type === "math").values.b = [40];
  edit(null, () => { scene().volumes.unshift({ ...structuredClone(S.hello.defaults.volume), id: "fractal", name: "Fractal", graph }); S.selection = "fractal"; }, true);
}
function addLight(kind) {
  const id = freshId(scene().lights, "light"), l = { ...structuredClone(S.hello.defaults.light), id, kind, name: { point: "Point light", spot: "Spotlight", sun: "Sun" }[kind], power: kind === "sun" ? 5 : 200 };
  l.transform = lightPlace();
  edit(null, () => { scene().lights.push(l); S.selection = id; }, true);
}
export function removeObject() {
  const s = selected();
  if (!s || s.kind === "camera") return;
  edit(null, () => { const list = s.kind === "volume" ? scene().volumes : scene().lights; list.splice(list.indexOf(s.o), 1); S.selection = ""; }, true);
}
export function duplicateObject() {
  const s = selected();
  if (!s || s.kind === "camera" || s.o.id === "fractal") return toast("The fractal itself can't be duplicated. Bake it and add the file as a second volume.");
  const list = s.kind === "volume" ? scene().volumes : scene().lights, c = structuredClone(s.o);
  c.id = freshId(list, s.kind); c.name += " copy"; c.transform.position[0] += 1;
  edit(null, () => { list.push(c); S.selection = c.id; }, true);
}
// Drawn here, because symbols and emoji look different on every system.
const ICONS = {
  volume: '<path d="M4.5 12a3 3 0 0 1-.3-6A4 4 0 0 1 12 5.5a3.3 3.3 0 0 1-.5 6.5z"/>', point: '<circle cx="8" cy="8" r="3"/><path d="M8 1v2M8 13v2M1 8h2M13 8h2M3 3l1.4 1.4M11.6 11.6 13 13M3 13l1.4-1.4M11.6 4.4 13 3"/>',
  spot: '<path d="M8 2 3 13h10z"/><ellipse cx="8" cy="13" rx="5" ry="1.4"/>', sun: '<circle cx="8" cy="8" r="3.4"/><path d="M8 .8v2.4M8 12.8v2.4M.8 8h2.4M12.8 8h2.4"/>',
  camera: '<rect x="1.5" y="5" width="9" height="7" rx="1"/><path d="m10.5 8 4-2.5v6l-4-2.5z"/>', world: '<circle cx="8" cy="8" r="6"/><path d="M2 8h12M8 2c3.5 3.5 3.5 8.500 0 12M8 2C4.500 5.500 4.500 10.500 8 14"/>',
  shown: '<path d="M1.500 8C4 4 12 4 14.500 8 12 12 4 12 1.500 8z"/><circle cx="8" cy="8" r="1.800"/>', hidden: '<path d="M1.500 7c2.500 3.600 10.500 3.600 13 0M4 9.600 3 11.500M8 10.200v2.200M12 9.600l1 1.900"/>',
};
const icon = k => { const s = h("span", { class: "ico", "aria-hidden": "true" }); s.innerHTML = `<svg viewBox="0 0 16 16" width="15" height="15" fill="none" stroke="currentColor" stroke-width="1.3" stroke-linejoin="round" stroke-linecap="round">${ICONS[k]}</svg>`; return s; };
const OBJECT_HINTS = {
  volume: "A volume in the scene. Click to select it and change where it is, how large and how dense.",
  point: "A lamp that shines in all directions. Click to change its strength, color and place.", spot: "A lamp that shines in a cone. Click to change its strength, color, angle and place.", sun: "Light from far away, the same everywhere. Click to change its strength, color and direction.",
  camera: "Where the final picture is taken from. Click to change its place, lens and blur.", world: "What is behind everything, and the light that comes from all around.",
};
const list = h("div", { class: "objects", role: "listbox", "aria-label": "Objects" });
function drawList() {
  const item = (id, kind, name, o) => h("div", { class: "object" + (S.selection === id ? " on" : ""), role: "option", "aria-selected": S.selection === id, tabIndex: 0, title: OBJECT_HINTS[kind], onclick: () => choose(id), onkeydown: e => { if (e.key === "Enter" || e.key === " ") { e.preventDefault(); choose(id); } if (e.key === "Delete" || e.key === "Backspace") { choose(id); removeObject(); } } }, icon(kind), h("span", { class: "grow" }, name),
    o ? h("button", { type: "button", title: o.visible ? "Hide it, also in renders" : "Show it again", "aria-label": (o.visible ? "Hide " : "Show ") + name, onclick: e => { e.stopPropagation(); edit(null, () => { o.visible = !o.visible; }, true); } }, icon(o.visible ? "shown" : "hidden")) : null);
  list.replaceChildren(...scene().volumes.map(v => item(v.id, "volume", v.name + (v.id === "fractal" ? (isBaked() ? "" : "  (draft)") : ""), v)), ...scene().lights.map(l => item(l.id, l.kind, l.name, l)), item("camera", "camera", "Camera"), item("environment", "world", "Surroundings"));
}

// The diamond of an object. One keyframe holds its place, turn, size and main value together.
const keyedRow = s => ({ keyState: () => objectState(s()), keyClick: () => toggleObjectKey(s()) });
// Position, rotation and scale of what is selected, or of the camera.
function transformRows(kinds) {
  const s = () => selected(kinds === "camera" ? kinds : undefined), id = () => kinds === "camera" ? kinds : S.selection, set = (k, v) => edit("t" + id() + k, () => setTransform(s(), { [k]: v })), K = keyedRow(s);
  return [
    vector({ ...K, label: "Position", step: 0.1, get: () => transformOf(s()).position, set: v => set("position", v) }),
    vector({ ...K, label: "Rotation", step: 1, when: () => s()?.o.kind !== "point", get: () => transformOf(s()).rotation, set: v => set("rotation", v) }),
    kinds === "volume" ? vector({ ...K, label: "Scale", step: 0.1, get: () => transformOf(s()).scale, set: v => set("scale", v) }) : null,
    kinds === "volume" ? number({ ...K, label: "Size", min: 0.05, max: 5, step: 0.01, get: () => transformOf(s()).scale[0], set: v => { const c = transformOf(s()).scale, k = v / (c[0] || 1); set("scale", c.map(x => +(x * k).toFixed(5))); } }) : null,
    buttons([{ label: "", hint: "Remembers or forgets where this object is at this frame. With two or more keyframes it moves.", text: () => ({ key: "◆ Remove keyframe", loose: "◆ Keep as keyframe" })[objectState(s())] || "◇ Keyframe here", do: () => toggleObjectKey(s()) }, { label: "Clear keyframes", when: () => s()?.o.keys.length > 0, do: () => edit(null, () => { const o = s().o, t = structuredClone(transformOf(s())); o.keys = []; o.transform = t; }, true) }]),
  ];
}
// The camera has its own panel, on the Scene page and on the Render page.
export function cameraPanel(o) {
  const cam = () => selected("camera"), c = () => scene().camera, K = keyedRow(cam), f = (key, make, o) => field(c, key, make, { names: "camera." + key, ...o }), lens = (k, v) => edit("camera" + k, () => setTransform(cam(), {}, { [k]: v }));
  return new Panel("Camera", [
    buttons([{ label: "", hint: "Switches between your own view and what the camera sees, which is what gets rendered.", text: () => View.camera ? "Leave the camera" : "Look through it", do: toggleCamera }, { label: "Camera to view", off: () => View.camera, do: cameraToView }, { label: "Fit the volume", do: fitCamera }]),
    check({ label: "Moves with the view", off: () => !View.camera, get: () => View.lock, set: v => { View.lock = v; refresh(); } }),
    ...transformRows("camera"),
    number({ ...K, label: "Focal length", unit: "mm", min: 10, max: 200, step: 1, digits: 2, hardMin: 1, get: () => cameraNow().focalLength, set: v => lens("value", v) }),
    check({ label: "Depth of field", get: () => c().depthOfField, set: v => edit(null, () => {
      c().depthOfField = v;
      const usual = S.hello.defaults.scene.camera, now = cameraNow(), d = v && now.focusDistance === usual.focusDistance && focusDepth();
      // Sharp at the nearest volume, and an opening that shows at this distance: a real lens would hardly blur something this large.
      if (d) setTransform(cam(), {}, { focus: d, ...(now.fStop === usual.fStop ? { fStop: Math.max(0.1, +(now.focalLength / 1000 / (0.025 * d)).toFixed(2)) } : {}) });
    }, true) }),
    select({ label: "Focus on", options: () => [["", "Choose a volume…"], ...scene().volumes.map(v => [v.id, v.name])], off: () => !c().depthOfField, when: () => scene().volumes.length > 0, get: () => "", set: id => { const d = id && focusDepth(id); if (d) lens("focus", d); } }),
    number({ ...K, label: "Focus distance", min: 0.1, max: 30, hardMin: 0.01, off: () => !c().depthOfField, get: () => cameraNow().focusDistance, set: v => lens("focus", v) }),
    number({ ...K, label: "Lens opening (f-stop)", min: 0.1, max: 22, step: 0.1, hardMin: 0.05, off: () => !c().depthOfField, get: () => cameraNow().fStop, set: v => lens("fStop", v) }),
    f("sensorWidth", number, { label: "Sensor width", unit: "mm", min: 1, slider: false, step: 1, adv: true }),
  ], o);
}
// The side panel of the Scene page: the list of objects and the settings of the selected one.
export function scenePanels() {
  const s = selected(), env = () => scene().environment, out = [], mode = m => () => env().mode === m;
  out.push(new Panel("Objects", [custom(list, drawList), buttons([
    { label: "+ Volume…", do: () => addVolume() }, { label: "+ Point light", do: () => addLight("point") }, { label: "+ Spot", do: () => addLight("spot") }, { label: "+ Sun", do: () => addLight("sun") }, { label: "+ Fractal", when: () => !fractalVolume(), do: addFractal }], { pairs: true })]));
  if (S.selection === "environment") {
    const f = (key, make, o) => field(env, key, make, { names: "environment." + key, ...o });
    out.push(new Panel("Surroundings", [
      f("mode", select, { label: "Kind", options: [["solid", "One color"], ["gradient", "Gradient"], ["sky", "Physical sky"], ["hdri", "Picture (HDRI)"]], structure: true }),
      f("strength", number, { label: "Brightness", min: 0, max: 5 }),
      f("color", color, { label: "Color", when: mode("solid") }),
      f("top", color, { label: "Top", when: mode("gradient") }), f("horizon", color, { label: "Horizon", when: mode("gradient") }), f("bottom", color, { label: "Bottom", when: mode("gradient") }),
      f("horizonSharpness", number, { label: "Horizon sharpness", min: 0.1, max: 8, adv: true, when: mode("gradient") }),
      f("sunElevation", number, { label: "Sun height", min: -10, max: 90, step: 0.5, unit: "°", hardMin: -90, hardMax: 90, when: mode("sky") }), f("sunRotation", number, { label: "Sun direction", min: 0, max: 360, step: 1, unit: "°", when: mode("sky") }),
      f("sunIntensity", number, { label: "Sun strength", min: 0, max: 2, when: mode("sky") }), f("haze", number, { label: "Haze", none: 0, some: 1, min: 0, max: 10, adv: true, when: mode("sky") }),
      f("hdriPath", path, { label: "Picture", types: ["hdr", "exr", "png", "jpg", "jpeg", "tif", "tiff"], when: mode("hdri"), structure: true }),
      f("rotation", number, { label: "Turn", min: 0, max: 360, step: 1, unit: "°", adv: true }), f("tint", color, { label: "Tint", adv: true }),
      f("visibleToCamera", check, { label: "Show it behind the volume" }),
    ]));
  } else if (s?.kind === "volume") {
    const v = () => selected()?.o, f = (key, make, o) => field(v, key, make, { names: "volumes." + key, ...o }), fractal = s.o.id === "fractal", b = () => S.bounds[S.selection];
    out.push(new Panel(fractal ? "Fractal in the scene" : "Volume", [
      f("name", text, { label: "Name", structure: true }),
      fractal ? note(() => usesOwn() ? "Shows volumes you already have. They are chosen on the Bake page." : isBaked() ? `Shows the baked file ${baseName(S.doc.fractal.baked.path)}.` : "Shows a quick draft. Bake it on the Bake page for full detail.") : f("path", path, { label: "File", types: ["vdb", "zip"], structure: true }),
      ...transformRows("volume"),
      f("origin", vector, { label: "Pivot", adv: true }),
      f("undoBakedRotation", check, { label: "The rotation above is already in the file", adv: true }),
      f("interpolation", select, { label: "Between voxels", options: [["closest", "Blocky"], ["linear", "Smooth"], ["cubic", "Smoothest"]] }),
      f("precision", select, { label: "Memory", options: [["auto", "Automatic"], ["lossless", "Exact"], ["compact", "Compact"]], adv: true }),
      f("frameOffset", number, { label: "Start later by", none: 0, some: 10, unit: "frames", slider: false, step: 1, whole: true, hardMin: -1e6, adv: true }),
      f("sequenceEnd", select, { label: "Outside the sequence", options: [["hold", "Hold the last frame"], ["loop", "Repeat"], ["hide", "Hide"]], adv: true }),
      note(() => b() ? b().grids.map(g => `${g.name}: ${g.size ? g.size.join(" × ") : ""} · ${(g.voxels / 1e6).toFixed(g.voxels < 1e7 ? 2 : 0)} million voxels${g.supported ? "" : " (not supported)"}`).join("\n") : "", { adv: true }),
    ]));
  } else if (s?.kind === "light") {
    const l = () => selected()?.o, f = (key, make, o) => field(l, key, make, { names: "lights." + key, ...o }), kind = k => () => l()?.kind === k;
    out.push(new Panel("Light", [
      f("name", text, { label: "Name", structure: true }),
      f("kind", select, { label: "Kind", options: [["point", "Point"], ["spot", "Spot"], ["sun", "Sun"]], structure: true }),
      number({ ...keyedRow(selected), label: "Brightness", min: 0, max: s.o.kind === "sun" ? 20 : 1000, step: s.o.kind === "sun" ? 0.1 : 1, digits: 2, get: () => valueOf(selected()), set: v => edit("power" + S.selection, () => setTransform(selected(), {}, { value: v })) }),
      f("color", color, { label: "Color" }),
      f("radius", number, { label: "Radius", min: 0, max: 2, when: () => l()?.kind !== "sun" }),
      f("spotAngle", number, { label: "Cone", min: 1, max: 175, step: 1, unit: "°", when: kind("spot") }), f("spotBlend", number, { label: "Soft edge", min: 0, max: 1, when: kind("spot") }),
      f("sunAngle", number, { label: "Sun size", min: 0, max: 20, step: 0.1, unit: "°", adv: true, when: kind("sun") }),
      ...transformRows("light"),
    ]));
  }
  if (s && s.kind !== "camera") out.push(new Panel("Edit", [buttons([{ label: "Duplicate", do: duplicateObject }, { label: "Delete", do: removeObject }])], { open: false }));
  out.push(Object.assign(cameraPanel({ open: S.selection === "camera" }), { as: S.selection === "camera" ? "Selected camera" : "Camera" }));  // opens by itself when the camera is selected
  return out;
}
