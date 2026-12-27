// Shows finished pictures large inside the app, plays a rendered sequence and makes a video of it.
import { S, h, api, raw, pick, complain, toast, dirName, baseName, on } from "./core.js";
import { T } from "./channels.js";
import { home } from "./prefs.js";

const MEMORY = 400e6;  // for the pictures that are ready to be shown; a small copy takes about 4 MB
const AHEAD = 40, AT_ONCE = 6;

// A window with the finished pictures of a render, to look through and play. While the render still
// runs, it takes in the new frames whenever the animation reaches its end.
export async function showPictures(job) {
  const now = () => S.jobs[job], first = now();
  if (!first) return;
  let frames = [];
  const ask = async () => (await api("pictures", { id: job })).frames;
  try { frames = await ask(); } catch (e) { return complain(e); }
  const running = () => now()?.state === "running", folder = first.info.folder;
  if (!frames.length && !running()) return toast("No picture is finished yet.");
  let at = 0, playing = true, closed = false, asking = false, asked = 0, clock = 0, last = 0, full = 0, size = 4e6;
  const canvas = h("canvas", { role: "img", "aria-label": "Finished picture" }), pen = canvas.getContext("2d"), about = h("p", { class: "note hidden" }), number = h("output", {}), state = h("span", { class: "note", role: "status" });
  const slide = h("input", { type: "range", min: 0, max: 0, step: 1, value: 0, "aria-label": "Frame", title: "Drag to look at another frame" });

  // Decoded pictures by frame: a promise while it loads, then the picture, or null if it can't be shown.
  const ready = new Map(), loading = new Set();
  const most = () => Math.max(12, Math.floor(MEMORY / size));
  async function fetched(f, small) {
    const r = await raw(`picture?job=${job}&frame=${f}${small ? "&small=1" : ""}`);
    if (r.status !== 200) return null;
    let p = await createImageBitmap(await r.blob());
    if (small && p.width > 1600) { const large = p; p = await createImageBitmap(large, { resizeWidth: 1280, resizeQuality: "medium" }); large.close(); }
    return p;
  }
  const load = f => {
    if (ready.has(f) || loading.has(f)) return;
    loading.add(f);
    fetched(f, true).catch(() => null).then(p => {
      loading.delete(f);
      if (closed) return p?.close();
      ready.set(f, p); if (p) size = p.width * p.height * 4;
      if (f === frames[at]) draw();
      ahead();
    });
  };
  // Loads what comes next, and lets go of what was shown longest ago.
  function ahead() {
    const n = frames.length, want = Math.min(n, AHEAD, most() - 4);
    for (let k = 0; k < want && loading.size < AT_ONCE; k++) load(frames[(at + k) % n]);
    if (ready.size <= most()) return;
    const place = new Map(frames.map((f, i) => [f, (i - at + n) % n]));
    for (const f of [...ready.keys()].sort((a, b) => (place.get(b) ?? 1e9) - (place.get(a) ?? 1e9))) {
      if (ready.size <= most() || place.get(f) <= want) break;
      ready.get(f)?.close(); ready.delete(f);
    }
  }
  function paint(p) {
    if (canvas.width !== p.width || canvas.height !== p.height) { canvas.width = p.width; canvas.height = p.height; }
    else pen.clearRect(0, 0, p.width, p.height);
    pen.drawImage(p, 0, 0);
  }
  function draw() {
    const f = frames[at], p = ready.get(f);
    canvas.classList.toggle("hidden", !p); about.classList.toggle("hidden", !!p || (f !== undefined && p === undefined));
    if (f === undefined) about.textContent = "The first frame is still being rendered. It appears here as soon as it is finished.";
    else if (p === null) about.textContent = "This kind of picture can't be shown here. Open its file, or render as PNG or JPEG.";
    if (p) paint(p);
  }
  function words() {
    const n = frames.length, all = now()?.progress?.count || n;
    slide.max = Math.max(0, n - 1); slide.value = at;
    number.textContent = n ? `Frame ${frames[at]}` : "";
    state.textContent = running() ? `Live: ${n} of ${all} frames are rendered` : n > 1 ? `${n} frames` : baseName(now()?.result.last?.file || "");
    for (const b of [go, slide]) b.classList.toggle("hidden", n < 2);
    video?.classList.toggle("hidden", running() || n < 2); go.textContent = playing ? "Pause" : "Play";
  }
  // Are there more frames? They join in without a break.
  async function more() {
    if (asking || performance.now() - asked < 400) return;
    asking = true; asked = performance.now();
    try {
      const list = await ask(), f = frames[at];  // it plays on while the answer comes
      if (!closed && list.length > frames.length) { frames = list; at = Math.max(0, f === undefined ? 0 : frames.indexOf(f)); words(); if (f === undefined) draw(); ahead(); }
    } catch { /* the next time */ } finally { asking = false; }
  }
  // The frames may be every second or third one; they are shown for as long as that.
  const step = () => { let s = Infinity; for (let i = 1; i < frames.length; i++) s = Math.min(s, frames[i] - frames[i - 1]); return Number.isFinite(s) ? Math.max(1, s) : 1; };
  function tick(t) {
    if (closed) return;
    requestAnimationFrame(tick);
    const n = frames.length, rate = (T().fps || 24) / step(), passed = Math.min(120, t - (last || t));
    last = t;
    if (running() && (n < 2 || !playing ? performance.now() - asked > 1000 : at >= n - 1 - rate * 0.3)) more();
    if (!playing || n < 2) return;
    clock += passed * rate / 1000;
    let moved = false;
    while (clock >= 1) {
      const next = (at + 1) % n;
      // Rather a moment longer on this one than a jump: the clock waits too.
      if (!ready.has(frames[next])) { clock = 1; break; }
      at = next; clock -= 1; moved = true;
    }
    if (moved) { draw(); words(); }
    ahead();
  }
  const play = on => { playing = on; clock = 0; words(); if (!on) sharp(); };
  // Standing still, the picture is shown as it was saved.
  function sharp() {
    clearTimeout(full);
    full = setTimeout(async () => { const f = frames[at]; if (f === undefined) return; const p = await fetched(f, false).catch(() => null); if (p && !closed && !(playing && frames.length > 1) && f === frames[at]) paint(p); p?.close(); }, 200);
  }
  const show = i => { const n = frames.length; if (!n) return; at = (i + n) % n; clock = 0; load(frames[at]); draw(); words(); ahead(); if (!playing) sharp(); };

  const go = h("button", { type: "button", title: "Plays the finished pictures at the project's speed. Space does the same.", onclick: () => play(!playing) }, "Pause");
  const video = canVideo(first) || (running() && S.hello.video) ? h("button", { type: "button", title: videoHint(), onclick: async () => { try { if (await makeVideo(now())) close(); } catch (e) { complain(e); } } }, "Make a video…") : null;
  const close = () => { closed = true; clearTimeout(full); stop(); d.close(); d.remove(); for (const p of ready.values()) p?.close(); ready.clear(); };
  const d = h("dialog", { class: "viewer", "aria-label": running() ? "Live Render View" : "Finished pictures" }, h("div", { class: "stage" }, canvas, about),
    h("div", { class: "actions" }, go, slide, number, state, h("span", { class: "grow" }), video,
      h("button", { type: "button", title: "Shows the finished files in their folder.", onclick: () => api("reveal", { path: now()?.result.last?.file || folder }).catch(complain) }, "Show files"), h("button", { type: "button", class: "primary", title: "Close", onclick: () => close() }, "Close")));
  d.addEventListener("cancel", e => { e.preventDefault(); close(); });
  d.addEventListener("keydown", e => {
    const k = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
    if (e.target === slide && k) return;
    if (k) { play(false); show(at + k); } else if (e.key === " " && e.target.tagName !== "BUTTON") play(!playing); else return;
    e.preventDefault(); e.stopPropagation();
  });
  slide.oninput = () => { const i = +slide.value; play(false); show(i); };
  let ran = running();
  const stop = on("jobs", () => { if (ran && !running()) { ran = false; asked = 0; more(); } words(); });
  document.body.append(d);
  d.showModal();
  if (frames.length) show(0); else { draw(); words(); }
  if (frames.length === 1) sharp();
  requestAnimationFrame(tick);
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
