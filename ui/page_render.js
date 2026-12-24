// The Render and Shading pages' panels, and the list of running jobs.
import { home, pref, setPref } from "./prefs.js";
import { S, $, h, api, raw, edit, refresh, toast, complain, dialog, num, bytes, duration, baseName, dirName, on, pick } from "./core.js";
import { Panel, number, select, check, text, path, color, note, buttons, custom, field } from "./controls.js";
import { T } from "./channels.js";
import { liveScene, ensureDraft, isBaked, fractalVolume, View, frameSelected } from "./viewport.js";
import { bake } from "./page_fractal.js";
import { fitNodes, resetMaterial, addMenu, materialVolume } from "./nodes.js";

const scene = () => S.doc.scene;
const running = (...kinds) => Object.values(S.jobs).find(j => j.state === "running" && kinds.includes(j.kind));

export async function render({ estimate } = {}) {
  try {
    if (!estimate && !scene().output.folder) {
      const p = await pick({ mode: "folder", title: "Choose a folder for the images", start: S.path ? dirName(S.path) : home() });
      if (!p) return;
      edit(null, () => { scene().output.folder = p; });
    }
    const f = fractalVolume();
    if (f && f.visible && !isBaked() && !estimate) {
      const go = pref("unbaked") !== "ask" ? pref("unbaked") : await dialog("The fractal isn't baked yet", h("p", {}, "The scene shows a quick draft. Bake it first at full resolution, then render?"), [["Cancel", undefined], ["Render the draft", "draft"], ["Bake, then render", "bake", "primary"]]);
      if (!go) return;
      if (go === "bake") return void (await bake({ then: "render" }));
    }
    await ensureDraft();
    const s = liveScene(), o = s.output;
    await api("render", { scene: s, estimate, title: estimate ? "Measuring the render time" : `Rendering to ${baseName(o.folder)}`, info: { folder: o.folder } });
    if (!estimate) toast("Rendering started. The live view pauses until it is done.");
  } catch (e) { complain(e); }
}
on("baked", what => { if (what === "render") render(); });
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
// defaults: for the settings panel, without the parts that need a project.
export function renderPanels(defaults) {
  const R = () => scene().render, O = () => scene().output, B = () => scene().bloom, r = (k, m, o) => field(R, k, m, o), o = (k, m, x) => field(O, k, m, x), b = (k, m, x) => field(B, k, m, x), glow = () => B().enabled;
  return [
    new Panel("Render", [
      !defaults && buttons([{ label: "Render", how: "primary", text: () => T().end > T().start ? `Render ${Math.floor((T().end - T().start) / Math.max(1, T().step)) + 1} frames` : "Render the image", off: () => !!running("render", "estimate"), do: () => render() }, { label: "Estimate the time", off: () => !!running("render", "estimate"), do: () => render({ estimate: true }) }]),
      !defaults && o("folder", path, { label: "Save images in", mode: "folder", placeholder: "Chosen when you render", start: () => S.path ? dirName(S.path) : home() }),
      select({ label: "Size", options: SIZES, get: () => { const k = `${O().width}x${O().height}`; return SIZES.some(x => x[0] === k) ? k : ""; }, set: v => { if (v) edit(null, () => { [O().width, O().height] = v.split("x").map(Number); }); } }),
      o("width", number, { label: "Width", min: 16, hardMax: 32768, slider: false, step: 2, whole: true, unit: "px" }), o("height", number, { label: "Height", min: 16, hardMax: 32768, slider: false, step: 2, whole: true, unit: "px" }),
      o("percent", number, { label: "Scale", min: 5, max: 200, step: 5, whole: true, unit: "%", adv: true }),
      o("format", select, { label: "Format", options: [["png8", "PNG 8-bit"], ["png16", "PNG 16-bit"], ["exrHalf", "OpenEXR 16-bit float"], ["exrFull", "OpenEXR 32-bit float"], ["tiff16", "TIFF 16-bit"], ["jpeg", "JPEG"]] }),
      o("transparent", check, { label: "Transparent background" }),
      o("transparentGlow", check, { label: "Glow adds to transparency", adv: true, when: () => O().transparent }), o("alphaMode", select, { label: "Alpha", options: [["straight", "Straight"], ["premultiplied", "Premultiplied"]], adv: true, when: () => O().transparent }),
      o("baseName", text, { label: "File name", adv: true }),
      field(T, "step", number, { label: "Every Nth frame", min: 1, slider: false, step: 1, whole: true, adv: true }),
      o("saveRawEXR", check, { label: "Also save the image before denoising (EXR)", adv: true }), o("overwrite", check, { label: "Replace existing images", adv: true }), o("reuseIdentical", check, { label: "Copy frames that would look the same", adv: true }),
      o("checkpointSeconds", number, { label: "Save progress every", min: 0, slider: false, step: 10, whole: true, unit: "s", adv: true, hint: "So that a stopped render can carry on. 0 turns it off." }),
    ]),
    new Panel("Quality", [
      r("samples", number, { label: "Most samples", min: 16, max: 2048, step: 16, whole: true, hardMin: 1, hint: "More samples give less noise and take longer." }),
      r("noiseThreshold", number, { label: "Stop when noise is below", min: 0.001, max: 0.1, step: 0.001, when: () => R().adaptive }),
      r("denoise", select, { label: "Remove noise", options: [["off", "Off"], ["color", "From the image alone"], ["albedo", "With surface color"], ["full", "With color and direction (best)"]] }),
      note(() => S.hello.denoiser ? "" : "Open Image Denoise wasn't found, so noise can't be removed. The README explains how to add it.", { when: () => !S.hello.denoiser && R().denoise !== "off" }),
      r("mode", select, { label: "Method", options: [["unbiased", "Exact (unbiased)"], ["biased", "Ray marching (faster, approximate)"]], adv: true }),
      r("adaptive", check, { label: "Spend samples where they are needed", adv: true }), r("minSamples", number, { label: "Fewest samples", min: 1, max: 256, step: 1, whole: true, adv: true, when: () => R().adaptive }),
      r("maxBounces", number, { label: "Light bounces", min: 0, max: 128, step: 1, whole: true, hint: "How often light can scatter. Thick clouds need more." }), r("rouletteStart", number, { label: "Drop faint light after", min: 0, max: 32, step: 1, whole: true, unit: "bounces", adv: true }),
      r("clampIndirect", number, { label: "Limit bright spots", min: 0, max: 50, step: 0.5, adv: true, hint: "0 is off." }), r("clampDirect", number, { label: "Limit direct light", min: 0, max: 50, step: 0.5, adv: true, hint: "0 is off." }),
      r("stepRate", number, { label: "Step size", min: 0.1, max: 4, adv: true, when: () => R().mode === "biased" }), r("shadowStepRate", number, { label: "Shadow step size", min: 0.1, max: 8, adv: true, when: () => R().mode === "biased" }), r("maxSteps", number, { label: "Most steps", min: 16, max: 4096, step: 16, whole: true, adv: true, when: () => R().mode === "biased" }),
      r("simplifyAfter", number, { label: "Soften scattering after", min: 0, max: 32, step: 1, whole: true, unit: "bounces", adv: true, hint: "0 is off. Speeds up thick volumes." }), r("simplifyAmount", number, { label: "Softening", min: 0, max: 1, adv: true, when: () => R().simplifyAfter > 0 }),
      r("emissionResolution", number, { label: "Emission detail", min: 5, max: 100, step: 5, unit: "%", adv: true }), r("filterWidth", number, { label: "Pixel filter", min: 0.5, max: 4, unit: "px", adv: true }),
      r("prefilter", select, { label: "Clean the guides", options: [["none", "No"], ["fast", "Fast"], ["accurate", "Accurate"]], adv: true, when: () => R().denoise !== "off" }), r("denoiseQuality", select, { label: "Denoiser quality", options: [["fast", "Fast"], ["balanced", "Balanced"], ["high", "High"]], adv: true, when: () => R().denoise !== "off" }),
      r("seed", number, { label: "Noise pattern", min: 0, slider: false, step: 1, whole: true, adv: true }), r("animateSeed", check, { label: "New noise pattern in every frame", adv: true }),
    ]),
    new Panel("Look", [
      o("view", select, { label: "Color look", options: [["agx", "AgX (soft highlights)"], ["filmic", "Filmic (ACES style)"], ["standard", "Standard"], ["raw", "Raw"]] }),
      o("exposure", number, { label: "Exposure", min: -5, max: 5, hardMin: -20 }), o("contrast", number, { label: "Contrast", min: 0.5, max: 2 }), o("saturation", number, { label: "Saturation", min: 0, max: 2 }), o("gamma", number, { label: "Gamma", min: 0.3, max: 3, adv: true }),
      b("enabled", check, { label: "Glow around bright parts" }), b("intensity", number, { label: "Glow strength", min: 0, max: 1, when: glow }), b("size", number, { label: "Glow size", min: 0, max: 1, when: glow }),
      b("threshold", number, { label: "Glow starts at", min: 0, max: 5, adv: true, when: glow }), b("knee", number, { label: "Soft start", min: 0, max: 1, adv: true, when: glow }), b("tint", color, { label: "Glow tint", adv: true, when: glow }),
    ]),
    new Panel("Live view", [
      select({ label: "Sharpness", options: [["half", "Half (fastest)"], ["standard", "Standard"], ["full", "Full"]], get: () => pref("quality"), set: v => { setPref("quality", v); refresh(); } }),
      r("viewportSamples", number, { label: "Samples", min: 1, max: 1024, step: 1, whole: true }), r("viewportDenoise", check, { label: "Remove noise in the live view" }),
      select({ label: "Runs on", options: () => [["auto", "Automatic"], ...S.hello.devices.map(d => [d.id, d.name])], get: () => pref("device"), set: v => { setPref("device", v); refresh(); }, hint: "Also used for final renders." }),
      number({ label: "Processor threads", min: 0, slider: false, step: 1, whole: true, adv: true, get: () => pref("threads"), set: v => setPref("threads", v), hint: "0 uses all of them." }),
    ].slice(defaults ? 1 : 0, defaults ? 3 : undefined), { open: false }),
  ];
}
export function shadingPanels() {
  const v = () => materialVolume();
  return [
    new Panel("Material", [
      select({ label: "Of volume", options: () => scene().volumes.map(x => [x.id, x.name]), when: () => scene().volumes.length > 0, get: () => v()?.id || "", set: id => { S.selection = id; refresh(true); requestAnimationFrame(() => requestAnimationFrame(fitNodes)); } }),
      buttons([{ label: "+ Add node", do: () => { const r = $("nodes").getBoundingClientRect(); addMenu(r.left + r.width / 2 - 100, r.top + 40); } }, { label: "Show all", do: fitNodes }, { label: "Start over", do: resetMaterial }]),
      note("Drag from a dot to another to connect them. Right-click adds a node, Delete removes it, M turns it off."),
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
    number({ label: "Direction of scattering", min: -0.95, max: 0.95, hardMax: 0.95, when: linked("anisotropy"), hint: "Above 0 light goes on ahead, below 0 back.", ...val(p, "anisotropy") }),
    number({ label: "Glow strength", min: 0, max: 20, step: 0.1, when: linked("strength"), ...val(p, "strength") }), color({ label: "Glow color", when: linked("emission"), ...col("emission") }), color({ label: "Absorbed color", adv: true, when: linked("absorption"), ...col("absorption") }),
    note("This material has no Principled Volume node.", { when: () => !p() }),
  ];
}

// ---------- jobs ----------
const cards = new Map();
const PHASES = { scan: "Finding the surface", evaluate: "Calculating" };
export function drawJobs() {
  const box = $("jobs"), list = Object.values(S.jobs).filter(j => !(["estimate", "bake-estimate"].includes(j.kind) && j.state !== "running")).sort((a, b) => b.id - a.id);
  // A job that was started again takes the place of its older card.
  const target = j => j.kind + "|" + (j.info?.path || j.info?.folder || j.id);
  for (const j of [...list]) if (j.state !== "running" && list.some(o => o.id > j.id && target(o) === target(j))) { list.splice(list.indexOf(j), 1); api("forget", { id: j.id }).catch(() => {}); }
  for (const [id, c] of cards) if (!list.some(j => j.id === id)) { c.el.remove(); cards.delete(id); }
  for (const j of list) {
    let c = cards.get(j.id);
    if (!c) {
      c = { bar: h("i"), text: h("p", { class: "note" }), title: h("b"), log: h("pre", { class: "log" }), img: h("img", { alt: "Current state of the image", class: "hidden" }), shown: 0 };
      c.stop = h("button", { type: "button", onclick: () => api("stop", { id: j.id }).catch(complain) }, "Stop"); c.close = h("button", { type: "button", "aria-label": "Remove from the list", onclick: () => api("forget", { id: j.id }) }, "✕");
      c.show = h("button", { type: "button", onclick: () => { const x = S.jobs[j.id]; api("reveal", { path: x.result.last?.file || x.result.done?.path || x.info.path || x.info.folder }); } }, "Show files");
      c.el = h("div", { class: "job" }, h("div", { class: "jobhead" }, c.title, c.show, c.stop, c.close), h("div", { class: "bar" }, c.bar), c.text, c.img, h("details", {}, h("summary", {}, "Details"), c.log));
      box.prepend(c.el);
      cards.set(j.id, c);
    }
    const p = j.progress || {}, on = j.state === "running", n = p.count || j.result.start?.frames || 1, i = p.index || 1, f = p.fraction ?? 0;
    c.title.textContent = j.title; c.el.className = "job " + j.state;
    c.bar.style.width = (on ? 100 * clamp01(((i - 1) + f) / n) : j.state === "done" ? 100 : 0) + "%";
    const left = p.totalEta || p.eta;
    c.text.textContent = on ? [j.stopping ? "Stopping…" : PHASES[p.phase] || p.phase || "Starting", n > 1 ? `frame ${p.frame} (${i} of ${n})` : "", p.samples ? `${p.samples} of ${p.targetSamples} samples` : p.fraction !== undefined ? Math.round(f * 100) + "%" : "", left > 0 ? `about ${duration(left)} left` : "", p.ram ? bytes(p.ram) + " in use" : ""].filter(Boolean).join(" · ")
      : j.state === "done" ? `Done in ${duration(j.seconds)}` : j.state === "stopped" ? "Stopped. Start it again to carry on with the remaining frames." : j.result.error || "Failed.";
    c.stop.classList.toggle("hidden", !on); c.close.classList.toggle("hidden", on);
    c.show.classList.toggle("hidden", !(j.result.last?.file || j.result.done?.path || (j.state === "done" && j.info.path)));
    c.log.textContent = j.log.join("\n");
    if (j.result.previews && j.result.previews !== c.shown) { c.shown = j.result.previews; showPreview(j.id, c.img); }
  }
  $("job_panel").classList.toggle("hidden", !list.length);
  const now = list.find(j => j.state === "running"), chip = $("job_chip");
  chip.classList.toggle("hidden", !now);
  if (now) { const p = now.progress || {}, n = p.count || 1; chip.textContent = `${now.title}  ${Math.round(100 * clamp01((((p.index || 1) - 1) + (p.fraction || 0)) / n))}%`; }
}
const clamp01 = x => Math.min(1, Math.max(0, x || 0));
async function showPreview(id, img) {
  const r = await raw("preview?job=" + id);
  if (r.status !== 200) return;
  const old = img.src;
  img.src = URL.createObjectURL(await r.blob());
  img.classList.remove("hidden");
  if (old) URL.revokeObjectURL(old);
}
on("jobs", drawJobs);
export { View, frameSelected, num, custom };
