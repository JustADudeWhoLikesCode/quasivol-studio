// The side panel of the Code page.
import { S, h, api, refresh, complain } from "./core.js";
import { Panel, select, check, path, note, buttons, custom } from "./controls.js";
import { get } from "./channels.js";
import { pref, setPref } from "./prefs.js";
import { P, channelRow, toolNote, inputsOf } from "./page_fractal.js";
import { fromFile, reads } from "./formula.js";
import { file, inUse, openCode, saveCode, showUsed, insertName, LANGS } from "./code.js";
import { openGuide } from "./guide.js";
import { baseName, dirName } from "./core.js";

// What a formula can read, by language, with a word about each.
const NAMES = [["power", "The setting Power."], ["max_steps", "The most steps to do."], ["bailout", "A point farther out than this has escaped."], ["phi_phase", "The setting Twist, in radians."], ["theta_phase", "The setting Fold, in radians."],
  ["julia_mix", "0 is the Mandelbrot kind, 1 the Julia kind."], ["julia_x", "The first number of the Julia set."], ["julia_y", "The second number of the Julia set."], ["julia_z", "The third number of the Julia set."], ["trap_radius", "The size of the sphere for the color pattern."]];
const inLanguage = (l, n) => l === "lean" ? "s." + n.replace(/_(\w)/g, (_, c) => c.toUpperCase()) : "p." + n;
export const SIZES = [11, 12, 13, 14, 16, 18, 20, 24].map(x => [x, x + " px"]);
export function codeOptions() {
  return [
    select({ label: "Text size", options: SIZES, get: () => pref("codeSize"), set: v => setPref("codeSize", +v) }),
    check({ label: "Run by itself after a pause", get: () => pref("codeAuto"), set: v => { setPref("codeAuto", v); refresh(); } }),
  ];
}
// The side panel of the Code page.
export function codePanels() {
  const channel = channelRow(), f = () => file(), use = () => inUse(f()), list = h("div", { class: "btns names" });
  let shown = "";
  return [
    new Panel("Formula", [
      note(() => !f() ? "No file is open." : `${LANGS.find(l => l[0] === f().ed.language)[1]}, ${f().ed.lines} lines. ${f().bundled ? "It comes with the app and stays as it is." : f().path ? `In the folder ${dirName(f().path)}` : "It isn't a file yet. It is kept here until you save it."}`),
      note(() => fromFile() ? `The fractal uses ${baseName(get("kernel")) || "the included Mandelbulb"}.` : "The fractal uses the built-in formula.", { when: () => !use() }),
      buttons([{ label: "Save as…", when: () => !!f(), do: () => saveCode(f(), true) }, { label: "Show the file", when: () => !!f()?.path && !f().bundled, do: () => api("reveal", { path: f().path }) }, { label: "Show the formula in use", when: () => fromFile() && !use(), do: showUsed }]),
      buttons([{ label: "How a formula works", do: () => openGuide("KERNELS.md") }]),
    ]),
    new Panel("Values", [
      note("Run the formula to try its values here.", { when: () => !use() }),
      ...["power", "iterations", "julia_mix", "julia_x", "julia_y", "julia_z", "phi_phase", "theta_phase", "bailout"].map(k => channel(k, { adv: k === "bailout", when: () => use() && reads(k) })),
    ], { now: inputsOf(use) }),
    new Panel("Names you can use", [
      buttons([{ label: "Declare an input", when: () => !!f(), do: () => insertName(`${{ python: "#", cpp: "//", lean: "--" }[f().ed.language]} input: float my_value = 1 [0, 2] What it does.`) }]),
      note("A click puts the name where the cursor is.", { when: () => !!f() }),
      custom(list, () => { const l = f().ed.language; if (l === shown) return; shown = l; list.replaceChildren(...NAMES.map(([n, t]) => h("button", { type: "button", title: t, onclick: () => insertName(inLanguage(l, n)) }, inLanguage(l, n)))); }, { when: () => !!f() }),
      note("Open a file first.", { when: () => !f() }),
    ], { open: false }),
    new Panel("Included formulas", [custom(h("div", { class: "btns" }, S.hello.kernels.map(k => h("button", { type: "button", title: "Opens this included formula. It stays as it is: a change makes a copy of your own.", onclick: () => openCode(k.path).catch(complain) }, k.name))), () => {})], { open: false }),
    new Panel("Editor", [...codeOptions(), toolNote({ adv: true, when: fromFile }), path({ label: "Program to use", adv: true, when: fromFile, placeholder: "Found automatically", ...P("kernel_tool") })], { open: false }),
  ];
}
