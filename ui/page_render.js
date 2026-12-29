// The Render and Shading pages' panels.
import { home, pref, setPref } from "./prefs.js";
import { S, $, h, api, raw, edit, refresh, toast, complain, dialog, duration, baseName, dirName, on, pick } from "./core.js";
import { Panel, number, select, check, text, path, color, note, buttons, custom, field } from "./controls.js";
import { T } from "./channels.js";
import { liveScene, ensureDraft, isBaked, fractalVolume, View, cameraToView, toggleCamera, fitCamera } from "./viewport.js";
import { bake } from "./page_bake.js";
import { useVolumes } from "./own_volumes.js";
import { jobBoxes } from "./jobs.js";
import { cameraPanel } from "./page_scene.js";
import { materialOf } from "./materials.js";
import { fitNodes, resetMaterial, useMaterial, materialChoices, addMenu, materialVolume } from "./nodes.js";
import { readyToLeave, leave } from "./headless.js";
import { save } from "./files.js";
import { checkRender, keyLoose } from "./checks.js";

const scene = () => S.doc.scene;
const running = (...kinds) => Object.values(S.jobs).find(j => j.state === "running" && kinds.includes(j.kind));

async function chooseFolder() {
  if (scene().output.folder) return true;
  const p = await pick({ mode: "folder", title: "Choose a folder for the images", start: S.path ? dirName(S.path) : home() });
  if (p) edit(null, () => { scene().output.folder = p; });
  return !!p;
}
// Everything there is to ask before a render. Null: not now. again: pictures that are there are replaced.
async function prepared() {
  if (!(await chooseFolder())) return null;
  await ensureDraft();
  const go = await checkRender(Math.floor((T().end - T().start) / Math.max(1, T().step)) + 1);
  if (go === "fit") fitCamera();
  else if (go === "key") keyLoose();
  else if (go !== true) return null;
  const s = liveScene(true), o = s.output;
  // A stopped render goes on; pictures of something else are not taken for this one.
  const e = await api("render", { scene: s, look: true });
  if (!e.there || !(e.same < e.there || e.same === e.frames) || (o.overwrite && e.same < e.there)) return { again: false };
  const many = e.there > 1, same = e.same === e.frames;
  const answer = await dialog(same ? "Already rendered" : "This folder already has pictures", h("p", {}, same
    ? `${many ? `All ${e.there} pictures` : "This picture"} in “${baseName(o.folder)}” ${many ? "were" : "was"} made with exactly these settings.`
    : `“${baseName(o.folder)}” has ${many ? `${e.there} pictures` : "a picture"} from an earlier render, with other settings. Replace ${many ? "them" : "it"}, or keep ${many ? "them" : "it"} and use a new folder?`),
    [["Cancel", undefined], [same ? "Render again" : "Replace", "again"], ["New folder", "new", "primary"]]);
  if (!answer) return null;
  if (answer === "new") { const folder = await api("free-name", { path: o.folder }); edit(null, () => { scene().output.folder = folder.path; }); }
  return { again: answer === "again" };
}
// Bakes and renders right after, without a question in between: they all come before the bake.
export async function bakeThenRender() {
  try {
    const f = fractalVolume();
    if (!f || !f.visible) { toast("No fractal is visible in the scene, so there is nothing to bake."); return void await render(); }
    if (isBaked()) { toast("The fractal is baked already, so only the pictures are made."); return void await render(); }
    const ready = await prepared();
    if (ready) await bake({ then: ready.again ? "render, all asked, again" : "render, all asked" });
  } catch (e) { complain(e); }
}
// Starts the final render or an estimate, after the checks. Offers to bake first if that is missing.
// headless: without the window, which closes for it and opens again afterwards. ready: what was asked before.
export async function render({ estimate, headless, ready } = {}) {
  try {
    const f = fractalVolume();
    if (f && f.visible && !isBaked() && !estimate) {
      const go = pref("unbaked") !== "ask" ? pref("unbaked") : await dialog("The fractal isn't baked yet", h("p", {}, "The scene shows a quick draft. Bake it first at full resolution, then render?"), [["Cancel", undefined], ["Render the draft", "draft"], ["Use volumes I have…", "own"], ["Bake, then render", "bake", "primary"]]);
      if (go === "own") return void (await useVolumes() && await render({ headless }));
      if (!go) return;
      if (go === "bake" && !headless) return void await bakeThenRender();
      if (!(await chooseFolder())) return;
      if (go === "bake") return void (await bake({ then: "render headlessly", headless }));
    }
    if (estimate) await ensureDraft();
    else if (!(ready ||= await prepared())) return;
    if (headless && !(await readyToLeave())) return;
    const s = liveScene(true), o = s.output, again = !!ready?.again;
    if (headless && S.dirty && !(await save())) return;
    const r = await api("render", { scene: s, estimate, headless, terminal: pref("terminal"), project: S.path, again, title: estimate ? "Measuring the render time" : `Rendering to ${baseName(o.folder)}`, info: { folder: o.folder } });
    if (r.headless) return void await leave(r, "Rendering");
    if (!estimate) toast("Rendering started. The live view pauses until it is done.");
  } catch (e) { complain(e); }
}
on("baked", what => { if (/^render/.test(what || "")) render({ headless: what === "render headlessly", ready: /all asked/.test(what) ? { again: /again/.test(what) } : undefined }); });
on("job-end", j => {
  if (j.kind === "estimate" && j.state === "done") {
    const e = j.result.estimate || {};
    dialog("Estimate", h("p", {}, `About ${duration(e.frameSeconds)} per frame, ${duration(e.seconds)} for ${e.count} frame${e.count === 1 ? "" : "s"}${e.unique < e.count ? ` (${e.unique} of them different)` : ""}. It will use about ${e.samples} samples per pixel.`), [["Close", undefined], ["Render now", "go", "primary"]]).then(x => { if (x) render(); });
    api("forget", { id: j.id });
  }
  if (j.kind === "render" && j.state === "done") toast(`Rendering finished in ${duration(j.seconds)}.`, "good");
  if (j.state === "failed" && !["bake", "bake-estimate"].includes(j.kind)) toast(j.result.error || `${j.title} failed.`, "bad");
  if (j.kind === "blender" && j.state === "done") toast(`Made ${baseName(j.info.path)}.`, "good");
});

const SIZES = [["", "Custom"], ["1280x720", "HD 1280 × 720"], ["1920x1080", "Full HD 1920 × 1080"], ["2560x1440", "2560 × 1440"], ["3840x2160", "4K 3840 × 2160"], ["7680x4320", "8K 7680 × 4320"], ["1080x1080", "Square 1080 × 1080"], ["1080x1920", "Upright 1080 × 1920"]];
let customSize = false;
on("loaded", () => { customSize = false; });
// Also shown in Scene Config.
export function sizeRows(defaults) {
  const O = () => scene().output, o = (k, m, x) => field(O, k, m, { names: "output." + k, ...x }), size = () => { const k = `${O().width}x${O().height}`; return !customSize && SIZES.some(x => x[0] === k) ? k : ""; };
  return [
    select({ label: "Size", options: SIZES, get: size, set: v => { customSize = !v; if (!v) refresh(); else edit(null, () => { [O().width, O().height] = v.split("x").map(Number); }); } }),
    o("width", number, { label: "Width", min: 16, hardMax: 32768, slider: false, step: 2, whole: true, unit: "px", when: () => defaults || !size() }), o("height", number, { label: "Height", min: 16, hardMax: 32768, slider: false, step: 2, whole: true, unit: "px", when: () => defaults || !size() }),
    o("percent", number, { label: "Scale", min: 5, max: 200, step: 5, whole: true, unit: "%", adv: true }),
  ];
}
// defaults: for the settings panel, without the parts that need a project.
export function renderPanels(defaults) {
  const R = () => scene().render, O = () => scene().output, B = () => scene().bloom, r = (k, m, o) => field(R, k, m, { names: "render." + k, ...o }), o = (k, m, x) => field(O, k, m, { names: "output." + k, ...x }), b = (k, m, x) => field(B, k, m, { names: "bloom." + k, ...x }), dark = () => !B().enabled;
  return [
    new Panel("Render", [
      !defaults && buttons([{ label: "Render", how: "primary", text: () => T().end > T().start ? `Render ${Math.floor((T().end - T().start) / Math.max(1, T().step)) + 1} frames` : "Render the image", off: () => !!running("render", "estimate"), do: () => render() }, { label: "Bake, then render", off: () => !!running("render", "estimate", "bake"), do: () => bakeThenRender() }, { label: "Render headlessly", off: () => !!running("render", "estimate"), do: () => render({ headless: true }) }, { label: "Estimate the time", off: () => !!running("render", "estimate"), do: () => render({ estimate: true }) }]),
      !defaults && note("You're looking from your own view. The picture is taken from the camera.", { when: () => !View.camera }),
      !defaults && buttons([{ label: "Take it from here", when: () => !View.camera, do: cameraToView }, { label: "Show the camera's view", when: () => !View.camera, do: toggleCamera }, { label: "Fit the shape in", when: () => View.camera, do: fitCamera }]),
      !defaults && o("folder", path, { label: "Save images in", mode: "folder", placeholder: "Chosen when you render", start: () => S.path ? dirName(S.path) : home() }),
      !defaults && custom(jobBoxes.render),
      ...sizeRows(defaults),
      o("format", select, { label: "Format", options: [["png8", "PNG 8-bit"], ["png16", "PNG 16-bit"], ["exr16", "OpenEXR 16-bit float"], ["exr32", "OpenEXR 32-bit float"], ["tiff16", "TIFF 16-bit"], ["jpeg", "JPEG"]] }),
      o("transparent", check, { label: "Transparent background" }),
      o("transparentGlow", check, { label: "Keep light on a transparent background", adv: true, off: () => !O().transparent }), o("alphaMode", select, { label: "Transparency stored as", options: [["straight", "Straight"], ["premultiplied", "Premultiplied"]], adv: true, off: () => !O().transparent }),
      o("baseName", text, { label: "File name", adv: true }),
      field(T, "step", number, { names: "timeline.step", label: "Every Nth frame", none: 1, some: 2, min: 1, slider: false, step: 1, whole: true, adv: true }),
      o("saveRawEXR", check, { label: "Also save the image before denoising (EXR)", adv: true }), o("overwrite", check, { label: "Replace existing images", adv: true }), o("reuseIdentical", check, { label: "Copy frames that would look the same", adv: true }),
      o("checkpointSeconds", number, { label: "Save progress every", none: 0, some: 60, min: 0, slider: false, step: 10, whole: true, unit: "s", adv: true }),
    ]),
    !defaults && cameraPanel({ open: false }),
    new Panel("Quality", [
      r("samples", number, { label: "Most samples", min: 16, max: 2048, step: 16, whole: true, hardMin: 1 }),
      r("noiseThreshold", number, { label: "Stop when noise is below", min: 0.001, max: 0.1, step: 0.001, isOn: () => R().adaptive, flip: v => edit(null, () => { R().adaptive = v; }) }),
      r("denoise", select, { label: "Remove noise", none: "off", some: "full", options: [["off", "Off"], ["color", "From the image alone"], ["albedo", "With surface color"], ["full", "With color and direction (best)"]] }),
      note(() => S.hello.denoiser ? "" : "Open Image Denoise wasn't found, so noise can't be removed. The README explains how to add it.", { when: () => !S.hello.denoiser && R().denoise !== "off" }),
      r("mode", select, { label: "Method", options: [["unbiased", "Exact (unbiased)"], ["biased", "Ray marching (faster, approximate)"]], adv: true }),
      r("minSamples", number, { label: "Fewest samples", min: 1, max: 256, step: 1, whole: true, adv: true, off: () => !R().adaptive }),
      r("maxBounces", number, { label: "Light bounces", min: 0, max: 128, step: 1, whole: true }), r("rouletteStart", number, { label: "Drop faint light after", min: 0, max: 32, step: 1, whole: true, unit: "bounces", adv: true }),
      r("clampIndirect", number, { label: "Limit bright spots", none: 0, some: 10, min: 0, max: 50, step: 0.5, adv: true }), r("clampDirect", number, { label: "Limit direct light", none: 0, some: 10, min: 0, max: 50, step: 0.5, adv: true }),
      r("stepRate", number, { label: "Step size", min: 0.1, max: 4, adv: true, when: () => R().mode === "biased" }), r("shadowStepRate", number, { label: "Shadow step size", min: 0.1, max: 8, adv: true, when: () => R().mode === "biased" }), r("maxSteps", number, { label: "Most steps", min: 16, max: 4096, step: 16, whole: true, adv: true, when: () => R().mode === "biased" }),
      r("simplifyAfter", number, { label: "Soften scattering after", none: 0, some: 8, min: 0, max: 32, step: 1, whole: true, unit: "bounces", adv: true }), r("simplifyAmount", number, { label: "Amount of softening", min: 0, max: 1, adv: true, off: () => !(R().simplifyAfter > 0) }),
      r("emissionResolution", number, { label: "Detail of the volume's light", min: 5, max: 100, step: 5, unit: "%", adv: true }), r("filterWidth", number, { label: "Pixel filter", min: 0.5, max: 4, unit: "px", adv: true }),
      r("prefilter", select, { label: "Clean color and direction first", options: [["none", "No"], ["fast", "Fast"], ["accurate", "Accurate"]], adv: true, off: () => R().denoise === "off" }), r("denoiseQuality", select, { label: "Denoiser quality", options: [["fast", "Fast"], ["balanced", "Balanced"], ["high", "High"]], adv: true, off: () => R().denoise === "off" }),
      r("seed", number, { label: "Noise pattern", min: 0, slider: false, step: 1, whole: true, adv: true }), r("animateSeed", check, { label: "New noise pattern in every frame", adv: true }),
    ]),
    new Panel("Look", [
      o("view", select, { label: "Color look", options: [["agx", "AgX (soft highlights)"], ["filmic", "Filmic (ACES style)"], ["standard", "Standard"], ["raw", "Raw"]] }),
      o("exposure", number, { label: "Exposure", min: -5, max: 5, hardMin: -20 }), o("contrast", number, { label: "Contrast", min: 0.5, max: 2 }), o("saturation", number, { label: "Saturation", min: 0, max: 2 }), o("gamma", number, { label: "Middle tones (gamma)", min: 0.3, max: 3, adv: true }),
      b("enabled", check, { label: "Shine around bright parts (bloom)" }), b("intensity", number, { label: "Shine strength", min: 0, max: 1, off: dark }), b("size", number, { label: "Shine size", min: 0, max: 1, off: dark }),
      b("threshold", number, { label: "Shine starts at", min: 0, max: 5, adv: true, off: dark }), b("knee", number, { label: "Shine starts softly", min: 0, max: 1, adv: true, off: dark }), b("tint", color, { label: "Shine tint", adv: true, off: dark }),
    ]),
    new Panel("Live view", [
      select({ label: "Sharpness", options: [["half", "Half (fastest)"], ["standard", "Standard"], ["full", "Full"]], get: () => pref("quality"), set: v => { setPref("quality", v); refresh(); } }),
      r("viewportSamples", number, { label: "Samples", min: 1, max: 1024, step: 1, whole: true }), r("viewportDenoise", check, { label: "Remove noise in the live view" }),
      select({ label: "Calculate on", options: () => [["auto", "Automatic"], ...S.hello.devices.map(d => [d.id, d.name])], get: () => pref("device"), set: v => { setPref("device", v); refresh(); } }),
      number({ label: "Processor threads", none: 0, some: 4, names: "app.threads", min: 0, slider: false, step: 1, whole: true, adv: true, get: () => pref("threads"), set: v => setPref("threads", v) }),
    ].slice(defaults ? 1 : 0, defaults ? 3 : undefined), { open: false }),
  ].filter(Boolean);
}
// The side panel of the Shading page.
export function shadingPanels() {
  const v = () => materialVolume();
  return [
    new Panel("Material", [
      select({ label: "Of volume", options: () => scene().volumes.map(x => [x.id, x.name]), when: () => scene().volumes.length > 0, get: () => v()?.id || "", set: id => { S.selection = id; refresh(true); requestAnimationFrame(() => requestAnimationFrame(fitNodes)); } }),
      select({ label: "Ready-made", options: () => [["", "Choose one…"], ...materialChoices()], when: () => !!v(), get: () => { const id = materialOf(v()?.graph); return materialChoices().some(m => m[0] === id) ? id : ""; }, set: id => id && useMaterial(id) }),
      buttons([{ label: "+ Add node", do: () => { const r = $("nodes").getBoundingClientRect(); addMenu(r.left + r.width / 2 - 100, r.top + 40, true); } }, { label: "Show all", do: fitNodes }, { label: "Start over", do: resetMaterial }]),
      note("Drag from one square to another to connect them. Right-click adds a node, Delete removes it, M turns it off."),
    ]),
    new Panel("Quick settings", quick(), { help: "The most used values of this material." }),
    renderPanels()[2],
  ];
}
// Values of the nodes everyone needs, without looking for them in the graph.
function quick() {
  const g = () => materialVolume()?.graph, p = () => g()?.nodes.find(n => n.type === "principled"), m = () => { const l = g()?.links.find(l => l.to === p()?.id && l.input === "density"), n = l && g().nodes.find(n => n.id === l.from); return n?.type === "math" && n.options.op === "Multiply" ? n : null; };
  const linked = k => () => !!p() && !g().links.some(l => l.to === p().id && l.input === k), val = (n, k, d = 0) => ({ get: () => (n()?.values[k] || [d])[0], set: x => edit("q" + k, () => { n().values[k] = [x]; }) }), col = k => ({ get: () => p()?.values[k] || [1, 1, 1], set: x => edit("q" + k, () => { p().values[k] = x; }) });
  return [
    number({ label: "Density", min: 0, max: 200, step: 0.5, when: () => !!m(), ...val(m, "b", 1) }), color({ label: "Color", when: linked("color"), ...col("color") }),
    number({ label: "Direction of scattering", min: -0.95, max: 0.95, hardMax: 0.95, when: linked("anisotropy"), ...val(p, "anisotropy") }),
    number({ label: "Own light", min: 0, max: 20, step: 0.1, when: linked("strength"), ...val(p, "strength") }), color({ label: "Own light color", when: linked("emission"), ...col("emission") }), color({ label: "Color of thick parts", adv: true, when: linked("absorption"), ...col("absorption") }),
    note("This material has no Principled Volume node.", { when: () => !p() }),
  ];
}
