// The in-house effects and those of their settings that can move, like the values in channels.js.
// limits: what the engine accepts. off: the value that switches a setting off, first: what it starts with.
const LINES = ["#7dff5a", "#7fd6ff", "#ffbf80", "#c9a0ff", "#ff7f66", "#f0d264", "#5fd0c5", "#e879c6", "#9db2ff", "#d7b98e", "#a5e07a", "#ff9b9b", "#8fb8b0", "#6d8bff", "#ecd9dd", "#ffa24d"];
export const EFFECTS = {
  lightning: { title: "Lightning", values: {
    min: { label: "Weakest flash", min: 0, max: 200, step: 1, limits: [0, 10000] },
    max: { label: "Strongest flash", min: 0, max: 200, step: 1, limits: [0, 10000] },
    rate: { label: "Flashes per frame", min: 0, max: 3, step: 0.05, limits: [0, 100] },
    linger: { label: "Lingers for", unit: "frames", min: 1, max: 48, step: 1, limits: [0, 10000] },
    point_size: { label: "Size of a point", min: 0.01, max: 0.5, step: 0.01, limits: [0.001, 1] },
    breaks: { label: "Breaks", min: 1, max: 40, step: 1, limits: [1, 200] },
    branches: { label: "Branches", min: 0, max: 20, step: 1, limits: [0, 60] },
    straightness: { label: "Straightness", min: 0, max: 1, step: 0.01, limits: [0, 1] },
    length: { label: "Bolt length", min: 0.05, max: 2, step: 0.01, limits: [0.01, 5] },
    growth: { label: "Growth speed", unit: "per frame", min: 0.01, max: 2, step: 0.01, limits: [0.001, 100] },
    width: { label: "Bolt thickness", min: 0.001, max: 0.05, step: 0.001, limits: [0.0005, 0.2] },
    taper: { label: "Taper", min: 0, max: 1, step: 0.01, limits: [0, 1] },
    inset: { label: "Bounds inset", min: 0, max: 0.2, step: 0.005, limits: [0, 0.5] },
    flicker: { label: "Flicker", min: 0, max: 1, step: 0.01, limits: [0, 1], adv: true, off: "0", first: "0.3" },
    area: { label: "Reaches out to", min: 0, max: 1.5, step: 0.01, limits: [0, 3], adv: true },
    hollow: { label: "Keep the middle free", min: 0, max: 1, step: 0.01, limits: [0, 1], adv: true, off: "0", first: "0.7" },
  } },
  drip: { title: "Drip", values: {
    points: { label: "Drip points", min: 1, max: 80, step: 1, limits: [0, 500], hint: "How many places the fractal drips from. One gives a single large drip, many give a fine curtain." },
    spread: { label: "Spread out", min: 0, max: 1, step: 0.01, limits: [0, 1], hint: "0 lets everything run down to the lowest point and drip from there. 1 drips from everywhere on that side." },
    run: { label: "Runs along the surface", min: 0, max: 1, step: 0.01, limits: [0, 3], off: "0", first: "0.2", hint: "How far the liquid flows down over the fractal before it falls. 1 is the volume's longest side. From painted weights it flows until it hangs over." },
    size: { label: "Drop size", min: 0.01, max: 0.4, step: 0.005, limits: [0.002, 1], hint: "Width of a drop. 1 is as wide as the whole volume." },
    vary: { label: "Smaller drops", min: 0, max: 0.95, step: 0.01, limits: [0, 0.95], adv: true, off: "0", first: "0.5", hint: "How much smaller some of the drops are. Off makes them all the same size." },
    every: { label: "A drop every", unit: "frames", min: 2, max: 100, step: 1, limits: [0.5, 10000], hint: "How often each place lets go of a drop. Fewer frames mean more drops." },
    stream: { label: "Drops to stream", min: 0, max: 1, step: 0.01, limits: [0, 1], hint: "0 gives single drops, 1 an unbroken stream. Between them the drops draw longer and longer threads." },
    speed: { label: "Falling speed", unit: "per frame", min: 0, max: 0.05, step: 0.0005, limits: [0, 1], hint: "How far a drop comes in a frame when it leaves. 1 is the volume's longest side." },
    gravity: { label: "Gets faster by", unit: "per frame", min: 0, max: 0.005, step: 0.0001, limits: [0, 0.1], hint: "How much speed a drop gains in every frame, as if by gravity. 0 lets it sink evenly." },
    dissolve: { label: "Dissolves by", unit: "per frame", min: 0, max: 0.1, step: 0.001, limits: [0, 1], off: "0", first: "0.012", hint: "The part of a drop that turns into air in every frame: 0.02 means gone after 50 frames. Off never dissolves them." },
    extend: { label: "Longer box", min: 0, max: 3, step: 0.05, limits: [0, 10], hint: "Makes room for the drops on the side they fall to. 1 adds the volume's longest side once more. Drops fade before its end." },
    rough: { label: "Rough surface", min: 0, max: 1, step: 0.01, limits: [0, 1], off: "0", first: "0.45", hint: "Bumps on the drops, so that they look like the fractal they come from. Off makes them smooth." },
    grain: { label: "Size of the bumps", min: 0.1, max: 2, step: 0.05, limits: [0.05, 4], adv: true, hint: "How large the largest bumps are, in widths of a drop. There are finer ones on them." },
    wobble: { label: "Winding way", min: 0, max: 1, step: 0.01, limits: [0, 3], adv: true, off: "0", first: "0.3", hint: "How much the way down bends from side to side. Off lets the drops fall straight." },
    density: { label: "Thickness of the drops", min: 0, max: 3, step: 0.05, limits: [0, 100], adv: true, hint: "How dense the drops are. 1 is as dense as the fractal itself." },
  } },
  smoke: { title: "Smoke", values: {
    sources: { label: "Smoke sources", min: 1, max: 400, step: 1, limits: [0, 2000], hint: "How many places on the surface give off smoke. Many together cover the whole fractal." },
    size: { label: "Size of a source", min: 0.01, max: 0.3, step: 0.005, limits: [0.005, 1], hint: "How wide the smoke is where it leaves the surface. 1 is as wide as the whole volume." },
    amount: { label: "Amount of smoke", min: 0, max: 5, step: 0.05, limits: [0, 100], hint: "How thick the smoke is. 0 shows none." },
    speed: { label: "Smoke speed", unit: "per frame", min: 0, max: 0.05, step: 0.0005, limits: [0, 1], hint: "How far the smoke comes in a frame when it leaves, straight out of the surface. The air slows it down." },
    rise: { label: "Also rises", min: 0, max: 3, step: 0.05, limits: [0, 10], off: "0", first: "0.4", hint: "How much the smoke also goes upwards, like warm air. Off lets it go only straight out of the surface." },
    growth: { label: "Widens", min: 0, max: 3, step: 0.05, limits: [0, 20], hint: "How much wider the smoke gets on its way. It also gets thinner." },
    dissolve: { label: "Smoke dissolves by", unit: "per frame", min: 0.005, max: 0.3, step: 0.005, limits: [0.002, 1], hint: "About the part that is lost in every frame. Low values give long plumes and take longer to calculate." },
    extend: { label: "Larger box", min: 0, max: 2, step: 0.05, limits: [0, 5], hint: "Makes room for the smoke on every side. 1 is the volume's longest side. The smoke fades before the end." },
    noise: { label: "Torn wisps", min: 0, max: 1, step: 0.01, limits: [0, 1], off: "0", first: "0.6", hint: "How torn and winding the wisps are. Off gives smooth smoke." },
    grain: { label: "Size of the wisps", min: 0.02, max: 0.5, step: 0.01, limits: [0.01, 2], adv: true, hint: "How large the threads and gaps in the smoke are." },
  } },
};
for (const e of Object.values(EFFECTS)) Object.values(e.values).forEach((v, i) => { v.color = LINES[i % LINES.length]; });
export const MOST = 12;  // of each kind
export const prefix = (kind, n) => kind + (n > 1 ? n : "");
const NAME = /^(lightning|drip|smoke)([2-9]|1[0-2])?(?:_(\w+))?$/;
// "drip2_size" is { kind: "drip", n: 2, key: "size" }; null for anything else.
export function effectOf(name) { const m = NAME.exec(name); return m && { kind: m[1], n: +(m[2] || 1), key: m[3] || "" }; }
export const isEffect = name => !!effectOf(name);
export const effectTitle = (kind, n) => EFFECTS[kind].title + (n > 1 ? " " + n : "");
