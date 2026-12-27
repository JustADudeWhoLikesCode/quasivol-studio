// Bakes, renders and other work in progress: a card for each, on the page it belongs to.
import { S, plain, $, h, tip, api, raw, complain, toast, baseName, bytes, duration, on } from "./core.js";
import { showPictures, makeVideo, canVideo, videoHint } from "./viewer.js";
import { isBaked } from "./viewport.js";
import { costBar } from "./costs.js";

const cards = new Map();
// Bakes show on the Bake page and renders on the Render page. Anything else, such as saving, shows everywhere.
export const jobBoxes = { bake: h("div", { class: "jobbox" }), render: h("div", { class: "jobbox" }), export: h("div", { class: "jobbox" }) };
const boxOf = kind => jobBoxes[kind.startsWith("export") ? "export" : pageOf[kind]];
const pageOf = { bake: "bake", "bake-estimate": "bake", render: "render", estimate: "render", video: "render", export: "bake", "export-estimate": "bake" };
const titleOf = j => { const t = j.title.replace(/_?#+(?=\.\w+$)/, ""); return j.state === "done" ? t.replace(/^(Baking|Rendering to|Making|Exporting) /, "") : t; };
const PHASES = { scan: "Finding the surface", evaluate: "Calculating" };
// The cards of what is running or done: bakes, renders and exports.
export function drawJobs() {
  const list = Object.values(S.jobs).filter(j => !(["estimate", "bake-estimate", "export-estimate"].includes(j.kind) && j.state !== "running")).sort((a, b) => b.id - a.id);
  // A job that was started again takes the place of its older card.
  const target = j => j.kind + "|" + (j.info?.path || j.info?.folder || j.id);
  for (const j of [...list]) if (j.state !== "running" && list.some(o => o.id > j.id && target(o) === target(j))) { list.splice(list.indexOf(j), 1); api("forget", { id: j.id }).catch(() => {}); }
  for (const [id, c] of cards) if (!list.some(j => j.id === id)) { c.el.remove(); cards.delete(id); }
  for (const j of list) {
    let c = cards.get(j.id);
    if (!c) {
      c = { bar: h("i"), text: h("p", { class: "note" }), title: h("b"), log: h("pre", { class: "log" }), img: h("img", { alt: "Current state of the image", class: "hidden" }), shown: 0 };
      c.stop = h("button", { type: "button", title: "app:run.stop", onclick: () => api("stop", { id: j.id }).catch(complain) }, "Stop"); c.close = h("button", { type: "button", "aria-label": "Remove from the list", title: "Remove this from the list. The files stay.", onclick: () => api("forget", { id: j.id }) }, "✕");
      c.view = h("button", { type: "button", title: "Plays the finished frames, large. While the render runs, new frames join in at the end of each round.", onclick: () => showPictures(j.id) }, "View");
      c.video = h("button", { type: "button", title: videoHint(), onclick: () => makeVideo(S.jobs[j.id]).catch(complain) }, "Make a video…");
      c.img.onclick = () => showPictures(j.id); tip(c.img, "Click to see the finished picture large");
      c.show = h("button", { type: "button", title: "Shows the finished files in their folder.", onclick: () => { const x = S.jobs[j.id]; api("reveal", { path: x.result.packed?.path || x.result.last?.file || x.result.done?.path || x.info.path || x.info.folder }); } }, "Show files");
      c.el = h("div", { class: "job" }, h("div", { class: "jobhead" }, c.title, c.view, c.show, c.stop, c.close), h("div", { class: "bar" }, c.bar), c.text, c.img, c.video, h("details", {}, h("summary", {}, "Details"), c.log));
      (boxOf(j.kind) || $("jobs")).prepend(c.el);
      cards.set(j.id, c);
    }
    const p = j.progress || {}, on = j.state === "running", n = p.count || j.result.start?.frames || 1, i = p.index || 1, f = p.fraction ?? 0;
    c.title.textContent = titleOf(j); c.el.className = "job " + j.state;
    c.bar.style.width = (on ? 100 * clamp01(((i - 1) + f) / n) : j.state === "done" ? 100 : 0) + "%";
    const left = p.totalEta || p.eta, costs = j.kind === "bake" && on && (j.result.estimate?.costs || j.result.costs);
    if (costs && !c.costs) { c.costs = costBar(costs, () => c.now); c.text.after(c.costs.el); }
    if (c.costs) { c.now = p.index ? p.index - 1 : 0; c.costs.el.classList.toggle("hidden", !on); if (on) c.costs.draw(); }
    c.text.textContent = on ? [j.stopping ? "Stopping…" : PHASES[p.phase] || p.phase || "Starting", n > 1 && p.frame !== undefined ? `frame ${p.frame} (${i} of ${n})` : "", p.samples ? `${p.samples} of ${p.targetSamples} samples` : p.fraction !== undefined ? Math.round(f * 100) + "%" : "", left > 0 ? `about ${duration(left)} left` : "", p.ram ? bytes(p.ram) + " in use" : ""].filter(Boolean).join(" · ") + (n > 1 && j.kind === "bake" && j.result.last ? `\nLast frame: ${bytes(j.result.last.bytes)}` : "")
      : j.state === "done" ? [`Done in ${duration(j.seconds)}`, j.kind === "render" && j.result.frames > 1 ? `${j.result.frames} pictures` : "", j.kind === "export" ? Math.round(j.result.done?.triangles || 0).toLocaleString("en") + " triangles" : "", ["bake", "export"].includes(j.kind) && j.result.done?.bytes ? bytes(j.result.done.bytes) + (j.result.packed ? `, ${bytes(j.result.packed.bytes)} packed` : j.result.done.frames > 1 ? ` in ${j.result.done.frames} files` : "") : ""].filter(Boolean).join(" · ") : j.info.pack && j.state === "stopped" ? (j.result.packed ? `Stopped. ${j.result.packed.frames} finished ${j.result.packed.frames === 1 ? "frame is" : "frames are"} kept in ${baseName(j.result.packed.path)}.` : "Stopped before the first frame was done.") : j.state === "stopped" ? "Stopped. Start it again to carry on with the remaining frames." : plain(j.result.error || "Failed.");
    c.stop.classList.toggle("hidden", !on); c.close.classList.toggle("hidden", on);
    c.show.classList.toggle("hidden", !(j.result.last?.file || j.result.done?.path || (j.state === "done" && j.info.path)));
    c.view.textContent = on ? "Live Render View" : "View"; c.view.classList.toggle("primary", on);
    c.view.classList.toggle("hidden", j.kind !== "render" || !(on || j.result.last?.file)); c.img.classList.toggle("large", !c.view.classList.contains("hidden"));
    c.video.classList.toggle("hidden", !(j.kind === "render" && j.state === "done" && j.result.frames > 1)); c.video.disabled = !canVideo(j);
    c.log.textContent = j.log.join("\n");
    if (j.result.previews && j.result.previews !== c.shown) { c.shown = j.result.previews; showPreview(j.id, c.img); }
  }
  $("job_panel").classList.toggle("hidden", !list.some(j => !pageOf[j.kind]));
  const now = list.find(j => j.state === "running"), chip = $("job_chip");
  chip.classList.toggle("hidden", !now);
  chip.dataset.page = (now && pageOf[now.kind]) || "";
  if (now) chip.textContent = `${titleOf(now)}  ${percent(now)}`;
  drawSteps();
}
const percent = j => { const p = j.progress || {}; return Math.round(100 * clamp01((((p.index || 1) - 1) + (p.fraction || 0)) / (p.count || 1))) + "%"; };
// The page tabs also tell how far each step is: a check once baked, the percentage while something runs.
function drawSteps() {
  if (!S.doc) return;
  for (const b of $("tabs").children) {
    const on = Object.values(S.jobs).find(j => j.state === "running" && pageOf[j.kind] === b.dataset.page), baked = b.dataset.page === "bake" && isBaked();
    const mark = on ? (on.kind.includes("estimate") ? "…" : percent(on)) : baked ? "✓" : "";
    let e = b.querySelector(".mark");
    if (!e) b.append(e = h("span", { class: "mark" }));
    if (e.textContent !== mark) { e.textContent = mark; e.setAttribute("aria-label", on ? "running" : baked ? "baked" : ""); }
  }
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
// Finished work of the project before doesn't belong to the one just opened.
on("loaded", () => { for (const j of Object.values(S.jobs)) if (j.state !== "running" && pageOf[j.kind]) api("forget", { id: j.id }).catch(() => {}); });
on("job-end", j => {
  if (j.kind !== "video") return;
  if (j.state === "done") toast(`The video is saved: ${baseName(j.result.done.path)}`, "good");
  else if (j.state === "failed") toast(j.result.error || "The video failed.", "bad");
});
on("jobs", drawJobs); on("change", drawSteps);
