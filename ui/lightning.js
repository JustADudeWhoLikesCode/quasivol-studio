// The lightning: its settings, what the scene and the bake need to know about them, and its panel.
import { edit, emit, h } from "./core.js";
import { Panel, number, select, check, color, note, buttons } from "./controls.js";
import { F, T, SPEC, get, put, isAnim, setAnimated, syncCurves } from "./channels.js";

// The first effect is always listed; "lightning2_rate" is the setting of the second, and so on.
const MOST = 12, prefix = n => "lightning" + (n > 1 ? n : ""), of = (n, key) => prefix(n) + "_" + key;
const own = n => Object.keys(F().settings).filter(k => k === prefix(n) || k.startsWith(prefix(n) + "_"));
export const lightnings = () => { const all = [1]; while (all.length < MOST && own(all.length + 1).length) all.push(all.length + 1); return all; };
const used = () => lightnings().filter(n => get(prefix(n)));
export const hasLightning = () => used().length > 0;
export const isLightning = key => key.startsWith("lightning");
const settings = () => Object.fromEntries(Object.entries(F().settings).filter(([k, v]) => isLightning(k) && v !== "" && v !== null).map(([k, v]) => [k, v === true ? "on" : v === false ? "off" : String(v)]));
// What the flashes in a baked file look like, to see later whether they still do. The color isn't in the file.
export const lightningKey = () => hasLightning() ? JSON.stringify([Object.entries(settings()).filter(([k]) => !k.endsWith("_color")).sort(), isAnim() ? [T().start, T().end] : 0]) : "";
// For the engine and for Blender and Maya. The first draws the flashes, the others need them baked.
export const lightningFor = () => hasLightning() ? { settings: settings(), frames: `${T().start}-${Math.max(T().start, T().end)}`, baked: !!F().baked?.lightning } : undefined;
export const lightningChanged = () => hasLightning() && !!F().baked?.path && (F().baked.lightning || "") !== lightningKey();
export const rememberBaked = key => { if (key) F().baked.lightning = key; };

// ---------- the stack ----------
const take = n => own(n).map(k => [k.slice(prefix(n).length), F().settings[k]]);
const drop = n => { for (const k of own(n)) delete F().settings[k]; };
const place = (n, list) => { drop(n); for (const [k, v] of list) F().settings[prefix(n) + k] = v; if (n > 1 && !own(n).length) F().settings[prefix(n)] = false; };
const swap = (a, b) => edit(null, () => { const x = take(a), y = take(b); place(a, y); place(b, x); }, true);
const remove = n => edit(null, () => { const last = lightnings().length; for (let i = n; i < last; i++) place(i, take(i + 1)); drop(last); }, true);
// A copy, or a new one. It gets another arrangement, so that its flashes don't lie on those of the first.
function add(from) {
  if (!from && lightnings().length === 1 && !own(1).length) return edit(null, () => put(prefix(1), true), true), emit("open-panel", "Lightning"), emit("show-volume");
  const n = lightnings().length + 1;
  edit(null, () => {
    place(n, from ? take(from) : []);
    put(prefix(n), true); put(of(n, "seed"), Math.max(...lightnings().map(i => +get(of(i, "seed")))) + 1);
  }, true);
  emit("open-panel", `Lightning ${n}`); emit("show-volume");
}
export const lightningAdd = () => {
  const b = h("button", { type: "button", class: "addeffect", title: "Adds another lightning effect with its own frames, color and settings.", onclick: () => add() }, "+ Add lightning");
  return b;
};
export const lightningPanels = defaults => defaults ? [panel(1, true)] : lightnings().map(n => panel(n));

const part = n => /^\s*(-?\d+)\s*(?:-|\.\.)\s*(-?\d+)\s*$/.exec(get(of(n, "frames")) || "")?.slice(1).map(Number);
// The panel of one effect. defaults: for the settings window, without the parts that need a project.
function panel(n, defaults) {
  const P = key => { const name = of(n, key); return { names: "settings." + name, about: SPEC[name]?.help, get: () => get(name), set: v => edit("p" + name, () => put(name, v)) }; };
  const bolt = () => get(of(n, "shape")) !== "point", scene = () => [T().start, Math.max(T().start, T().end)], range = () => part(n) || scene(), length = () => range()[1] - range()[0] + 1;
  const total = () => Math.max(1, Math.round(+get(of(n, "rate")) * length())), still = () => T().end <= T().start;
  const end = i => ({ names: "settings." + of(n, "frames"), get: () => range()[i], set: v => edit("p" + of(n, "frames"), () => { const r = [...range()]; r[i] = v; if (r[1] < r[0]) r[1 - i] = v; put(of(n, "frames"), r.join("-")); }) });
  return new Panel(n > 1 ? "Lightning " + n : "Lightning", [
    !defaults && note(() => `${total()} flash${total() === 1 ? "" : "es"} in ${length()} frame${length() > 1 ? "s" : ""}.${still() ? " Give the scene more frames to see them move." : " Press Space to see them."}`),
    !defaults && buttons([{ label: "Use 120 frames", do: () => edit(null, () => { T().end = T().start + 119; }) }], { when: still }),
    !defaults && check({ label: "Only in a part", when: () => !still() || !!part(n), names: "settings." + of(n, "frames"), get: () => !!part(n), set: v => edit(null, () => put(of(n, "frames"), v ? scene().join("-") : "")) }),
    !defaults && number({ label: "From frame", slider: false, step: 1, whole: true, when: () => !!part(n), ...end(0) }),
    !defaults && number({ label: "To frame", slider: false, step: 1, whole: true, when: () => !!part(n), ...end(1) }),
    !defaults && note("This part lies outside the frames of the scene, so nothing is seen of it.", { how: "warn", when: () => !!part(n) && (range()[0] > scene()[1] || range()[1] < scene()[0]) }),
    select({ label: "Kind of flash", options: [["bolt", "Bolts"], ["point", "Points"], ["both", "Both"]], ...P("shape") }),
    number({ label: "Weakest flash", min: 0, max: 200, step: 1, digits: 1, hardMax: 10000, ...P("min") }), number({ label: "Strongest flash", min: 0, max: 200, step: 1, digits: 1, hardMax: 10000, ...P("max") }),
    color({ label: "Light color", ...P("color"), get: () => String(get(of(n, "color"))).trim().split(/[\s,]+/).map(Number), set: v => edit("p" + of(n, "color"), () => put(of(n, "color"), v.map(x => +x.toFixed(4)).join(" "))) }),
    number({ label: "Flashes per frame", min: 0, max: 3, step: 0.05, hardMax: 100, ...P("rate") }),
    number({ label: "Lingers for", min: 1, max: 48, step: 1, digits: 1, unit: "frames", hardMax: 10000, ...P("linger") }),
    number({ label: "Size of a point", min: 0.01, max: 0.5, step: 0.01, hardMin: 0.001, hardMax: 1, off: () => get(of(n, "shape")) === "bolt", ...P("point_size") }),
    number({ label: "Breaks", min: 1, max: 40, step: 1, whole: true, hardMax: 200, off: () => !bolt(), ...P("breaks") }),
    number({ label: "Branches", min: 0, max: 20, step: 1, whole: true, hardMax: 60, off: () => !bolt(), ...P("branches") }),
    number({ label: "Straightness", min: 0, max: 1, step: 0.01, hardMax: 1, off: () => !bolt(), ...P("straightness") }),
    number({ label: "Bolt length", min: 0.05, max: 2, step: 0.01, hardMin: 0.01, hardMax: 5, off: () => !bolt(), ...P("length") }),
    number({ label: "Growth speed", min: 0.01, max: 2, step: 0.01, hardMin: 0.001, hardMax: 100, unit: "per frame", off: () => !bolt(), ...P("growth") }),
    number({ label: "Bolt thickness", min: 0.001, max: 0.05, step: 0.001, hardMin: 0.0005, hardMax: 0.2, off: () => !bolt(), ...P("width") }),
    number({ label: "Taper", min: 0, max: 1, step: 0.01, hardMax: 1, off: () => !bolt(), ...P("taper") }),
    check({ label: "Hidden in the fractal", ...P("hidden") }),
    number({ label: "Bounds inset", min: 0, max: 0.2, step: 0.005, hardMax: 0.5, off: () => !get(of(n, "hidden")), ...P("inset") }),
    number({ label: "Flicker", none: 0, some: 0.3, min: 0, max: 1, step: 0.01, hardMax: 1, adv: true, ...P("flicker") }),
    number({ label: "Reaches out to", min: 0, max: 1.5, step: 0.01, hardMax: 3, adv: true, ...P("area") }),
    number({ label: "Keep the middle free", none: 0, some: 0.7, min: 0, max: 1, step: 0.01, hardMax: 1, adv: true, ...P("hollow") }),
    number({ label: "Arrangement of flashes", min: 1, slider: false, step: 1, whole: true, hardMax: 1e6, ...P("seed") }),
    number({ label: "Detail of the flashes", min: 32, max: 512, step: 16, whole: true, hardMax: 1024, unit: "voxels", adv: true, ...P("detail") }),
    !defaults && note("Blender and Maya get the flashes with a bake. The fractal has to be animated for that, so that every frame gets a file.", { when: () => !!get(prefix(n)) && !isAnim() && !still() }),
    !defaults && buttons([{ label: "Animate the fractal", do: () => edit(null, () => setAnimated(true)) }], { when: () => !!get(prefix(n)) && !isAnim() && !still() }),
    !defaults && note("The flashes changed since the bake. This app shows the new ones. Bake again to have them in Blender and Maya too.", { how: "warn", when: () => !!get(prefix(n)) && lightningChanged() }),
  ], {
    open: false, key: "Lightning", about: defaults ? null : () => part(n) ? part(n).join("–") : "",
    toggle: { get: () => !!get(prefix(n)), set: v => { edit(null, () => { put(prefix(n), v || (n > 1 ? false : "")); syncCurves(); }, true); if (v && !defaults) emit("show-volume"); } },
    tools: defaults || (n === 1 && lightnings().length === 1) ? [] : [
      ["▲", "Moves this effect up", () => swap(n, n - 1), () => n > 1], ["▼", "Moves this effect down", () => swap(n, n + 1), () => n < lightnings().length],
      ["⧉", "Adds a copy of this effect", () => add(n), () => lightnings().length < MOST], ["✕", "Removes this effect", () => remove(n)]],
  });
}
