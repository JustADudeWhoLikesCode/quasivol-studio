// Puts the changes of an undo step (see history.js) into words, for the edit
// overlay. Nothing here touches the page, so that it can be tested by itself.
import { EFFECTS, prefix, effectOf, effectTitle } from "./effect_values.js";

// What each setting is called, by "section.field", where that isn't its name in
// the file. The panels add their choices and units when they are made.
const NAMES = {
  settings: { mesh: "Mesh", relief: "Relief", mesh_fractal: "Kind", box_number: "Boxes side by side", box_stretch: "Stretch to long parts", relief_layout: "Placed", relief_weights: "Where it goes", relief_weights_invert: "Where nothing is painted", relief_repeat: "Repeated around", relief_side: "Direction", relief_profile: "Height follows", relief_turned: "Each in another direction", relief_seed: "Arrangement", holes: "Holes", hole_number: "Triangles with holes", hole_hollow: "Hollow, to look through", protect_thin: "Protect thin parts", mesh_frame: "Frame of the mesh", mesh_after: "After its last frame", mesh_rest: "Pattern made for frame", mesh_fill: "Inside", mesh_thickness: "Thickness of the surface", mesh_up: "Up in the file", mesh_fit: "Fit to the usual size", engine: "Language", kernel: "Formula", kernel_tool: "Program to use", formula: "Angle formula", grids: "What to store", trap: "Color pattern from", threshold: "Density cutoff", voxel_size: "Voxel size", bounds: "Area to bake", cube: "Same box in every frame", padding: "Empty border", scale: "Size of one unit",
    zip_level: "Compression level", step: "Every Nth frame", resume: "Skip frames that are already there", report: "Write a table of the results (.csv)", zip_every: "ZIP every … frames", zip_every_gb: "ZIP every … GB", zip_delete: "Delete frames once zipped", zip_repeats: "Repeated frames in a ZIP",
    threads: "Processor threads", memory_limit: "Memory limit", de_safety: "Skip empty space by", exact_interior: "Check every inside point", preflight: "Estimate before baking", merge_effects: "Merge drips and smoke into the fractal" },
  fractal: { animated: "Animate the fractal", packFrames: "Pack each frame, then delete it", output: "Save the volume as" },
  volumes: { path: "File", origin: "Pivot", undoBakedRotation: "The rotation above is already in the file", interpolation: "Between voxels", precision: "Memory", frameOffset: "Start later by", sequenceEnd: "Outside the sequence", visible: "Shown" },
  lights: { power: "Brightness", spotAngle: "Cone", spotBlend: "Soft edge", sunAngle: "Sun size", visible: "Shown" },
  environment: { mode: "Kind", strength: "Brightness", sunElevation: "Sun height", sunRotation: "Sun direction", sunIntensity: "Sun strength", hdriPath: "Picture", rotation: "Turn", visibleToCamera: "Show it behind the volume" },
  camera: { fStop: "Lens opening (f-stop)" },
  render: { samples: "Most samples", noiseThreshold: "Stop when noise is below", denoise: "Remove noise", mode: "Method", adaptive: "Spend samples where they are needed", minSamples: "Fewest samples", maxBounces: "Light bounces", rouletteStart: "Drop faint light after", clampIndirect: "Limit bright spots", clampDirect: "Limit direct light",
    stepRate: "Step size", shadowStepRate: "Shadow step size", maxSteps: "Most steps", simplifyAfter: "Soften scattering after", simplifyAmount: "Amount of softening", emissionResolution: "Detail of the volume's light", filterWidth: "Pixel filter", prefilter: "Clean color and direction first", denoiseQuality: "Denoiser quality",
    seed: "Noise pattern", animateSeed: "New noise pattern in every frame", viewportSamples: "Samples", viewportDenoise: "Remove noise in the live view" },
  output: { folder: "Save images in", percent: "Scale", transparent: "Transparent background", transparentGlow: "Keep light on a transparent background", alphaMode: "Transparency stored as", baseName: "File name", saveRawEXR: "Also save the image before denoising (EXR)", overwrite: "Replace existing images", reuseIdentical: "Copy frames that would look the same",
    checkpointSeconds: "Save progress every", view: "Color look", gamma: "Middle tones (gamma)" },
  bloom: { enabled: "Shine around bright parts (bloom)", intensity: "Shine strength", size: "Shine size", threshold: "Shine starts at", knee: "Shine starts softly", tint: "Shine tint" },
  timeline: { start: "First frame", end: "Last frame", fps: "Frames per second", step: "Every Nth frame", interpolation: "Between keyframes", playback: "Play", speed: "Speed", display: "Show time as" },
};
export const KNOWN = { position: { label: "Position" }, rotation: { label: "Rotation", unit: "°" }, scale: { label: "Scale" }, "settings.julia": { label: "Fractal", options: [["true", "Julia set"], ["false", "Mandelbulb"]] } };
for (const [section, l] of Object.entries(NAMES)) for (const [k, label] of Object.entries(l)) KNOWN[`${section}.${k}`] = { label };
for (const k of ["lights.color", "environment.color", "environment.top", "environment.horizon", "environment.bottom", "environment.tint", "bloom.tint"]) KNOWN[k] = { label: words(k.split(".")[1]), ...KNOWN[k], color: true };
for (const k of ["settings.mesh", "settings.kernel", "settings.kernel_tool", "fractal.output", "volumes.path", "environment.hdriPath", "output.folder"]) KNOWN[k].file = true;
KNOWN["settings.kernel"].options = [["", "Built in"]]; KNOWN["camera.focalLength"] = { label: "Focal length", unit: "mm" };
export function learn(o) {
  if (!o.names || !o.label) return;
  const { label, options, unit, isColor } = o;
  const was = KNOWN[o.names];
  KNOWN[o.names] = { label, options: options || was?.options, unit: unit || was?.unit, color: isColor || was?.color, file: was?.file };
}

// The sliders of the Shading page change these values of the nodes.
export const QUICK = { "principled.color": "Color", "principled.anisotropy": "Direction of scattering", "principled.strength": "Own light", "principled.emission": "Own light color", "principled.absorption": "Color of thick parts", "math.b": "Density" };

const SHAPE = /^(in_.*|engine|kernel|kernel_tool|power|iterations|bailout|formula|theta_phase|phi_phase|julia.*|rotation_.|mesh.*|freedom|box_.*|relief.*|hole.*|protect_thin|lightning.*|drip.*|smoke.*)$/;
const LOOK = /^(view|exposure|contrast|saturation|gamma)$/;
const LIVE = /^viewport/;
const PLACES = { camera: "Camera", environment: "Surroundings", render: "Quality", bloom: "Look", output: "Render", timeline: "Scene Config" };
const KEY_PARTS = { f: "frame", v: "value", mode: "interpolation", ease: "easing" };
export function words(k) { const t = String(k).replace(/_/g, " ").replace(/([a-z])([A-Z])/g, "$1 $2").toLowerCase(); return t[0].toUpperCase() + t.slice(1); }
const short = (t, n = 44) => t.length > n ? t.slice(0, n - 1) + "…" : t;
const round = x => String(+(+x).toPrecision(Math.abs(x) >= 1000 ? 7 : 5));
const count = (n, one) => `${n} ${one}${n === 1 ? "" : "s"}`;

// A value as the panels show it.
export function say(v, info = {}, hex) {
  const list = typeof info.options === "function" ? info.options() : info.options, chosen = list?.find(([x]) => String(x) === String(v ?? ""));
  if (chosen) return chosen[1];
  if (v === undefined || v === null || v === "") return "nothing";
  const unit = info.unit ? (info.unit === "°" || info.unit === "%" ? info.unit : " " + info.unit) : "";
  if (typeof v === "boolean") return v ? "on" : "off";
  if (typeof v === "number") return round(v) + unit;
  if (Array.isArray(v)) return v.every(x => typeof x === "number") ? (info.color && hex ? hex(v) : v.map(round).join(", ") + unit) : count(v.length, "entry").replace("entrys", "entries");
  if (typeof v === "object") return "…";
  if (/^-?[\d.]+(e-?\d+)?$/i.test(v)) return round(v) + unit;
  return short(info.file ? v.replace(/.*[\\/]/, "") : v);
}

// c: { doc, channels, grids, spec, nodes, inNodes, hex, modes, material }. Gives [{ where, name, from, to, note, color }].
export function describe(changes, c) {
  const out = [], curves = new Set(changes.filter(x => x.p[1] === "curves").map(x => x.p[2])), groups = new Map();
  const add = (where, name, x, info = {}) => {
    const l = { where, name };
    if ("i" in x) l.note = "changed";
    else { l.from = say(x.o, info, c.hex); l.to = say(x.n, info, c.hex); if (info.color) l.color = [x.o, x.n].map(v => v ? c.hex(v) : ""); if (l.from === l.to) return; }
    out.push(l);
  };
  // Several changes of one thing become one line.
  const group = (key, make) => { let g = groups.get(key); if (!g) { g = make(); groups.set(key, g); out.push(g); } return g; };
  const known = (section, k) => KNOWN[`${section}.${k}`] || KNOWN[k] || { label: words(k) };
  const keyList = (where, name, x) => {
    const more = x.a.length - x.r.length, l = more > 0 ? x.a : x.r, at = k => k.f ?? k.frame;
    const when = Math.abs(more) === 1 && l.length === 1 ? " at frame " + round(at(l[0])) : "";
    out.push({ where, name, note: more === 0 ? count(l.length, "keyframe") + " changed" : count(Math.abs(more), "keyframe") + (more > 0 ? " added" : " removed") + when });
  };

  // Adding, moving or removing a whole effect changes many settings, but is one thing to the reader.
  const whole = new Set();
  for (const [kind, { title }] of Object.entries(EFFECTS)) {
    const its = changes.filter(x => x.p[1] === "settings" && effectOf(x.p[2] || "")?.kind === kind), stack = [...new Set(its.map(x => effectOf(x.p[2]).n))];
    const came = stack.filter(n => n > 1 && its.some(x => x.p[2] === prefix(kind, n) && (x.o === undefined || x.n === undefined)));
    if (!came.length && stack.length < 2) continue;
    whole.add(kind);
    const last = Math.max(...came), gone = its.find(x => x.p[2] === prefix(kind, last))?.n === undefined;
    out.push({ where: "Fractal", name: title, note: !came.length ? "order of the effects changed" : gone ? "effect removed" : `effect ${last} added` });
  }
  for (const x of changes) {
    const [a, b, k, ...r] = x.p;
    if (a === "fractal" && b === "baked") {
      // Volumes chosen from a folder, or no longer. Other bakes aren't edits.
      const own = v => k === undefined ? !!v?.own : k === "own" && !!v, had = own(x.o), has = own(x.n);
      if (had || has || (k === "path" && c.doc.fractal.baked?.own)) group("own", () => ({ where: "Bake", name: "Volumes you already have", note: has || k === "path" ? "used in place of the bake" : "not used any more" }));
      continue;
    }
    if (a === "fractal" && (["kept", "kernelRev", "baked"].includes(b) || (["settings", "curves"].includes(b) && whole.has(effectOf(k || "")?.kind)))) continue;  // follows from other changes, or was said above
    if (a === "fractal" && b === "settings" && k !== undefined) {
      if (curves.has(k)) continue;  // the text of a curve that is described below
      const ch = c.channels[k], usual = c.spec[k]?.default, bool = c.spec[k]?.type === "bool", stored = y => String(y ?? usual).split(/[\s,]+/).filter(Boolean).map(g => c.grids[g] || g).join(", "), v = y => k === "grids" ? stored(y) : y === undefined || y === "" ? (bool ? usual === "on" : usual) : bool ? y === true || y === "on" : y;
      const e = effectOf(k), info = ch ? { label: ch.full || ch.label, unit: ch.unit } : e && !e.key ? { label: effectTitle(e.kind, e.n) } : known("settings", k);
      add(SHAPE.test(k) ? "Fractal" : "Bake", info.label, "i" in x ? x : { o: v(x.o), n: v(x.n) }, info);
    } else if (a === "fractal" && b === "curves") {
      const name = c.channels[k]?.full || c.channels[k]?.label || words(k);
      if (k === undefined) out.push({ where: "Graph editor", name: "Curves", note: "changed" });
      else if (!r.length) out.push({ where: "Graph editor", name, note: x.n === undefined ? "doesn't move any more" : x.o === undefined ? `now moves: ${count(x.n.keys?.length || 0, "keyframe")}` : "changed" });
      else if (r[0] === "keys" && "i" in x) keyList("Graph editor", name, x);
      else if (r[0] === "keys" && r.length > 2) {
        const g = group("curve " + k, () => ({ where: "Graph editor", name, keys: new Map() }));
        if (!g.keys.has(r[1])) g.keys.set(r[1], []);
        g.keys.get(r[1]).push([r[2], x.o, x.n]);
      } else add("Graph editor", `${name}, ${r[0] === "keys" ? "keyframes" : words(r[0]).toLowerCase()}`, x);
    } else if (a === "fractal" && b === "mesh_export") {
      if (k !== "path" && !(k === undefined && !x.n)) add("Export as a mesh", k ? known("export", k).label : "Settings", k ? x : { i: 0 }, known("export", k));
    } else if (a === "fractal" && b === "weights") {
      group("weights", () => ({ where: "Weight Paint", name: "Painted weights", note: "changed" }));
    } else if (a === "fractal") add("Fractal", known("fractal", b).label, x, known("fractal", b));
    else if (a === "scene" && (b === "volumes" || b === "lights")) {
      const one = b === "volumes" ? "volume" : "light";
      if ("i" in x && k === undefined) {
        const n = l => l.map(o => o.name).join(", ");
        if (x.a.length > x.r.length) out.push({ where: "Scene", name: n(x.a), note: `${one} added` });
        else if (x.a.length < x.r.length) out.push({ where: "Scene", name: n(x.r), note: `${one} removed` });
        else out.push({ where: "Scene", name: n(x.a), note: "changed" });
        continue;
      }
      const o = c.doc.scene[b][k] || {}, where = o.name || words(one);
      if (r[0] === "graph") {
        const g = group("graph " + k, () => ({ where, name: "Material", graph: [] }));
        g.graph.push(x); g.after = o.graph;
      } else if (r[0] === "transform" && r.length > 1) add(where, known(b, r[1]).label, x, known(b, r[1]));
      else if (r[0] === "keys" && "i" in x) keyList(where, "Movement", x);
      else if (r[0] === "keys" && r.length > 2) { const f = r[r.length - 1], i = known(b, f); add(where, `${i.label} at frame ${o.keys?.[r[1]]?.frame ?? "?"}`, x, i); }
      else if (r.length) add(where, known(b, r[0]).label, x, known(b, r[0]));
      else out.push({ where, name: words(one), note: "changed" });
    } else if (a === "scene" && k !== undefined) {
      const where = b === "output" && LOOK.test(k) ? "Look" : b === "render" && LIVE.test(k) ? "Live view" : PLACES[b] || words(b);
      if (k === "transform" && r.length) add(where, known(b, r[0]).label, x, known(b, r[0]));
      else if (k === "keys" && "i" in x) keyList(where, "Movement", x);
      else if (k === "keys" && r.length > 1) { const f = r[r.length - 1], i = known(b, f); add(where, `${i.label} at frame ${c.doc.scene[b].keys?.[r[0]]?.frame ?? "?"}`, x, i); }
      else add(where, known(b, k).label, x, known(b, k));
    } else out.push({ where: "Project", name: words(b ?? a), note: "changed" });
  }

  for (const g of out) {
    if (g.keys) {
      const [[i, list]] = g.keys, now = c.doc.fractal.curves[changes.find(x => x.p[1] === "curves" && (c.channels[x.p[2]]?.label || words(x.p[2])) === g.name).p[2]]?.keys[i];
      if (g.keys.size > 1) g.note = `${count(g.keys.size, "keyframe")} changed`;
      else {
        const plain = list.filter(([p]) => KEY_PARTS[p]);
        g.name += `, keyframe at ${round(now?.f ?? 0)}`;
        g.note = plain.length ? plain.map(([p, o, n]) => `${KEY_PARTS[p]} ${p === "mode" ? c.modes(o) : say(o)} → ${p === "mode" ? c.modes(n) : say(n)}`).join(", ") : "handles changed";
      }
      delete g.keys;
    } else if (g.graph) {
      const parts = nodeParts(g.graph, g.after, c);
      Object.assign(g, parts.length === 1 ? parts[0] : { note: c.material(g.after) ? `now “${c.material(g.after)}”` : parts.map(p => p.note || p.name).filter((p, i, l) => l.indexOf(p) === i).slice(0, 3).join(", ") });
      delete g.graph; delete g.after;
    }
  }
  return out;
}
// Changes to a material: which nodes and links were added, removed, moved or set.
function nodeParts(changes, graph, c) {
  const title = n => n ? n.label || c.nodes[n.type]?.title || words(n.type) : "Node", parts = [], moved = new Set();
  for (const x of changes) {
    const [, , , , what, i, field, key] = x.p;
    if ("i" in x) {
      const more = x.a.length - x.r.length, list = more > 0 ? x.a : x.r;
      if (what === "links") parts.push({ name: "Material", note: more > 0 ? "connection added" : more < 0 ? "connection removed" : "connection changed" });
      else if (what === "nodes" && i === undefined) parts.push({ name: "Material", note: more === 0 ? "nodes changed" : `${more > 0 ? "added" : "removed"} ${list.map(title).join(", ")}` });
      else parts.push({ name: title(graph?.nodes?.[i]), note: field === "ramp" ? "colors changed" : "changed" });
    } else if (what === "nodes" && (field === "x" || field === "y")) { if (!moved.has(i)) parts.push({ name: title(graph?.nodes?.[i]), note: "moved" }); moved.add(i); }
    else if (what === "nodes" && (field === "values" || field === "options") && key !== undefined) {
      const n = graph?.nodes?.[i], d = c.nodes[n?.type], s = [...(d?.inputs || []), ...(d?.options || [])].find(s => s.key === key), info = { color: s?.type === "color" }, one = v => Array.isArray(v) && v.length === 1 ? v[0] : v;
      const quick = !c.inNodes && (n?.type !== "math" || (n.options.op === "Multiply" && graph.links.some(l => l.from === n.id && l.input === "density"))) && QUICK[`${n?.type}.${key}`];
      parts.push({ name: quick || `${title(n)}, ${(s?.label || words(key)).toLowerCase()}`, from: say(one(x.o), info, c.hex), to: say(one(x.n), info, c.hex), ...(info.color ? { color: [x.o, x.n].map(v => v ? c.hex(v) : "") } : {}) });
    } else if (what === "nodes" && field === "muted") parts.push({ name: title(graph?.nodes?.[i]), note: x.n ? "turned off" : "turned on" });
    else if (what === "nodes") parts.push({ name: title(graph?.nodes?.[i]), note: field === "ramp" ? "colors changed" : "changed" });
    else parts.push({ name: "Material", note: "changed" });
  }
  return parts;
}
