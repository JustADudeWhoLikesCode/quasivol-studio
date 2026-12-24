// Ready-made materials: node graphs to start from. `needs` are the grids they color by,
// beside density; picking one for the fractal also ticks them for the bake.
const math = (op, b) => ({ values: { a: [0.5], b: [b], c: [0.5] }, options: { op, clamp: "Off" } });
const range = (a, b) => ({ values: { value: [1], a: [a], b: [b], c: [0], d: [1], steps: [4] }, options: { mode: "Linear", clamp: "On" } });
const ramp = (...stops) => ({ values: { fac: [0.5] }, options: {}, ramp: { mode: "Linear", stops: stops.map(([position, ...c]) => ({ position, color: [...c, 1] })) } });
const body = v => ({ values: { color: [0.8, 0.8, 0.8], density: [1], anisotropy: [0], absorption: [0, 0, 0], strength: [0], emission: [1, 1, 1], blackbody: [0], tint: [1, 1, 1], temperature: [1000], ...v }, options: { glow: "Follows density" } });

// density: how opaque. extra: more nodes as [id, type, x, y, settings]; links as "from.output > to.input".
function graph(density, look, extra = [], links = []) {
  const nodes = [[1, "output", 860, 120, {}], [2, "principled", 560, 80, body(look)], [3, "grid", 20, 100, { options: { grid: "density" } }], [4, "math", 290, 100, math("Multiply", density)], ...extra];
  const all = ["3.value > 4.a", "4.value > 2.density", ...(links.some(l => l.endsWith("> 1.volume")) ? [] : ["2.shader > 1.volume"]), ...links];
  return {
    nodes: nodes.map(([id, type, x, y, s]) => ({ id, type, x, y, values: {}, options: {}, muted: false, ...structuredClone(s) })),
    links: all.map(l => { const [, from, output, to, input] = /^(\d+)\.(\w+) > (\d+)\.(\w+)$/.exec(l); return { from: +from, output, to: +to, input }; }),
  };
}
// Colors by the pattern in the “trap” grid.
const byOrbit = (density, look, stops, from = 0.3, to = 1.1, target = "color") => graph(density, look,
  [[5, "grid", -260, 330, { options: { grid: "trap" } }], [6, "maprange", 20, 330, range(from, to)], [7, "ramp", 270, 330, ramp(...stops)]], ["5.value > 6.value", "6.value > 7.fac", `7.color > 2.${target}`]);

function halo() {
  const g = graph(50, { color: [.25, .28, .4] },
    [[5, "grid", 20, 380, { options: { grid: "glow" } }], [6, "math", 290, 380, math("Multiply", 2.5)], [7, "emission", 560, 460, { values: { color: [1, .35, .08], strength: [1] } }], [8, "addshader", 800, 200, {}]],
    ["5.value > 6.a", "6.value > 7.strength", "2.shader > 8.a", "7.shader > 8.b", "8.shader > 1.volume"]);
  g.nodes.find(n => n.id === 1).x = 1000;
  return g;
}

// Which of them a graph is, as long as nothing was changed; moving nodes around doesn't count.
const sorted = v => Array.isArray(v) ? v.map(sorted) : v && typeof v === "object" ? Object.fromEntries(Object.keys(v).sort().map(k => [k, sorted(v[k])])) : typeof v === "number" ? +v.toFixed(4) : v;
const shape = g => JSON.stringify(sorted({ n: (g?.nodes || []).map(({ x, y, ...n }) => n).sort((a, b) => a.id - b.id), l: (g?.links || []).map(l => `${l.from}.${l.output}>${l.to}.${l.input}`).sort() }));
let shapes = null;
export function materialOf(g) {
  shapes ||= MATERIALS.map(m => [shape(m.make()), m.id]);
  const s = shape(g); return shapes.find(m => m[0] === s)?.[1] || "";
}
export const MATERIALS = [
  { id: "plain", name: "Plain cloud", needs: [], make: () => graph(40, {}) },
  { id: "orbit", name: "Sunset colors", needs: ["trap"], make: () => byOrbit(70, {}, [[0, .03, .08, .22], [.35, .1, .45, .6], [.65, .95, .7, .35], [1, .85, .2, .08]]) },
  { id: "cherry", name: "Cherry cream", needs: ["trap"], make: () => byOrbit(70, {}, [[0, .35, .005, .02], [.4, .75, .03, .08], [.7, .95, .5, .5], [1, .98, .9, .85]]) },
  { id: "forest", name: "Moss and gold", needs: ["trap"], make: () => byOrbit(70, {}, [[0, .02, .09, .04], [.45, .12, .35, .1], [.75, .75, .6, .12], [1, .98, .88, .55]]) },
  { id: "embers", name: "Embers", needs: ["trap"], make: () => byOrbit(60, { color: [.06, .05, .05], strength: [6] }, [[0, 1, .55, .12], [.25, .9, .12, .01], [.5, .08, .003, 0], [1, 0, 0, 0]], 0.3, 1.0, "emission") },
  { id: "halo", name: "Glowing halo", needs: ["glow"], make: halo },
  { id: "ice", name: "Ice", needs: [], make: () => graph(16, { color: [.5, .82, .99], anisotropy: [.3], absorption: [.3, .72, 1] }) },
  { id: "smoke", name: "Dark smoke", needs: [], make: () => graph(12, { color: [.22, .21, .2], anisotropy: [.2] }) },
];
