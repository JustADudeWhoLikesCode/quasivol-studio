// Shows finished pictures large inside the app, plays a rendered sequence and makes a video of it.
import { S, h, api, raw, pick, complain, toast, dirName, baseName } from "./core.js";
import { T } from "./channels.js";
import { home } from "./prefs.js";

const KEEP = 48;  // pictures kept in memory while playing

// A window with the finished pictures of a render, to look through and play.
export async function showPictures(job) {
  const j = S.jobs[job];
  if (!j) return;
  let frames = [];
  try { frames = (await api("pictures", { id: job })).frames; } catch (e) { return complain(e); }
  if (!frames.length) return toast("No picture is finished yet.");
  const folder = j.info.folder, many = frames.length > 1, cache = new Map();
  let at = frames.length > 1 ? 0 : frames.length - 1, playing = false, timer = 0, closed = false;
  const img = h("img", { alt: "Finished picture" }), empty = h("p", { class: "note hidden" }, "This kind of picture can't be shown here. Open its file, or render as PNG or JPEG."), number = h("output", {});
  const slide = h("input", { type: "range", min: 0, max: frames.length - 1, step: 1, value: at, "aria-label": "Frame", title: "Drag to look at another frame" });
  const load = i => {
    const f = frames[i];
    if (!cache.has(f)) {
      cache.set(f, raw(`picture?job=${job}&frame=${f}`).then(async r => {
        if (r.status !== 200) return "";
        const url = URL.createObjectURL(await r.blob()), pre = new Image();
        pre.src = url; await pre.decode().catch(() => {});
        return url;
      }).catch(() => ""));
      if (cache.size > KEEP) { const [old, url] = cache.entries().next().value; cache.delete(old); url.then(u => u && u !== img.src && URL.revokeObjectURL(u)); }
    }
    return cache.get(f);
  };
  const show = async i => {
    at = (i + frames.length) % frames.length;
    slide.value = at; number.textContent = many ? `Frame ${frames[at]}` : baseName(j.result.last?.file || "");
    const mine = at, url = await load(at);
    if (closed || mine !== at) return;
    img.classList.toggle("hidden", !url); empty.classList.toggle("hidden", !!url);
    if (url) img.src = url;
  };
  const play = on => {
    playing = on; go.textContent = on ? "Pause" : "Play"; clearTimeout(timer);
    if (!on) return;
    const fps = T().fps || 24, start = performance.now(), from = at;
    const step = async () => {
      if (!playing) return;
      const i = from + Math.floor((performance.now() - start) * fps / 1000);
      await show(i); for (let k = 1; k < 5; k++) load((at + k) % frames.length);
      timer = setTimeout(step, 1000 / fps / 2);
    };
    step();
  };
  const go = h("button", { type: "button", title: "Plays the finished pictures at the project's speed. Space does the same.", onclick: () => play(!playing) }, "Play");
  const video = async () => { try { if (await makeVideo(j)) close(); } catch (e) { complain(e); } };
  const close = () => { closed = true; play(false); d.close(); d.remove(); for (const u of cache.values()) u.then(x => x && URL.revokeObjectURL(x)); };
  const d = h("dialog", { class: "viewer", "aria-label": "Finished pictures" }, h("div", { class: "stage" }, img, empty),
    h("div", { class: "actions" }, many ? go : null, many ? slide : null, number, h("span", { class: "grow" }),
      many ? h("button", { type: "button", disabled: !canVideo(j), title: videoHint(), onclick: video }, "Make a video…") : null,
      h("button", { type: "button", title: "Shows the finished files in their folder.", onclick: () => api("reveal", { path: j.result.last?.file || folder }).catch(complain) }, "Show files"), h("button", { type: "button", class: "primary", title: "Close", onclick: () => close() }, "Close")));
  d.addEventListener("cancel", e => { e.preventDefault(); close(); });
  d.addEventListener("keydown", e => {
    const k = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
    if (e.target === slide && k) return;
    if (k) { play(false); show(at + k); } else if (e.key === " " && e.target.tagName !== "BUTTON" && many) play(!playing); else return;
    e.preventDefault(); e.stopPropagation();
  });
  slide.oninput = () => { play(false); show(+slide.value); };
  document.body.append(d);
  d.showModal();
  await show(at);
  if (many) play(true);
}
export const canVideo = j => S.hello.video && j.result.frames > 1 && !/exr$/i.test(j.result.last?.file || "");
export const videoHint = () => S.hello.video ? "Joins these pictures into one .mp4 file, at the speed (FPS) set beside the timeline." : "Needs ffmpeg on this system. The guide explains how to add it.";
export async function makeVideo(j) {
  const folder = j.info.folder, path = await pick({ mode: "save", title: "Save the video", types: ["mp4"], name: (baseName(folder) || "video") + ".mp4", start: dirName(folder) || home() });
  if (!path) return false;
  const { frames } = await api("pictures", { id: j.id }), name = baseName(j.result.last.file).replace(/\d+\.\w+$/, "");
  await api("video", { folder: j.info.folder, path, name, fps: T().fps || 24, first: frames[0], last: frames[frames.length - 1] });
  return true;
}
