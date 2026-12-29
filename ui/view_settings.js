// The bar of live-view settings at the top of the picture: how sharp, how many samples, noise removal,
// the draft and where it is calculated. The same values as under Render > Live view and Edit > Settings,
// put where they are needed while looking at the scene. Final renders and bakes keep their own.
import { S, $, on, emit, edit, refresh, tip } from "./core.js";
import { pref, setPref } from "./prefs.js";
import { hidden } from "./layout.js";
import { isBaked } from "./viewport.js";

const R = () => S.doc.scene.render;

export function initViewSettings() {
  $("vo_res").onchange = e => setPref("quality", e.target.value);
  $("vo_sketch").onchange = e => setPref("sketch", e.target.value);
  $("vo_draft").onchange = e => { setPref("draft", +e.target.value); refresh(); };
  $("vo_device").onchange = e => { setPref("device", e.target.value); refresh(); };
  // Typing goes into the scene at once, but only a whole number from 1 on.
  $("vo_samples").oninput = e => { const n = Math.round(+e.target.value); if (e.target.value !== "" && n >= 1) edit("vo_samples", () => { R().viewportSamples = Math.min(n, 1000000); }); };
  $("vo_samples").onchange = () => refresh();
  $("vo_samples").onwheel = e => { if (document.activeElement !== e.target) return; e.preventDefault(); edit("vo_samples", () => { R().viewportSamples = Math.max(1, (R().viewportSamples || 1) + (e.deltaY < 0 ? 1 : -1) * (e.shiftKey ? 16 : 1)); }); };
  $("vo_denoise").onchange = e => edit(null, () => { R().viewportDenoise = e.target.checked; });
  $("vo_more").onclick = () => { emit("page", "render"); emit("open-panel", "Live view"); };
  tip($("vo_res_l"), "Pixels of the live view: half is fastest, full uses every pixel of the screen. Final renders use their own size.");
  tip($("vo_samples_l"), "How many samples the live view adds up before it stops. More is smoother and takes longer.");
  tip($("vo_draft_l"), "Resolution of the quick volume shown until the fractal is baked. Higher is sharper and slower.");
  tip($("vo_device_l"), "Whether the live view runs on the graphics card or the processor.");
  tip($("vo_sketch_l"), "Pixels of the sketch. Fast stays smooth on slow graphics.");
  tip($("vo_more"), "Every setting of the live view, on the Render page.");
}

// sketch: the Fractal page shows the sketch, which has only its own sharpness.
export function drawViewSettings(sketch) {
  const bar = $("viewopts"), off = hidden("hideViewOpts");
  bar.classList.toggle("hidden", off);
  if (off || !S.doc) return;
  const draft = !sketch && fractalShowsDraft();
  $("vo_sketch_l").classList.toggle("hidden", !sketch);
  for (const id of ["vo_res_l", "vo_samples_l", "vo_denoise_l", "vo_device_l"]) $(id).classList.toggle("hidden", sketch);
  $("vo_draft_l").classList.toggle("hidden", !draft);
  const set = (id, v) => { const el = $(id); if (document.activeElement !== el && String(el.value) !== String(v)) el.value = v; };
  set("vo_res", pref("quality")); set("vo_sketch", pref("sketch")); set("vo_draft", pref("draft")); set("vo_samples", R().viewportSamples ?? 32);
  const devices = [["auto", "Automatic"], ...(S.hello.devices || []).map(d => [d.id, d.name])], sel = $("vo_device");
  if (sel.dataset.list !== JSON.stringify(devices)) { sel.replaceChildren(...devices.map(([v, t]) => Object.assign(document.createElement("option"), { value: v, textContent: t }))); sel.dataset.list = JSON.stringify(devices); }
  set("vo_device", devices.some(d => d[0] === pref("device")) ? pref("device") : "auto");
  // Noise removal in the view needs the denoiser, and noise removal switched on for the render.
  const can = !!S.hello.denoiser && (R().denoise || "off") !== "off", box = $("vo_denoise");
  box.checked = !!R().viewportDenoise && can; box.disabled = !can;
  tip($("vo_denoise_l"), !S.hello.denoiser ? "Open Image Denoise wasn't found, so noise can't be removed. The README explains how to add it."
    : can ? "Removes the noise of the live view once its samples are done." : "Switch on Remove noise under Render > Quality first; the live view uses the same kind.");
}
// The fractal is visible and not baked, so the view shows its draft.
const fractalShowsDraft = () => !!S.doc.scene.volumes.find(v => v.id === "fractal")?.visible && !isBaked();
on("prefs", k => { if (!k || ["quality", "sketch", "draft", "device"].includes(k)) refresh(); });
