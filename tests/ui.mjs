// Checks of the page's own calculations, with Node.
//   node tests/ui.mjs              the checks that need nothing else
//   node tests/ui.mjs values       reads [[formula, frame, start, end, fps], ...] and prints the values
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { fileURLToPath, pathToFileURL } from "node:url";
const ui = path.join(path.dirname(fileURLToPath(import.meta.url)), "..", "ui");
const load = f => import(pathToFileURL(path.join(ui, f)));
const { compile, curveFrom, curveText, calcHandles, bakeCurve, retime } = await load("curves.js");

if (process.argv[2] === "values") {
  const jobs = JSON.parse(fs.readFileSync(0, "utf8"));
  console.log(JSON.stringify(jobs.map(([text, frame, start, end, fps]) => {
    const c = compile(text);
    return c.error ? c.error : c.fn({ frame, start, end, fps, t: end > start ? (frame - start) / (end - start) : 0, time: (frame - start) / fps });
  })));
  process.exit(0);
}
let failed = 0;
const check = (name, ok, more = "") => { if (process.argv[2] === "shortcuts") return; if (!ok) { failed++; console.log("FAILED  " + name + "  " + more); } };

// ---- every file can be read at all, and every imported name exists
const files = fs.readdirSync(ui).filter(f => f.endsWith(".js")), names = {};
for (const f of files) {
  const r = spawnSync(process.execPath, ["--check", "--input-type=module"], { input: fs.readFileSync(path.join(ui, f)), encoding: "utf8" });
  check("syntax", r.status === 0, `${f}: ${r.stderr.split("\n").slice(0, 5).join(" ")}`);
}
for (const f of files) {
  const s = fs.readFileSync(path.join(ui, f), "utf8"), e = names[f] = new Set();
  for (const m of s.matchAll(/export (?:async )?(?:function|class) (\w+)/g)) e.add(m[1]);
  for (const m of s.matchAll(/export (?:const|let) (.*)/g)) { e.add(/^[\w$]+/.exec(m[1])[0]); for (const n of m[1].matchAll(/, ([\w$]+) = /g)) e.add(n[1]); }
  for (const m of s.matchAll(/export \{([^}]*)\}/g)) for (const n of m[1].split(",")) if (n.trim()) e.add(n.trim().split(" as ").pop());
}
for (const f of files) for (const m of fs.readFileSync(path.join(ui, f), "utf8").matchAll(/import \{([^}]*)\} from "\.\/(\w+\.js)"/g))
  for (const n of m[1].split(",")) check("import", names[m[2]]?.has(n.trim().split(" as ")[0]), `${n.trim()} in ${f}, from ${m[2]}`);

// ---- and none is used without importing it
const everything = new Set(files.flatMap(f => [...names[f]]));
for (const f of files) {
  const src = fs.readFileSync(path.join(ui, f), "utf8"), mine = new Set([...src.matchAll(/import \{([^}]*)\}/g)].flatMap(m => m[1].split(",").map(n => n.trim().split(" as ").pop())));
  const code = src.replace(/import \{[^;]*;/g, "").replace(/\/\/.*$/gm, "").replace(/`(?:[^`\\]|\\.)*`/g, t => (t.match(/\$\{[^}]*\}/g) || []).join(" ")).replace(/"(?:[^"\\\n]|\\.)*"|'(?:[^'\\\n]|\\.)*'/g, '""');
  for (const n of everything) {
    if (n.length < 2 || mine.has(n) || names[f].has(n)) continue;
    const used = new RegExp(`(?<![\\w$.<\/])${n}(?![\\w$]|\\s*:(?!:)| \\w+\\()`), declared = new RegExp(`(?:function\\*?|class|const|let|var)\\s+${n}\\b|[,{(\\[]\\s*${n}\\s*(?:=(?!=)|[,)}\\]][^;]*=>)|\\b${n}\\s*=>|(?:const|let) [^;\\n]*\\b${n}\\b(?!\\()[^;\\n]*=|\\([^()]*\\b${n}\\b[^()]*\\)\\s*\\{|^\\s+${n}\\([^)]*\\) \\{`, "m");
    if (used.test(code) && !declared.test(code)) check("used but not imported", false, `${n} in ${f}`);
  }
}

// ---- shortcuts: none twice in the same place, and each has its command
const table = [...fs.readFileSync(path.join(ui, "shortcuts.js"), "utf8").matchAll(/^ {2}\["(app|timeline|graph|view|nodes|code)", "([\w.]+)", "([^"]*)"((?:, "(?:[^"\\]|\\.)*")*)\],$/gm)].map(m => ({ area: m[1], id: m[2], label: m[3], keys: [...m[4].matchAll(/"((?:[^"\\]|\\.)*)"/g)].map(k => k[1]) }));
check("shortcut table", table.length > 90, String(table.length));
// ---- the list of shortcuts in the documents is made from the table: node tests/ui.mjs shortcuts > docs/SHORTCUTS.md
{
  const AREAS = [["app", "Everywhere"], ["timeline", "Timeline"], ["graph", "Graph editor"], ["view", "Scene view"], ["nodes", "Material nodes"], ["code", "Code"]];
  const show = k => "`" + k.replace("Mod", "Ctrl/⌘").replace("Alt", "Alt/⌥").replace("\\\\", "\\").replace(/\+(?=.)/g, " + ") + "`";
  const text = "# Keyboard shortcuts\n\nAll of them can be changed under Edit > Settings > Keyboard. The lists for the timeline, the graph editor, the scene\nview, the material nodes and the code work while the pointer is over that part of the window. `Ctrl/⌘` is Command on a Mac and Ctrl\nelsewhere; `Alt/⌥` is Option on a Mac.\n"
    + AREAS.map(([id, name]) => `\n## ${name}\n\n| Keys | What it does |\n| --- | --- |\n` + table.filter(c => c.area === id).map(c => `| ${c.keys.map(show).join(" or ").replaceAll("|", "\\|")} | ${c.label.replace("…", "")} |\n`).join("")).join("");
  if (process.argv[2] === "shortcuts") { process.stdout.write(text); process.exit(0); }
  const file = path.join(ui, "../docs/SHORTCUTS.md");
  check("docs/SHORTCUTS.md is current", fs.existsSync(file) && fs.readFileSync(file, "utf8").replaceAll("\r", "") === text, "make it with: node tests/ui.mjs shortcuts > docs/SHORTCUTS.md");
}
const all = files.map(f => fs.readFileSync(path.join(ui, f), "utf8")).join("\n");
for (const a of ["app", "timeline", "graph", "view", "nodes", "code"]) {
  const seen = new Map();
  for (const c of table.filter(c => c.area === a)) for (const k of c.keys) { check("shortcut used twice", !seen.has(k), `${a} ${k}: ${seen.get(k)}, ${c.id}`); seen.set(k, c.id); }
}
// ---- every setting, button, command and choice has a description
{
  const { HINTS, PANEL_HINTS, COMMAND_HINTS, PARTS, CHOICES, NODE_HINTS } = await load("hints.js"), html = fs.readFileSync(path.join(ui, "index.html"), "utf8");
  for (const f of files.filter(f => /^(page_\w+|settings|channels|effects|effect_values)\.js$/.test(f))) for (const line of fs.readFileSync(path.join(ui, f), "utf8").split("\n"))
    for (const m of line.matchAll(/\{ label: "([^"]+)"/g)) check("description", HINTS[m[1]] || Object.keys(HINTS).some(k => k.endsWith("/" + m[1])) || /\bhint: |\.\.\.P\(/.test(line), `${m[1]} in ${f}`);
  for (const f of files) for (const m of fs.readFileSync(path.join(ui, f), "utf8").matchAll(/(?:new Panel|named)\((?:\w+ \? "([^"]+)" : )?"([^"]+)"/g)) for (const t of [m[1], m[2]]) if (t) check("description of a panel", PANEL_HINTS[t], `${t} in ${f}`);
  for (const c of table) check("description of a command", COMMAND_HINTS[`${c.area}:${c.id}`], `${c.area}:${c.id}`);
  for (const k of Object.keys(COMMAND_HINTS)) check("description without its command", table.some(c => `${c.area}:${c.id}` === k), k);
  for (const k of Object.keys(PARTS)) check("description of a part that is gone", html.includes(`id="${k}"`), k);
  for (const k of Object.keys(CHOICES)) { const [id, v] = k.split("/"); check("description of a choice that is gone", html.includes(`id="${id}"`) && (html.includes(`data-v="${v}"`) || html.includes(`data-page="${v}"`)), k); }
  for (const t of [...Object.values(PARTS), ...Object.values(CHOICES)]) if (/^(app|timeline|graph|view|nodes|code):/.test(t)) check("description refers to a command", COMMAND_HINTS[t], t);
  check("tabs in the order of the work", [...html.matchAll(/data-page="(\w+)"/g)].map(m => m[1]).join() === "fractal,code,bake,scene,shading,render,config");
  // Short enough to read while hovering: 25 words, and a little room.
  const long = t => typeof t === "string" && t.split(/\s+/).length > 27;
  for (const [k, t] of [HINTS, PANEL_HINTS, COMMAND_HINTS, PARTS, CHOICES, NODE_HINTS].flatMap(Object.entries)) check("description is short", !long(t), k);
  for (const f of files) for (const m of fs.readFileSync(path.join(ui, f), "utf8").matchAll(/\bhint: "([^"]+)"/g)) check("description is short", !long(m[1]), `${m[1].slice(0, 40)}… in ${f}`);
  check("node descriptions", Object.keys(NODE_HINTS).length > 8);
}
// ---- the edit overlay: what an edit changed, in words
{
  const { describe, learn, QUICK, KNOWN, words: plainly } = await load("changes.js"), { diff } = await load("history.js");
  const doc = { fractal: { settings: { power: "8", julia: "off" }, curves: { phi_phase: { keys: [{ id: 1, f: 1, v: 0, mode: "bezier", s: true }], extend: "hold" } }, animated: true }, scene: {
    volumes: [{ id: "fractal", name: "Fractal", visible: true, transform: { position: [0, 0, 0], rotation: [0, 0, 0], scale: [1, 1, 1] }, keys: [],
      graph: { nodes: [{ id: 2, type: "principled", x: 0, y: 0, values: { strength: [0], color: [1, 1, 1] }, options: {} }, { id: 4, type: "math", x: 0, y: 0, values: { b: [40] }, options: { op: "Multiply" } }], links: [{ from: 4, output: "value", to: 2, input: "density" }] } }],
    lights: [{ id: "l1", name: "Lamp", power: 100, color: [1, 1, 1] }], output: { exposure: 0, view: "agx" }, timeline: { start: 1, end: 9 } } };
  learn({ names: "output.view", label: "Color look", options: [["agx", "AgX"], ["raw", "Raw"]] }); learn({ names: "lights.color", label: "Color", isColor: true });
  const c = { channels: { power: { label: "Power" }, phi_phase: { label: "Twist", unit: "°" } }, spec: { power: { default: "8" }, julia: { type: "bool", default: "off" }, resolution: { default: "512" }, grids: { default: "density" }, padding: { default: "3" } }, inNodes: false, grids: { trap: "color pattern (trap)" }, modes: m => m, material: () => "",
    nodes: { principled: { title: "Principled Volume", inputs: [{ key: "strength", label: "Emission Strength", type: "number" }] }, math: { title: "Math", inputs: [{ key: "b", label: "Value", type: "number" }] } }, hex: v => "#" + v.map(x => Math.round(x * 15).toString(16)).join("") };
  const says = (change, more = {}) => { const next = structuredClone(doc); change(next.fractal, next.scene); return describe(diff(doc, next), { ...c, doc: next, ...more }).map(l => [l.where, l.name, l.note || `${l.from} > ${l.to}`].join(" | ")).join(" & "); };
  const V = s => s.volumes[0], words = [
    [f => { f.settings.power = "6.5"; }, "Fractal | Power | 8 > 6.5"], [f => { f.settings.julia = true; }, "Fractal | Fractal | Mandelbulb > Julia set"], [f => { f.settings.resolution = 1024; }, "Bake | Resolution | 512 > 1024"], [f => { f.settings.grids = "density,trap"; }, "Bake | What to store | density > density, color pattern (trap)"], [f => { f.settings.padding = 4; }, "Bake | Empty border | 3 > 4"],
    [f => { f.curves.phi_phase.keys[0].v = 45; f.settings.phi_phase = "45"; }, "Graph editor | Twist, keyframe at 1 | value 0 → 45"], [f => { f.curves.phi_phase.keys.push({ id: 2, f: 7, v: 1 }); }, "Graph editor | Twist | 1 keyframe added at frame 7"], [f => { f.curves.phi_phase.keys[0].s = false; }, ""],
    [(f, s) => { V(s).transform.position = [1, 0, 0.5]; }, "Fractal | Position | 0, 0, 0 > 1, 0, 0.5"], [(f, s) => { V(s).visible = false; }, "Fractal | Shown | on > off"], [(f, s) => { s.lights[0].color = [1, 0, 0]; }, "Lamp | Color | #fff > #f00"], [(f, s) => { s.lights.pop(); }, "Scene | Lamp | light removed"],
    [(f, s) => { s.output.view = "raw"; }, "Look | Color look | AgX > Raw"], [(f, s) => { s.timeline.end = 48; }, "Scene Config | Last frame | 9 > 48"],
    [(f, s) => { V(s).graph.nodes[0].values.strength = [3]; }, "Fractal | Own light | 0 > 3"], [(f, s) => { V(s).graph.nodes[1].values.b = [70]; }, "Fractal | Density | 40 > 70"], [(f, s) => { V(s).graph.nodes[0].x = 9; V(s).graph.nodes[0].y = 3; }, "Fractal | Principled Volume | moved"], [(f, s) => { V(s).graph.links = []; }, "Fractal | Material | connection removed"],
    [(f, s) => { V(s).graph.nodes[0].values = {}; V(s).graph.nodes[1].muted = true; }, null], [(f, s) => { s.volumes = []; f.curves = {}; delete f.settings.power; }, null],
  ];
  // Lightning effects: a whole one is one line, a single value is told as usual.
  const L = { lightning: true, lightning_rate: "2" }, L2 = { ...L, lightning2: true, lightning2_seed: "2" };
  const from = (a, b) => describe(diff({ fractal: { settings: a } }, { fractal: { settings: b } }), c).map(l => `${l.name} | ${l.note || `${l.from} > ${l.to}`}`).join(" & ");
  check("effect added", from(L, L2) === "Lightning | effect 2 added", from(L, L2)); check("effect removed", from(L2, L) === "Lightning | effect removed", from(L2, L));
  check("effects reordered", from({ ...L2, lightning2_rate: "5" }, { ...L2, lightning_rate: "5", lightning2_rate: "2" }) === "Lightning | order of the effects changed");
  check("effect off", from(L2, { ...L2, lightning2: false }) === "Lightning 2 | on > off", from(L2, { ...L2, lightning2: false }));
  for (const [change, want] of words) { const got = says(change); check("edit in words", want === null ? got.length > 0 : got === want, `${got}  instead of  ${want}`); }
  check("node by its own name", says((f, s) => { V(s).graph.nodes[0].values.strength = [3]; }, { inNodes: true }) === "Fractal | Principled Volume, emission strength | 0 > 3");
  const panel = fs.readFileSync(path.join(ui, "page_render.js"), "utf8");
  // Every setting is called the same in the overlay as in its panel.
  const same = (section, key, label) => check("name in the overlay", (KNOWN[`${section}.${key}`]?.label || KNOWN[key]?.label || plainly(key)) === label, `${section}.${key}: ${label}`);
  for (const part of fs.readFileSync(path.join(ui, "page_scene.js"), "utf8").split("field(").slice(1)) { const section = /names: "(\w+)\." \+ key/.exec(part)?.[1]; if (section) for (const m of part.matchAll(/\bf\("(\w+)", \w+, \{ label: "([^"]+)"/g)) same(section, m[1], m[2]); }
  for (const m of panel.matchAll(/\b([rob])\("(\w+)", \w+, \{ label: "([^"]+)"/g)) same({ r: "render", o: "output", b: "bloom" }[m[1]], m[2], m[3]);
  for (const m of fs.readFileSync(path.join(ui, "page_config.js"), "utf8").matchAll(/\b(?:t|row)\("(\w+)",(?: \w+,)? \{ label: "([^"]+)"/g)) same("timeline", m[1], m[2]);
  for (const f of ["page_fractal.js", "page_bake.js"]) for (const m of fs.readFileSync(path.join(ui, f), "utf8").matchAll(/\{ label: "([^"]+)"(?:(?!label:).)*?\.\.\.P\("(\w+)"\)/g)) same("settings", m[2], m[1]);
  for (const n of Object.values(QUICK)) check("name of a quick setting", panel.includes(`label: "${n}"`), n);
}
check("no leftover test files", !files.some(f => f.startsWith("zz")), files.filter(f => f.startsWith("zz")).join());
check("nothing from the internet", !/(src|href|import|fetch|url)\W{1,3}https?:/.test(all + fs.readFileSync(path.join(ui, "index.html"), "utf8") + fs.readFileSync(path.join(ui, "style.css"), "utf8")));

// ---- curves: text -> curve -> text -> same values
let seed = 7;
const R = n => { seed = (seed * 48271) % 2147483647; return seed / 2147483647 * n; };
const modes = ["constant", "linear", "bezier", "sine", "quad", "cubic", "expo", "circ", "back", "bounce", "elastic"];
for (let i = 0; i < 300; i++) {
  let f = -5 + R(9);
  const keys = [...Array(2 + (R(6) | 0))].map(() => { f += 1 + R(30); const v = R(20) - 10; return { id: 0, f: +f.toFixed(3), v: +v.toFixed(4), mode: modes[R(modes.length) | 0], ease: ["in", "out", "in-out", "auto"][R(4) | 0], l: [f - 1, v], r: [f + 1, v], tl: "auto_clamped", tr: "auto_clamped" }; });
  const c = { keys, extend: ["hold", "linear", "cycle"][R(3) | 0] };
  calcHandles(c);
  const text = curveText(c), one = compile(text), back = curveFrom(one.curve), two = compile(curveText(back));
  check("curve text", !one.error, one.error + " " + text);
  for (let x = -20; x < f + 40; x += 3.7) { const a = one.fn({ frame: x }), b = two.fn({ frame: x }); if (!(Math.abs(a - b) < 1e-3 * (1 + Math.abs(a)))) { check("curve round trip", false, `${text} at ${x}: ${a} ${b}`); break; } }
}
// ---- keyframes fitted to another range keep their shape
for (const text of ["keys(1 5 bezier 47.459 5 73.541 9, 120 9)", "keys(1 0 linear, 40 3 bezier 60 4 80 2, 120 9)"]) {
  const c = curveFrom(compile(text).curve);
  for (const k of c.keys) if (k.tl.startsWith("auto")) k.tl = k.tr = "free";
  const before = compile(curveText(c)).fn;
  retime(c, f => 1 + (f - 1) * 5 / 119);
  const now = compile(curveText(c)), far = now.error ? Infinity : Math.max(...Array.from({ length: 120 }, (_, i) => Math.abs(before({ frame: i + 1 }) - now.fn({ frame: 1 + i * 5 / 119 }))));
  check("fitted keyframes", !now.error && far < 0.02, `${now.error || far} ${curveText(c)}`);
}
const wave = f => 30 * Math.sin(f / 9) + f * 0.2, baked = compile(curveText(bakeCurve(wave, 1, 120))).fn;
for (let f = 1; f <= 120; f++) check("formula to keyframes", Math.abs(baked({ frame: f }) - wave(f)) < 0.05, `${f}: ${baked({ frame: f })} ${wave(f)}`);

// ---- undo: random edits, all the way back and forth again, also after saving
const { History } = await load("history.js");
const start = { fractal: { settings: { power: "8" }, curves: { power: { keys: [{ id: 1, f: 1, v: 2, l: [0, 2], r: [2, 2] }], extend: "hold" } } }, scene: { lights: [], env: { top: [0, 0, 0] } } };
// Without the numbering of keyframes, and whatever the order of the names is.
const bare = d => JSON.stringify(d, (k, v) => ["id", "s", "sl", "sr"].includes(k) ? undefined : v && typeof v === "object" && !Array.isArray(v) ? Object.fromEntries(Object.entries(v).sort(([a], [b]) => a < b ? -1 : 1)) : v);
let doc = structuredClone(start);
const h = new History(() => ({ bytes: 1e8, steps: 1e5 })), states = [bare(doc)];
h.clear(doc);
const edits = [
  d => { d.fractal.settings["k" + (R(6) | 0)] = String(R(9)); }, d => { delete d.fractal.settings["k" + (R(6) | 0)]; }, d => { d.scene.env.top = [R(1), R(1), R(1)]; },
  d => { d.fractal.curves.power.keys.splice(R(4) | 0, 0, { id: R(1e6) | 0, f: R(99), v: R(9), l: [0, 0], r: [1, 1] }); }, d => { const k = d.fractal.curves.power.keys; if (k.length > 1) k.splice(R(k.length) | 0, 1 + (R(2) | 0)); },
  d => { for (const k of d.fractal.curves.power.keys) k.v += R(1); }, d => { d.scene.lights.push({ id: "l" + (R(1e6) | 0), color: [1, R(1), 0] }); }, d => { d.scene.lights.shift(); }, d => { d.scene.lights.reverse(); },
];
for (let i = 0; i < 600; i++) { h.begin(doc); edits[R(edits.length) | 0](doc); h.flush(doc); const now = bare(doc); if (now !== states[states.length - 1]) states.push(now); }
check("undo steps", h.past.length === states.length - 1, `${h.past.length} ${states.length - 1}`);
const again = new History(() => ({ bytes: 1e8, steps: 1e5 }));
check("undo reloads", again.load(doc, JSON.parse(JSON.stringify(h.save(doc)))));
for (const x of [h, again]) {
  let d = structuredClone(doc);
  for (let i = states.length - 2; i >= 0; i--) { d = x.step(d, true); if (bare(d) !== states[i]) { check("undo", false, "step " + i); break; } }
  for (let i = 1; i < states.length; i++) { d = x.step(d, false); if (bare(d) !== states[i]) { check("redo", false, "step " + i); break; } }
}
// Autosave or a finished bake in the middle of a drag: the drag stays one step.
{
  const d = { x: 60, bake: "" }, one = new History(() => ({ bytes: 1e6, steps: 100 }));
  one.adopt(d); one.begin(d); d.x = 66;
  const kept = one.save(d); d.x = 80;
  one.quietly(d, () => { d.bake = "new"; }); d.x = 90;
  if (kept.past.length !== 1 || !new History(() => ({ bytes: 1e6, steps: 100 })).load({ x: 66, bake: "" }, kept)) throw new Error("an edit that is going on isn't kept");
  const back = one.step(d, true);
  if (back.x !== 60 || back.bake !== "new" || one.past.length) throw new Error("something in the background cuts an edit in two: " + JSON.stringify(back));
  if (one.step(back, false).x !== 90) throw new Error("redo after that is wrong");
}
const small = new History(() => ({ bytes: 3000, steps: 500 }));
doc = structuredClone(start); small.clear(doc);
for (let i = 0; i < 300; i++) { small.begin(doc); edits[R(edits.length) | 0](doc); small.flush(doc); }
check("undo stays small", small.size <= 3000 && small.past.length > 5, `${small.size} bytes, ${small.past.length} steps`);

// ---- the volumes of a folder: numbered files belong together
{
  const { volumeSets, folderOfVolumes } = await load("volume_sets.js"), sets = (...files) => volumeSets("/a b/v/", files).map(s => `${s.path.slice(7)} ${s.count} ${s.first}-${s.last}`).join(", ");
  const same = (files, want) => check("volumes of a folder", sets(...files) === want, `${sets(...files)}, not ${want}`);
  same(["bulb_0003.vdb", "bulb_0001.vdb", "notes.txt", ".bulb_0002.vdb"], "bulb_####.vdb 2 1-3");
  same(["a_1.vdb", "a_10.vdb", "a_2.vdb", "b_1.vdb", "b_2.vdb", "one.vdb", "shot7.vdb"], "a_#.vdb 3 1-10, b_#.vdb 2 1-2, one.vdb 1 1-1, shot7.vdb 1 7-7");
  same(["x2_0001_v.VDB", "x2_0002_v.VDB"], "x2_####_v.VDB 2 1-2");
  same(["m_0001-0024.zip", "m_0025-0030.zip", "all.zip"], "m_####.vdb 30 1-30, all.zip 1 1-1");
  same(["m_0001-0002.zip", "m_0001.vdb", "m_0002.vdb"], "m_####.vdb 2 1-2");
  same(["readme.md"], "");
  check("folder of volumes", folderOfVolumes("/a/b/c_####.vdb") === "/a/b" && folderOfVolumes("/a/b") === "/a/b" && folderOfVolumes("C:\\v\\x.zip") === "C:\\v");
}

console.log(failed ? `${failed} checks failed` : "ok");
process.exit(failed ? 1 : 0);
