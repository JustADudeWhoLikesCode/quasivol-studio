// Scene Config: what belongs to the whole project instead of one step of the
// work, such as the frame rate and the range of frames. Open on every page.
import { S, edit, refresh } from "./core.js";
import { Panel, number, select, check, note, buttons, field } from "./controls.js";
import { T, isAnim, setAnimated, frameRange, lastKeys, stretchKeys, setFrame } from "./channels.js";
import { RATES, setRate, setRange, setLength, length, rate, rangeOfKeys } from "./time.js";
import { tidy } from "./curves.js";
import { sizeRows } from "./page_render.js";
import { showEditor, editorOf } from "./layout.js";
import { packPanel } from "./pack.js";

let own = false;  // "Custom" was chosen, even if the number is a usual one
export const forget = () => { own = false; };
// defaults: for the settings window, where new projects get their start.
export function configPanels(defaults) {
  const usual = () => !own && RATES.some(([r]) => r === T().fps), t = (key, make, o) => field(T, key, make, { names: "timeline." + key, ...o });
  // The defaults have no keyframes or messages, so there the numbers are simply stored.
  const put = (key, v) => defaults ? edit(null, () => { T()[key] = v; if (T().end < T().start) T()[key === "start" ? "end" : "start"] = v; }) : key === "fps" ? setRate(v) : setRange(key, v);
  const row = (key, o) => number({ slider: false, step: 1, whole: true, names: "timeline." + key, ...o, get: () => T()[key], set: v => put(key, v) });
  const frames = () => { const [a, b] = frameRange(); return b - a + 1; };
  return [
    new Panel("Frame rate", [
      select({ label: "Frame rate", options: [...RATES, ["", "Custom"]], get: () => usual() ? T().fps : "", set: v => { own = !v; if (v) put("fps", +v); else refresh(); } }),
      row("fps", { label: "Frames per second", min: 1, hardMax: 1000, step: 0.001, whole: false, when: () => defaults || !usual() }),
      note(() => frames() === 1 ? "One frame: a still picture." : `${frames()} frames last ${tidy(length(), 2)} seconds.`),
    ]),
    new Panel("Frame range", [
      check({ label: defaults ? "Start with an animated fractal" : "Animate the fractal", get: isAnim, set: v => edit(null, () => setAnimated(v), true) }),
      row("start", { label: "First frame", min: -1e6, hardMax: 1e6 }), row("end", { label: "Last frame", min: -1e6, hardMax: 1e6 }),
      number({ label: "Length", min: 0, slider: false, step: 0.01, digits: 2, unit: "s", get: () => +length().toFixed(2), set: v => { if (!(v > 0)) return; const end = T().start + Math.max(1, Math.round(v * rate())) - 1; defaults ? put("end", end) : setLength(v); } }),
      !defaults && number({ label: "Current frame", slider: false, step: 1, whole: true, get: () => S.frame, set: v => setFrame(v, true) }),
      t("step", number, { label: "Every Nth frame", none: 1, some: 2, min: 1, slider: false, step: 1, whole: true, adv: true }),
      !defaults && buttons([
        { label: "Fit the range to the keyframes", when: () => { const k = rangeOfKeys(); return !!k && (k[0] !== T().start || k[1] !== T().end); }, do: fitRange },
        { label: "Fit the keyframes to the range", when: () => { const k = lastKeys(); return !!k && k[1] > k[0] && T().end > T().start && (k[0] !== T().start || k[1] !== T().end); }, do: () => { const k = lastKeys(); stretchKeys(k[0], k[1], T().start, T().end); } }], { when: () => { const k = rangeOfKeys(); return !!k && (k[0] !== T().start || k[1] !== T().end); } }),
      !defaults && buttons([{ label: "Open the timeline", when: () => editorOf() !== "timeline", do: () => showEditor("timeline") }], { when: () => editorOf() !== "timeline" }),
    ]),
    new Panel("Playback", [
      t("playback", select, { label: "Play", options: [["loop", "Again and again"], ["once", "Once"], ["bounce", "Forward and back"]] }),
      select({ names: "timeline.speed", get: () => T().speed, set: v => edit(null, () => { T().speed = +v; }), label: "Speed", options: [[0.1, "10%"], [0.25, "25%"], [0.5, "50%"], [1, "100%"], [2, "200%"], [4, "400%"]] }),
      t("display", select, { label: "Show time as", options: [["frames", "Frames"], ["seconds", "Seconds"], ["timecode", "Timecode (h:m:s:frame)"]] }),
      note("This is only for looking at it here. Bakes and renders always contain every frame of the range."),
    ]),
    new Panel("Motion", [t("interpolation", select, { label: "Between keyframes", options: [["smooth", "Smooth"], ["linear", "Straight"], ["constant", "Jump"]] })]),
    !defaults && new Panel("Picture size", sizeRows()),
    !defaults && packPanel(),
  ].filter(Boolean);
}
export function fitRange() {
  const k = rangeOfKeys();
  if (k) edit(null, () => { [T().start, T().end] = k; });
  setFrame(S.frame);
}
