// The bar that shows how long each frame of a bake will take, before the bake and while it runs.
import { h, duration, S } from "./core.js";
import { setFrame } from "./channels.js";

const about = s => (s < 0.95 ? `${Math.max(0.01, s).toFixed(2)} s` : duration(s));
// costs: { first, step, seconds: [...] }, 0 for a frame that repeats an earlier one.
// at(): the index of the frame that is being baked, or nothing.
export function costBar(costs, at = () => null) {
  const all = costs.seconds, n = all.length, most = Math.max(...all, 1e-9), worst = all.indexOf(Math.max(...all)), frame = i => costs.first + i * costs.step;
  const cv = h("canvas", { class: "costs", height: 44, role: "img", title: "How much work each frame is, from an estimate. The brightest bars take the longest. Click one to go to that frame.", "aria-label": `Frame ${frame(worst)} takes the longest, about ${about(most)}.` });
  // The frames around the slowest one that are nearly as slow.
  let a = worst, b = worst;
  while (a > 0 && all[a - 1] > 0.95 * most) a--;
  while (b < n - 1 && all[b + 1] > 0.95 * most) b++;
  const sum = all.reduce((x, y) => x + y, 0), some = all.filter(x => x > 0), mean = sum / Math.max(1, some.length), even = most < 1.15 * mean;
  const usual = even ? `All frames take about the same: ${about(mean)} each.` : `${a === b ? `Frame ${frame(a)} takes` : `Frames ${frame(a)} to ${frame(b)} take`} the longest, up to ${about(most)}. The average is ${about(mean)}.`;
  const say = h("p", { class: "note" }, usual), css = getComputedStyle(document.documentElement), ink = name => css.getPropertyValue(name).trim();
  let over = null, drawn = "";
  const index = e => Math.min(n - 1, Math.max(0, Math.floor((e.clientX - cv.getBoundingClientRect().left) / Math.max(1, cv.clientWidth) * n)));
  function draw() {
    const w = cv.clientWidth, hgt = 44, d = devicePixelRatio || 1, now = at(), key = [w, d, now, over].join();
    if (!w || key === drawn) return;
    drawn = key;
    cv.width = Math.round(w * d); cv.height = Math.round(hgt * d);
    const c = cv.getContext("2d"), bars = Math.min(n, Math.floor(w / 2)), wide = w / bars, gap = wide > 4 ? 1 : 0;
    c.scale(d, d);
    c.fillStyle = ink("--field"); c.fillRect(0, 0, w, hgt);
    for (let i = 0; i < bars; i++) {
      // Of several frames in one bar, the slowest counts.
      const from = Math.floor(i * n / bars), to = Math.max(from + 1, Math.floor((i + 1) * n / bars)), part = all.slice(from, to), share = Math.max(...part) / most, tall = share ? Math.max(1, share * (hgt - 6)) : 1;
      const busy = now !== null && now >= from && now < to, done = now !== null && to <= now;
      c.globalAlpha = now === null || done || busy ? 1 : 0.4;
      c.fillStyle = busy || (over !== null && over >= from && over < to) ? ink("--ink") : !even && to > a && from <= b ? ink("--bright") : ink("--anim");
      c.fillRect(i * wide, hgt - tall, Math.max(1, wide - gap), tall);
    }
    c.globalAlpha = 1;
  }
  cv.onpointermove = e => { over = index(e); say.textContent = all[over] ? `Frame ${frame(over)}: about ${about(all[over])}.` : `Frame ${frame(over)} repeats an earlier one, so it takes no time.`; draw(); };
  cv.onpointerleave = () => { over = null; say.textContent = usual; draw(); };
  cv.onclick = e => { if (S.doc) setFrame(frame(index(e))); };
  new ResizeObserver(draw).observe(cv);
  return { el: h("div", { class: "costbox" }, cv, say), draw };
}
