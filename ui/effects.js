// The in-house effects: what the scene and the bake need to know about them, and their panels.
import { S, edit, emit, h, loose, fingerprint } from "./core.js";
import { Panel, number, select, check, color, note, buttons } from "./controls.js";
import { C, F, T, SPEC, get, put, isAnim, setAnimated, syncCurves } from "./channels.js";
import { EFFECTS, MOST, prefix, effectOf, isEffect, effectTitle } from "./effect_values.js";
import { channelRow } from "./rows.js";
import { weightGroups, weightText } from "./weights.js";

const KINDS = Object.keys(EFFECTS), of = (kind, n, key) => prefix(kind, n) + "_" + key;
const own = (kind, n) => Object.keys(F().settings).filter(k => { const e = effectOf(k); return e && e.kind === kind && e.n === n; });
// The first effect of each kind is always listed; "drip2_size" is a setting of the second.
export const effects = kind => { const all = [1]; while (all.length < MOST && own(kind, all.length + 1).length) all.push(all.length + 1); return all; };
export const effectCount = () => KINDS.map(k => effects(k).length).join();
const used = kind => effects(kind).filter(n => get(prefix(kind, n)));
export const hasEffects = () => KINDS.some(k => used(k).length);
export const hasLightning = () => used("lightning").length > 0;
export const hasFlow = () => used("drip").length + used("smoke").length > 0;
const settings = now => {
  const s = Object.fromEntries(Object.entries(F().settings).filter(([k, v]) => isEffect(k) && v !== "" && v !== null).map(([k, v]) => [k, v === true ? "on" : v === false ? "off" : String(v)]));
  if (KINDS.some(k => used(k).some(n => get(of(k, n, "weights"))))) s.weights = weightText();
  // Values that were changed at this frame but have no keyframe yet.
  if (now) for (const kind of KINDS) for (const n of used(kind)) for (const key of Object.keys(EFFECTS[kind].values)) { const l = loose(of(kind, n, key)); if (l) s[of(kind, n, key)] = String(l.v); }
  return s;
};
// What the effects in a baked file look like, to see later whether they still do. Colors aren't in the file.
export const effectsKey = () => hasEffects() ? JSON.stringify([Object.entries(settings()).filter(([k]) => !k.endsWith("_color")).map(([k, v]) => [k, k === "weights" ? fingerprint(v) : v]).sort(), isAnim() ? [T().start, T().end] : 0]) : "";
// Drips and smoke become part of the fractal's density in a bake, unless that is switched off.
export const merges = () => /^(true|on|1)$/.test(String(get("merge_effects"))) && /density|all/.test(get("grids"));
// What decides how they look there, to know when they have to be baked again. "": none are.
export function mergedKey() {
  if (!merges() || !hasFlow()) return "";
  const own = Object.entries(settings()).filter(([k]) => ["drip", "smoke"].includes(effectOf(k)?.kind) && !k.endsWith("_color")), painted = own.some(([k]) => k.endsWith("_weights"));
  return JSON.stringify([[...own, ...(painted ? [["weights", fingerprint(weightText())]] : [])].sort(), isAnim() ? [T().start, T().end] : 0]);
}
// The effects that a note about a bake names.
const namesIn = key => { try { return JSON.parse(key)[0].filter(([k, v]) => v === "on" && effectOf(k) && !effectOf(k).key).map(([k]) => k); } catch { return []; } };
export const mergedInBake = () => namesIn(F().baked?.merged);
// Those with a grid of their own in the baked files.
const inBake = () => namesIn(F().baked?.lightning).filter(k => !mergedInBake().includes(k));
// For the engine and for Blender and Maya. The first draws the effects, the others need them baked.
export const effectsFor = final => hasEffects() ? { settings: settings(!final), frames: `${T().start}-${Math.max(T().start, T().end)}`, fps: T().fps, baked: inBake() } : undefined;
// Of volumes that the person chose, only the names of the grids are known.
export const effectsChanged = () => hasEffects() && !!F().baked?.path && (F().baked.own ? KINDS.some(k => used(k).some(n => !F().baked.grids?.includes(prefix(k, n)) && !mergedInBake().includes(prefix(k, n)))) : (F().baked.lightning || "") !== effectsKey());

// ---------- the stack ----------
const take = (kind, n) => own(kind, n).map(k => [k.slice(prefix(kind, n).length), F().settings[k], structuredClone(C()[k])]);
const drop = (kind, n) => { for (const k of own(kind, n)) { delete F().settings[k]; delete C()[k]; } };
const place = (kind, n, list) => {
  drop(kind, n);
  for (const [k, v, curve] of list) { F().settings[prefix(kind, n) + k] = v; if (curve) C()[prefix(kind, n) + k] = curve; }
  if (n > 1 && !own(kind, n).length) F().settings[prefix(kind, n)] = false;
};
const swap = (kind, a, b) => edit(null, () => { const x = take(kind, a), y = take(kind, b); place(kind, a, y); place(kind, b, x); syncCurves(); }, true);
const remove = (kind, n) => edit(null, () => { const last = effects(kind).length; for (let i = n; i < last; i++) place(kind, i, take(kind, i + 1)); drop(kind, last); syncCurves(); }, true);
// A copy, or a new one. It gets another arrangement, so that it doesn't lie on the first.
function add(kind, from) {
  const n = !from && effects(kind).length === 1 && !own(kind, 1).length ? 1 : effects(kind).length + 1;
  edit(null, () => {
    if (n > 1) { place(kind, n, from ? take(kind, from) : []); put(of(kind, n, "seed"), Math.max(...effects(kind).map(i => +get(of(kind, i, "seed")))) + 1); }
    put(prefix(kind, n), true); syncCurves();
  }, true);
  emit("open-panel", effectTitle(kind, n)); emit("show-volume");
}
export const effectAdd = () => h("div", { class: "addeffects" }, KINDS.map(kind => h("button", { type: "button", class: "addeffect", title: { lightning: "Adds flashes and bolts, with their own frames, color and settings.", drip: "Lets the fractal melt and drip, with its own frames and settings.", smoke: "Lets smoke rise from the surface, with its own frames and settings." }[kind], onclick: () => add(kind) }, "+ " + EFFECTS[kind].title)));
export const effectPanels = defaults => KINDS.flatMap(kind => defaults ? [panel(kind, 1, true)] : effects(kind).map(n => panel(kind, n)));

const part = (kind, n) => /^\s*(-?\d+)\s*(?:-|\.\.)\s*(-?\d+)\s*$/.exec(get(of(kind, n, "frames")) || "")?.slice(1).map(Number);
// The panel of one effect. defaults: for the settings window, without the parts that need a project.
function panel(kind, n, defaults) {
  const name = key => of(kind, n, key), P = key => ({ names: "settings." + name(key), about: SPEC[name(key)]?.help, get: () => get(name(key)), set: v => edit("p" + name(key), () => put(name(key), v)) });
  const row = channelRow(defaults), value = (key, more) => row(name(key), more), on = () => !!get(prefix(kind, n));
  const scene = () => [T().start, Math.max(T().start, T().end)], range = () => part(kind, n) || scene(), still = () => T().end <= T().start;
  const end = i => ({ names: "settings." + name("frames"), get: () => range()[i], set: v => edit("p" + name("frames"), () => { const r = [...range()]; r[i] = v; if (r[1] < r[0]) r[1 - i] = v; put(name("frames"), r.join("-")); }) });
  const tint = (label, more) => color({ label, ...more, ...P("color"), get: () => String(get(name("color"))).trim().split(/[\s,]+/).map(Number), set: v => edit("p" + name("color"), () => put(name("color"), v.map(x => +x.toFixed(4)).join(" "))) });
  const when = [
    !defaults && buttons([{ label: "Use 120 frames", do: () => edit(null, () => { T().end = T().start + 119; }) }], { when: still }),
    !defaults && check({ label: "Only in a part", when: () => !still() || !!part(kind, n), names: "settings." + name("frames"), get: () => !!part(kind, n), set: v => edit(null, () => put(name("frames"), v ? scene().join("-") : "")) }),
    !defaults && number({ label: "From frame", slider: false, late: true, step: 1, whole: true, when: () => !!part(kind, n), ...end(0) }),
    !defaults && number({ label: "To frame", slider: false, late: true, step: 1, whole: true, when: () => !!part(kind, n), ...end(1) }),
    !defaults && kind === "drip" && number({ label: "Eases in and out", none: 0, some: 12, unit: "frames", min: 0, max: 120, step: 1, hardMax: 10000, hint: "Frames over which the dripping swells at the start and dries up at the end. More are smoother; off starts and stops at once.", when: () => !!part(kind, n), ...P("ease") }),
    !defaults && note("This part lies outside the frames of the scene, so nothing is seen of it.", { how: "warn", when: () => !!part(kind, n) && (range()[0] > scene()[1] || range()[1] < scene()[0]) }),
  ];
  // Where it comes from: anywhere, or where weights are painted on the fractal.
  const groups = () => weightGroups().map(g => g.name), from = () => get(name("weights")) || "", painted = () => !!from();
  const source = defaults ? [] : [
    select({ label: "Comes from", options: () => [["", "Everywhere"], ...groups().map(g => [g, "Weights: " + g]), ...(painted() && !groups().includes(from()) ? [[from(), from() + " (missing)"]] : [])], ...P("weights") }),
    check({ label: "Where nothing is painted", when: painted, ...P("weights_invert") }),
    note("These weights don't exist any more, so choose others.", { how: "warn", when: () => painted() && !groups().includes(from()) }),
    buttons([{ label: "Paint weights…", do: () => emit("paint", { effect: name("weights") }) }]),
  ];
  const rows = {
    lightning() {
      const bolt = () => get(name("shape")) !== "point", unbolt = () => !bolt(), length = () => range()[1] - range()[0] + 1;
      const total = () => Math.max(1, Math.round(+get(name("rate")) * length()));
      return [
        !defaults && note(() => `${Number.isFinite(total()) ? `${total()} flash${total() === 1 ? "" : "es"}` : "Flashes"} in ${length()} frame${length() > 1 ? "s" : ""}.${still() ? " Give the scene more frames to see them move." : " Press Space to see them."}`),
        ...when, ...source,
        select({ label: "Kind of flash", options: [["bolt", "Bolts"], ["point", "Points"], ["both", "Both"]], ...P("shape") }),
        value("min"), value("max"), tint("Light color"), value("rate"), value("linger"),
        value("point_size", { off: () => get(name("shape")) === "bolt" }),
        ...["breaks", "branches", "straightness", "length", "growth", "width", "taper"].map(k => value(k, { off: unbolt })),
        check({ label: "Hidden in the fractal", ...P("hidden") }), value("inset", { off: () => !get(name("hidden")) }),
        value("flicker"), value("area", { off: painted }), value("hollow", { off: painted }),
        number({ label: "Arrangement of flashes", min: 1, slider: false, step: 1, whole: true, hardMax: 1e6, ...P("seed") }),
        number({ label: "Detail of the flashes", min: 32, max: 512, step: 16, whole: true, hardMax: 1024, unit: "voxels", adv: true, ...P("detail") }),
      ];
    },
    drip: () => [
      !defaults && note("Give the scene more frames to see it drip.", { when: still }), !defaults && note("Press Space to see it drip.", { when: () => !still() && on() }),
      ...when, ...source,
      select({ label: "Drips towards", options: [["-z", "Down"], ["+z", "Up"], ["-x", "Left (−X)"], ["+x", "Right (+X)"], ["-y", "Front (−Y)"], ["+y", "Back (+Y)"]], ...P("axis") }),
      value("points"), value("spread", { off: painted }), ...["run", "size", "vary", "every", "stream", "speed", "gravity", "dissolve", "rough", "grain", "extend", "wobble", "density"].map(k => value(k)),
      number({ label: "Arrangement of drops", min: 1, slider: false, step: 1, whole: true, hardMax: 1e6, ...P("seed") }),
      number({ label: "Detail of the drops", min: 32, max: 1024, step: 16, whole: true, hardMax: 1024, unit: "voxels", adv: true, ...P("detail") }),
    ],
    smoke: () => [
      !defaults && note("Give the scene more frames to see it move.", { when: still }), !defaults && note("Press Space to see it move.", { when: () => !still() && on() }),
      ...when, ...source,
      ...["sources", "size", "amount"].map(k => value(k)), tint("Smoke color", { when: () => !merges() }), note("It takes the colors of the fractal, because it is merged into it.", { when: merges }),
      ...["speed", "rise", "growth", "dissolve", "extend", "noise", "grain"].map(k => value(k)),
      number({ label: "Arrangement of smoke", min: 1, slider: false, step: 1, whole: true, hardMax: 1e6, ...P("seed") }),
      number({ label: "Detail of the smoke", min: 32, max: 384, step: 16, whole: true, hardMax: 512, unit: "voxels", adv: true, ...P("detail") }),
    ],
  };
  return new Panel(effectTitle(kind, n), [
    ...rows[kind](),
    !defaults && note("Blender and Maya get the effects with a bake. The fractal has to be animated for that, so that every frame gets a file.", { when: () => on() && !isAnim() && !still() }),
    !defaults && buttons([{ label: "Animate the fractal", do: () => edit(null, () => setAnimated(true)) }], { when: () => on() && !isAnim() && !still() }),
    !defaults && note("The effects changed since the bake. This app shows the new ones. Bake again to have them in Blender and Maya too.", { how: "warn", when: () => on() && effectsChanged() }),
  ], {
    open: false, key: EFFECTS[kind].title, about: defaults ? null : () => part(kind, n) ? part(kind, n).join("–") : "",
    toggle: { get: on, set: v => { edit(null, () => { put(prefix(kind, n), v || (n > 1 ? false : "")); syncCurves(); }, true); if (v && !defaults) emit("show-volume"); } },
    tools: defaults || (n === 1 && effects(kind).length === 1) ? [] : [
      ["▲", "Moves this effect up", () => swap(kind, n, n - 1), () => n > 1], ["▼", "Moves this effect down", () => swap(kind, n, n + 1), () => n < effects(kind).length],
      ["⧉", "Adds a copy of this effect", () => add(kind, n), () => effects(kind).length < MOST], ["✕", "Removes this effect", () => remove(kind, n)]],
  });
}
