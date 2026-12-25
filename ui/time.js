// Frames, seconds and frame rates: what the bar below the picture, the
// timeline and Scene Config have in common.
import { S, edit, toast } from "./core.js";
import { T, frameRange, lastKeys, stretchKeys, setFrame } from "./channels.js";
import { tidy } from "./curves.js";

export const RATES = [[23.976, "23.976 (film for TV)"], [24, "24 (film)"], [25, "25 (PAL video)"], [29.97, "29.97 (NTSC video)"], [30, "30 (video)"], [48, "48 (smooth film)"], [50, "50 (smooth PAL)"], [59.94, "59.94 (smooth NTSC)"], [60, "60 (smooth video)"]];
// 24000/1001 from a file is the same as 23.976.
export function cleanRate(x) {
  if (!(x > 0)) return 24;
  const near = RATES.find(([r]) => Math.abs(r - x) < 0.006);
  return near ? near[0] : Math.min(1000, Math.max(1, +x.toFixed(3)));
}
export const rate = () => T().fps || 24;
export const length = () => { const [a, b] = frameRange(); return (b - a + 1) / rate(); };  // in seconds
const two = n => String(n).padStart(2, "0");
// Hours:minutes:seconds:frames since the first frame. For rates like 29.97 it counts 30 frames per second, without dropping any.
export function timecode(f) {
  const n = Math.round(f - frameRange()[0]), a = Math.abs(n), r = Math.max(1, Math.round(rate())), s = Math.floor(a / r);
  return (n < 0 ? "-" : "") + [Math.floor(s / 3600), Math.floor(s / 60) % 60, s % 60, a % r].map(two).join(":");
}
export const seconds = f => tidy((f - frameRange()[0]) / rate(), 2) + " s";
// A frame the way the project counts time.
export const say = f => ({ seconds, timecode }[T().display] || (x => String(tidy(x, 2))))(f);

// A new first or last frame. The other one follows if it has to.
export function setRange(key, v) {
  v = Math.round(v);
  if (!Number.isFinite(v)) return;
  const was = [T().start, T().end], keys = lastKeys();
  edit(null, () => { T()[key] = v; if (T().end < T().start) T()[key === "start" ? "end" : "start"] = v; });
  setFrame(S.frame);
  offerFit(was, keys);
}
// Keyframes that filled the old range and are cut off now, or end early.
export function offerFit(was, keys) {
  const { start, end } = T();
  if (keys && keys[0] === was[0] && keys[1] === was[1] && (start !== was[0] || end !== was[1]) && end > start) toast(`The keyframes still go from frame ${was[0]} to ${was[1]}.`, "", [`Fit them to ${start}–${end}`, () => stretchKeys(...was, start, end)]);
}
export function setLength(s) { if (s > 0) setRange("end", T().start + Math.max(1, Math.round(s * rate())) - 1); }
// Another frame rate keeps every frame, so an animation gets shorter or longer. It can also keep its length.
export function setRate(v) {
  v = Math.min(1000, Math.max(1, +(+v).toFixed(3)));
  if (!Number.isFinite(v) || v === T().fps) return;
  const was = rate(), before = length(), [a, b] = frameRange();
  edit(null, () => { T().fps = v; });
  const end = a + Math.max(1, Math.round((b - a + 1) * v / was)) - 1;
  if (b > a && end > a && end !== b) toast(`The animation now lasts ${tidy(length(), 2)} s instead of ${tidy(before, 2)} s.`, "", [`Keep ${tidy(before, 2)} s`, () => { stretchKeys(a, b, a, end, () => { T().end = end; }); setFrame(S.frame); }]);
}
// The range that all keyframes need.
export function rangeOfKeys() {
  const k = lastKeys();
  return k && Math.ceil(k[1]) > Math.floor(k[0]) ? [Math.floor(k[0]), Math.ceil(k[1])] : null;
}
