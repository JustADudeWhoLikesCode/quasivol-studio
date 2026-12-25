// The lightning: its settings, what the scene and the bake need to know about them, and its panel.
import { edit, emit } from "./core.js";
import { Panel, number, select, check, color, note, buttons } from "./controls.js";
import { F, T, SPEC, get, put, isAnim, setAnimated, syncCurves } from "./channels.js";

const COLOR = [0.55, 0.72, 1];
export const hasLightning = () => !!get("lightning");
export const isLightning = key => key.startsWith("lightning");
const settings = () => Object.fromEntries(Object.entries(F().settings).filter(([k, v]) => isLightning(k) && v !== "" && v !== null).map(([k, v]) => [k, v === true ? "on" : v === false ? "off" : String(v)]));
// What the flashes in a baked file look like, to see later whether they still do.
export const lightningKey = () => hasLightning() ? JSON.stringify([Object.entries(settings()).sort(), isAnim() ? [T().start, T().end] : 0]) : "";
// For the engine and for Blender and Maya. The first draws the flashes, the others need them baked.
export const lightningFor = () => hasLightning() ? { settings: settings(), color: F().lightningColor || COLOR, frames: `${T().start}-${Math.max(T().start, T().end)}`, baked: !!F().baked?.lightning } : undefined;
export const lightningChanged = () => hasLightning() && !!F().baked?.path && (F().baked.lightning || "") !== lightningKey();
export const rememberBaked = key => { if (key) F().baked.lightning = key; };

export function lightningPanel(defaults) {
  const P = key => { const name = "lightning_" + key; return { names: "settings." + name, about: SPEC[name]?.help, get: () => get(name), set: v => edit("p" + name, () => put(name, v)) }; };
  const shape = () => get("lightning_shape"), bolt = () => shape() !== "point", total = () => Math.max(1, Math.round(+get("lightning_rate") * (Math.max(T().start, T().end) - T().start + 1)));
  const on = v => edit(null, () => { put("lightning", v || ""); syncCurves(); }, true);
  return new Panel("Lightning", [
    !defaults && note(() => `${total()} flash${total() === 1 ? "" : "es"} in ${Math.max(T().start, T().end) - T().start + 1} frame${T().end > T().start ? "s" : ""}.${T().end > T().start ? " Press Space to see them." : " Give the scene more frames to see them move."}`),
    !defaults && buttons([{ label: "Use 120 frames", do: () => edit(null, () => { T().end = T().start + 119; }) }], { when: () => T().end <= T().start }),
    select({ label: "Kind of flash", options: [["bolt", "Bolts"], ["point", "Points"], ["both", "Both"]], ...P("shape") }),
    number({ label: "Weakest flash", min: 0, max: 200, step: 1, digits: 1, hardMax: 10000, ...P("min") }), number({ label: "Strongest flash", min: 0, max: 200, step: 1, digits: 1, hardMax: 10000, ...P("max") }),
    !defaults && color({ label: "Light color", get: () => F().lightningColor || COLOR, set: v => edit("lcolor", () => { F().lightningColor = v; }) }),
    number({ label: "Flashes per frame", min: 0, max: 3, step: 0.05, hardMax: 100, ...P("rate") }),
    number({ label: "Lingers for", min: 1, max: 48, step: 1, digits: 1, unit: "frames", hardMax: 10000, ...P("linger") }),
    number({ label: "Size of a point", min: 0.01, max: 0.5, step: 0.01, hardMin: 0.001, hardMax: 1, off: () => shape() === "bolt", ...P("point_size") }),
    number({ label: "Breaks", min: 1, max: 40, step: 1, whole: true, hardMax: 200, off: () => !bolt(), ...P("breaks") }),
    number({ label: "Branches", min: 0, max: 20, step: 1, whole: true, hardMax: 60, off: () => !bolt(), ...P("branches") }),
    number({ label: "Straightness", min: 0, max: 1, step: 0.01, hardMax: 1, off: () => !bolt(), ...P("straightness") }),
    number({ label: "Bolt length", min: 0.05, max: 2, step: 0.01, hardMin: 0.01, hardMax: 5, off: () => !bolt(), ...P("length") }),
    number({ label: "Growth speed", min: 0.01, max: 2, step: 0.01, hardMin: 0.001, hardMax: 100, unit: "per frame", off: () => !bolt(), ...P("growth") }),
    number({ label: "Bolt thickness", min: 0.001, max: 0.05, step: 0.001, hardMin: 0.0005, hardMax: 0.2, off: () => !bolt(), ...P("width") }),
    number({ label: "Taper", min: 0, max: 1, step: 0.01, hardMax: 1, off: () => !bolt(), ...P("taper") }),
    check({ label: "Hidden in the fractal", ...P("hidden") }),
    number({ label: "Bounds inset", min: 0, max: 0.2, step: 0.005, hardMax: 0.5, off: () => !get("lightning_hidden"), ...P("inset") }),
    number({ label: "Flicker", none: 0, some: 0.3, min: 0, max: 1, step: 0.01, hardMax: 1, adv: true, ...P("flicker") }),
    number({ label: "Reaches out to", min: 0, max: 1.5, step: 0.01, hardMax: 3, adv: true, ...P("area") }),
    number({ label: "Keep the middle free", none: 0, some: 0.7, min: 0, max: 1, step: 0.01, hardMax: 1, adv: true, ...P("hollow") }),
    number({ label: "Arrangement of flashes", min: 1, slider: false, step: 1, whole: true, hardMax: 1e6, ...P("seed") }),
    number({ label: "Detail of the flashes", min: 32, max: 512, step: 16, whole: true, hardMax: 1024, unit: "voxels", adv: true, ...P("detail") }),
    !defaults && note("Blender and Maya get the flashes with a bake. The fractal has to be animated for that, so that every frame gets a file.", { when: () => hasLightning() && !isAnim() && T().end > T().start }),
    !defaults && buttons([{ label: "Animate the fractal", do: () => edit(null, () => setAnimated(true)) }], { when: () => hasLightning() && !isAnim() && T().end > T().start }),
    !defaults && note("The flashes changed since the bake. This app shows the new ones. Bake again to have them in Blender and Maya too.", { how: "warn", when: lightningChanged }),
  ], { open: false, toggle: { get: hasLightning, set: v => { on(v); if (v && !defaults) emit("show-volume"); } } });
}
