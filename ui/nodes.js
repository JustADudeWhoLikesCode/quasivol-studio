// The node editor for the material of a volume.
import { provide } from "./shortcuts.js";
import { S, $, h, tip, edit, touch, remember, num, clamp, on, api, complain, toast } from "./core.js";
import { get, put, GRIDS } from "./channels.js";
import { MATERIALS } from "./materials.js";
import { toHex, fromHex } from "./controls.js";
import { NODE_HINTS, SOCKET_HINTS } from "./hints.js";

const N = { of: [], x: 40, y: 40, zoom: 1, sel: new Set(), drag: null, key: "", els: new Map() };
let defs = {};
export function initCatalog(list) { defs = Object.fromEntries(list.map(d => [d.type, d])); }
export const materialVolume = () => S.doc.scene.volumes.find(v => v.id === S.selection) || S.doc.scene.volumes[0];
const graph = () => S.doc && materialVolume()?.graph;
const grids = () => { const v = materialVolume(), b = v && S.bounds[v.id]; return b ? b.grids.filter(g => g.supported).map(g => g.name) : []; };
const linkTo = (id, key) => graph().links.find(l => l.to === id && l.input === key);
const SOCKET = { number: "#a6a6a6", color: "#d9c34a", vector: "#7b78e0", shader: "#63c763" };

// Brings the editor up to date with the material.
export function refreshNodes() {
  const g = graph(), box = $("nodes");
  if (box.classList.contains("hidden")) return;
  $("node_empty").classList.toggle("hidden", !!g);
  if (!g) { $("node_layer").replaceChildren(); $("node_links").replaceChildren(); N.key = ""; return; }
  // Rebuilt only when nodes, links or menus change, so that typing is never interrupted.
  const v = materialVolume(), key = JSON.stringify([v.id, grids(), g.nodes.map(n => [n.id, n.type, n.options, n.muted, n.label, n.ramp?.stops.length]), g.links]);
  // Another material can have the same nodes; what is on screen has to belong to these ones.
  if (key !== N.key || g.nodes.some((n, i) => n !== N.of[i])) { N.key = key; N.of = [...g.nodes]; build(g); }
  for (const n of g.nodes) {
    const e = N.els.get(n.id);
    e.el.style.transform = `translate(${n.x}px, ${n.y}px)`;
    e.el.classList.toggle("sel", N.sel.has(n.id));
    for (const f of e.refresh) f();
  }
  view();
  drawLinks();
}
function view() {
  const t = `translate(${N.x}px, ${N.y}px) scale(${N.zoom})`;
  $("node_layer").style.transform = t; $("node_group").setAttribute("transform", `translate(${N.x} ${N.y}) scale(${N.zoom})`);
  $("nodes").style.backgroundPosition = `${N.x}px ${N.y}px`; $("nodes").style.backgroundSize = `${24 * N.zoom}px ${24 * N.zoom}px`;
}
const at = e => { const r = $("nodes").getBoundingClientRect(); return [(e.clientX - r.left - N.x) / N.zoom, (e.clientY - r.top - N.y) / N.zoom]; };

// Makes the boxes of all nodes.
function build(g) {
  N.els.clear();
  for (const id of [...N.sel]) if (!g.nodes.some(n => n.id === id)) N.sel.delete(id);
  $("node_layer").replaceChildren(...g.nodes.map(n => {
    const d = defs[n.type] || { title: n.type, inputs: [], outputs: [], options: [], width: 160 }, refresh = [];
    const opt = o => n.options[o.key] ?? o.choices[0];
    const rows = [];
    const socket = (kind, s) => h("button", { type: "button", class: "socket " + kind, style: { background: SOCKET[s.type] }, "data-node": n.id, "data-key": s.key, "data-kind": kind, "data-type": s.type, "aria-label": `${kind === "in" ? "Input" : "Output"} ${s.label} of ${d.title}` });
    const row = (key, label, props, ...kids) => { const el = h("div", props, ...kids); tip(el, SOCKET_HINTS[n.type + "." + key] || SOCKET_HINTS[label], label); return el; };
    for (const o of d.outputs) rows.push(h("div", { class: "nrow out", title: "What this node gives. Drag the dot to the input of another node." }, h("span", {}, o.label), socket("out", o)));
    for (const o of d.options) {
      const list = o.key === "grid" ? [...new Set([...grids(), opt(o)])] : o.choices, s = h("select", { "aria-label": o.label });
      s.append(...list.map(c => new Option(o.key === "grid" && GRIDS[c] || c, c)));
      s.value = opt(o);
      s.onchange = () => edit(null, () => { n.options[o.key] = s.value; });
      rows.push(row(o.key, o.label, { class: "nrow" }, d.options.length > 1 || !["op", "grid"].includes(o.key) ? h("span", {}, o.label) : null, s));
    }
    if (d.ramp) rows.push(ramp(n, refresh));
    for (const i of d.inputs) {
      if (i.when && !i.when.values.includes(opt(d.options.find(o => o.key === i.when.option)))) continue;
      const linked = linkTo(n.id, i.key), value = () => n.values[i.key] || (n.values[i.key] = [...(i.value || [0])]);
      const set = (k, x) => edit(`node${n.id}${i.key}`, () => { value()[k] = clamp(x, i.min ?? -Infinity, i.max ?? Infinity); });
      let field = null;
      if (!linked && !i.linkOnly && i.type === "color") {
        field = h("input", { type: "color", "aria-label": i.label });
        field.oninput = () => edit(`node${n.id}${i.key}`, () => { n.values[i.key] = fromHex(field.value); });
        refresh.push(() => { field.value = toHex(value()); });
      } else if (!linked && !i.linkOnly && i.type !== "shader") {
        const boxes = (i.type === "vector" ? [0, 1, 2] : [0]).map(k => {
          const b = h("input", { type: "number", step: "any", "aria-label": i.label });
          b.oninput = () => { if (b.value !== "" && Number.isFinite(+b.value)) set(k, +b.value); };
          b.onkeydown = e => { if (e.key === "ArrowUp" || e.key === "ArrowDown") { e.preventDefault(); const st = Math.max(0.01, Math.abs(value()[k]) >= 10 ? 1 : 0.1); set(k, +(value()[k] + (e.key === "ArrowUp" ? st : -st)).toFixed(6)); b.value = num(value()[k], 4); } };
          refresh.push(() => { if (b !== document.activeElement) b.value = num(value()[k], 4); });
          return b;
        });
        field = h("span", { class: "nvals" }, boxes);
      }
      rows.push(row(i.key, i.label, { class: "nrow in" }, socket("in", i), h("span", {}, i.label), field));
    }
    const head = h("div", { class: "nhead cat-" + (d.category || "").toLowerCase(), title: NODE_HINTS[n.type] || d.help }, n.label || d.title);
    const el = h("div", { class: "node" + (n.muted ? " muted" : ""), style: { width: d.width + "px" } }, head, rows);
    head.onpointerdown = e => {
      if (e.button) return;
      e.stopPropagation();
      $("nodes").focus({ preventScroll: true });
      if (e.shiftKey) N.sel.has(n.id) ? N.sel.delete(n.id) : N.sel.add(n.id);
      else if (!N.sel.has(n.id)) { N.sel.clear(); N.sel.add(n.id); }
      // Dragged nodes come to the front.
      N.drag = { kind: "nodes", from: at(e), start: g.nodes.filter(x => N.sel.has(x.id)).map(x => [x, x.x, x.y]), moved: false };
      refreshNodes();
    };
    N.els.set(n.id, { el, refresh });
    return el;
  }));
}
// The color ramp of a node: a strip to click, and the fields of the chosen color.
function ramp(n, refresh) {
  const cv = h("canvas", { width: 220, height: 18, class: "ramp", title: "Click to pick or add a color" }), pos = h("input", { type: "number", step: "any", min: 0, max: 1, title: SOCKET_HINTS.Position, "aria-label": "Position" }), col = h("input", { type: "color", title: "The color at the chosen mark", "aria-label": "Color" });
  const mode = h("select", { title: SOCKET_HINTS.Interpolation, "aria-label": "Interpolation" }, ["Linear", "Ease", "Smooth", "Constant"].map(m => new Option(m, m)));
  let k = 0;
  const R = () => n.ramp, stop = () => R().stops[k = Math.min(k, R().stops.length - 1)], ed = fn => edit("ramp" + n.id + k, fn);
  cv.onpointerdown = e => {
    e.stopPropagation();
    const x = clamp(e.offsetX / cv.clientWidth, 0, 1), near = R().stops.map((s, i) => [Math.abs(s.position - x), i]).sort((a, b) => a[0] - b[0])[0];
    if (near && near[0] < 0.04) { k = near[1]; draw(); }
    else edit(null, () => { const c = sample(R(), x); R().stops.push({ position: +x.toFixed(3), color: c }); R().stops.sort((a, b) => a.position - b.position); k = R().stops.findIndex(s => s.color === c); });
    cv.setPointerCapture(e.pointerId);
    cv.onpointermove = m => ed(() => { stop().position = +clamp(m.offsetX / cv.clientWidth, 0, 1).toFixed(3); });
  };
  cv.onpointerup = () => { cv.onpointermove = null; };
  pos.oninput = () => pos.value !== "" && ed(() => { stop().position = clamp(+pos.value, 0, 1); });
  col.oninput = () => ed(() => { stop().color = [...fromHex(col.value), stop().color[3] ?? 1]; });
  mode.onchange = () => edit(null, () => { R().mode = mode.value; });
  const del = h("button", { type: "button", title: "Remove this color", "aria-label": "Remove this color", onclick: () => R().stops.length > 1 && edit(null, () => { R().stops.splice(k, 1); }) }, "−");
  const draw = () => {
    const g = cv.getContext("2d"), w = cv.width;
    for (let x = 0; x < w; x++) { g.fillStyle = toHex(sample(R(), x / (w - 1))); g.fillRect(x, 0, 1, 12); }
    g.clearRect(0, 12, w, 6);
    R().stops.forEach((s, i) => { g.fillStyle = i === k ? "#fff" : "#888"; g.beginPath(); g.moveTo(s.position * w, 11); g.lineTo(s.position * w - 4, 18); g.lineTo(s.position * w + 4, 18); g.fill(); });
    if (pos !== document.activeElement) pos.value = num(stop().position, 3);
    col.value = toHex(stop().color); mode.value = R().mode;
  };
  refresh.push(draw);
  return h("div", { class: "nramp" }, cv, h("div", { class: "nrow" }, pos, col, del, mode));
}
// The color of a ramp at a place from 0 to 1, as the renderer calculates it.
export function sample(r, t) {
  const s = [...r.stops].sort((a, b) => a.position - b.position);
  if (!s.length) return [0, 0, 0, 1];
  if (t <= s[0].position) return [...s[0].color];
  if (t >= s[s.length - 1].position) return [...s[s.length - 1].color];
  let i = 0;
  while (i + 1 < s.length && s[i + 1].position <= t) i++;
  const p = s[i], q = s[i + 1];
  let f = (t - p.position) / (q.position - p.position || 1);
  if (r.mode === "Constant") return [...p.color];
  if (r.mode === "Ease") f = f * f * (3 - 2 * f);
  if (r.mode === "Smooth") {
    const o = (s[i - 1] || p).color, n = (s[i + 2] || q).color;
    return p.color.map((c, k) => clamp((c * 2 + (q.color[k] - o[k]) * f + (o[k] * 2 - c * 5 + q.color[k] * 4 - n[k]) * f * f + (c * 3 - o[k] - q.color[k] * 3 + n[k]) * f ** 3) / 2, 0, 1e6));
  }
  return p.color.map((c, k) => c + (q.color[k] - c) * f);
}

// ---------- links ----------
function socketAt(id, kind, key) {
  const e = N.els.get(id)?.el, s = e?.querySelector(`.socket.${kind}[data-key="${key}"]`), n = graph().nodes.find(x => x.id === id);
  if (!s) return null;
  let x = s.offsetWidth / 2, y = s.offsetHeight / 2;
  for (let q = s; q && q !== e; q = q.offsetParent) { x += q.offsetLeft; y += q.offsetTop; }
  return [n.x + x, n.y + y];
}
const curve = (a, b) => { const d = Math.max(30, Math.abs(b[0] - a[0]) / 2); return `M${a[0]} ${a[1]} C${a[0] + d} ${a[1]} ${b[0] - d} ${b[1]} ${b[0]} ${b[1]}`; };
// The lines between the nodes.
function drawLinks() {
  const NS = "http://www.w3.org/2000/svg", out = [];
  const path = (d, c, cls = "") => { const p = document.createElementNS(NS, "path"); p.setAttribute("d", d); p.setAttribute("stroke", c); p.setAttribute("class", cls); return p; };
  for (const l of graph().links) {
    const a = socketAt(l.from, "out", l.output), b = socketAt(l.to, "in", l.input), n = graph().nodes.find(x => x.id === l.from), o = defs[n?.type]?.outputs.find(x => x.key === l.output);
    if (a && b) out.push(path(curve(a, b), SOCKET[o?.type] || "#aaa"));
  }
  if (N.drag?.kind === "link" && N.drag.to) { const a = N.drag.socket, b = N.drag.to; out.push(path(N.drag.out ? curve(a, b) : curve(b, a), "#fff", "new")); }
  if (N.drag?.kind === "box" && N.drag.to) { const [a, b] = [N.drag.from, N.drag.to]; out.push(path(`M${a[0]} ${a[1]} H${b[0]} V${b[1]} H${a[0]} Z`, "#fff", "new")); }
  $("node_links").replaceChildren(...out);
}
function connect(from, output, to, input) {
  const g = graph(), ta = defs[g.nodes.find(n => n.id === from).type].outputs.find(o => o.key === output).type, tb = defs[g.nodes.find(n => n.id === to).type].inputs.find(o => o.key === input).type;
  if (from === to || (ta === "shader") !== (tb === "shader")) return;
  // A loop would never end.
  const reaches = (a, b, seen = new Set()) => a === b || g.links.some(l => l.from === a && !seen.has(l.to) && reaches(l.to, b, seen.add(l.to)));
  if (reaches(to, from)) return;
  edit(null, () => { g.links = g.links.filter(l => !(l.to === to && l.input === input)); g.links.push({ from, output, to, input }); });
}
function removeSelected() {
  const g = graph(), gone = g.nodes.filter(n => N.sel.has(n.id) && n.type !== "output").map(n => n.id);
  if (gone.length) edit(null, () => { g.nodes = g.nodes.filter(n => !gone.includes(n.id)); g.links = g.links.filter(l => !gone.includes(l.from) && !gone.includes(l.to)); N.sel.clear(); });
}
function addNode(type, p) {
  const d = defs[type], g = graph(), id = Math.max(0, ...g.nodes.map(n => n.id)) + 1, n = { id, type, x: Math.round(p[0]), y: Math.round(p[1]), values: {}, options: {}, muted: false };
  for (const i of d.inputs) if (i.value?.length) n.values[i.key] = [...i.value];
  for (const o of d.options) n.options[o.key] = o.key === "grid" ? grids()[0] || "density" : o.choices[0];
  if (d.ramp) n.ramp = { mode: "Linear", stops: [{ position: 0, color: [0, 0, 0, 1] }, { position: 1, color: [1, 1, 1, 1] }] };
  edit(null, () => { g.nodes.push(n); N.sel.clear(); N.sel.add(id); });
}
// The free place nearest to p, so that a new node doesn't cover others.
function roomNear(p, w = 190, hi = 170) {
  const box = $("nodes"), gap = 24, taken = graph().nodes.map(n => { const e = N.els.get(n.id)?.el; return [n.x, n.y, n.x + (e?.offsetWidth || 170), n.y + (e?.offsetHeight || 120)]; });
  const seen = [-N.x / N.zoom + 8, -N.y / N.zoom + 8, (box.clientWidth - N.x) / N.zoom - w - 8, (box.clientHeight - N.y) / N.zoom - hi - 8];
  let best = null, far = Infinity;
  for (let x = seen[0]; x <= seen[2]; x += 30) for (let y = seen[1]; y <= seen[3]; y += 30) {
    const d = Math.hypot(x - p[0], y - p[1]);
    if (d < far && !taken.some(t => x < t[2] + gap && x + w > t[0] - gap && y < t[3] + gap && y + hi > t[1] - gap)) { best = [x, y]; far = d; }
  }
  // Nothing free in sight: below everything, and then all of it is shown.
  if (!best) { best = [p[0], Math.max(...taken.map(t => t[3])) + gap]; requestAnimationFrame(() => requestAnimationFrame(fitNodes)); }
  return best;
}
// The menu to add a node, with a search field.
export function addMenu(x, y, free) {
  closeAdd();
  const r = $("nodes").getBoundingClientRect(), p = [(x - r.left - N.x) / N.zoom, (y - r.top - N.y) / N.zoom], find = h("input", { type: "search", placeholder: "Search nodes…", "aria-label": "Search nodes" }), list = h("div", { class: "addlist" });
  const m = h("div", { id: "addmenu", class: "popup" }, find, list);
  const fill = () => {
    const t = find.value.toLowerCase(), groups = {};
    for (const d of Object.values(defs)) if (d.type !== "output" && (d.title + d.category).toLowerCase().includes(t)) (groups[d.category] ||= []).push(d);
    list.replaceChildren(...Object.entries(groups).flatMap(([c, ds]) => [h("b", {}, c), ...ds.map(d => h("button", { type: "button", title: NODE_HINTS[d.type] || d.help, onclick: () => { closeAdd(); addNode(d.type, free ? roomNear(p) : p); $("nodes").focus({ preventScroll: true }); } }, d.title))]));
  };
  find.oninput = fill;
  find.onkeydown = e => { if (e.key === "Enter") list.querySelector("button")?.click(); if (e.key === "Escape") closeAdd(); e.stopPropagation(); };
  fill();
  document.body.append(m);
  m.style.left = Math.min(x, innerWidth - m.offsetWidth - 8) + "px"; m.style.top = Math.max(8, Math.min(y, innerHeight - m.offsetHeight - 8)) + "px";
  find.focus();
}
const closeAdd = () => $("addmenu")?.remove();
// Shows all nodes.
export function fitNodes() {
  const g = graph(), box = $("nodes");
  if (!g?.nodes.length || !box.clientWidth) return;
  const e = g.nodes.map(n => { const b = N.els.get(n.id)?.el; return [n.x, n.y, n.x + (b?.offsetWidth || 170), n.y + (b?.offsetHeight || 120)]; });
  const lo = [0, 1].map(i => Math.min(...e.map(x => x[i]))), hi = [2, 3].map(i => Math.max(...e.map(x => x[i])));
  N.zoom = clamp(Math.min((box.clientWidth - 60) / (hi[0] - lo[0]), (box.clientHeight - 60) / (hi[1] - lo[1])), 0.35, 1);
  N.x = (box.clientWidth - (lo[0] + hi[0]) * N.zoom) / 2; N.y = (box.clientHeight - (lo[1] + hi[1]) * N.zoom) / 2;
  view(); drawLinks();
}
// Puts a ready-made material on the volume, and ticks the grids it needs for the bake.
export function useMaterial(id) {
  const v = materialVolume(), m = MATERIALS.find(m => m.id === id);
  if (!v || !m) return;
  const missing = m.needs.filter(g => !grids().includes(g));
  edit(null, () => {
    v.graph = m.make();
    if (v.id === "fractal" && missing.length) put("grids", [...new Set(["density", ...get("grids").split(/[\s,]+/).filter(Boolean), ...missing])].join(","));
  });
  if (v.id === "fractal" && missing.length) toast(`This material uses the ${missing.map(g => GRIDS[g] || g).join(" and the ")}, so that is now stored when you bake.`);
  requestAnimationFrame(() => requestAnimationFrame(fitNodes));
}
// A volume from a file only has the grids that are in it.
export const materialChoices = () => { const v = materialVolume(); return MATERIALS.filter(m => v?.id === "fractal" || m.needs.every(g => grids().includes(g))).map(m => [m.id, m.name]); };
export async function resetMaterial() {
  const v = materialVolume();
  if (!v) return;
  try { const g = await api("standard-material", { grids: grids().length ? grids() : ["density"] }); edit(null, () => { v.graph = g; }); requestAnimationFrame(() => requestAnimationFrame(fitNodes)); } catch (e) { complain(e); }
}
let copied = null;
const copyNodes = () => { const g = graph(); copied = JSON.stringify({ nodes: g.nodes.filter(n => N.sel.has(n.id) && n.type !== "output"), links: g.links.filter(l => N.sel.has(l.from) && N.sel.has(l.to)) }); };
function pasteNodes() {
  const g = graph(), c = JSON.parse(copied || "{\"nodes\":[]}"), ids = {};
  let id = Math.max(0, ...g.nodes.map(n => n.id));
  if (c.nodes.length) edit(null, () => { N.sel.clear(); for (const n of c.nodes) { ids[n.id] = ++id; N.sel.add(id); g.nodes.push({ ...n, id, x: n.x + 30, y: n.y + 30 }); } for (const l of c.links) if (ids[l.from] && ids[l.to]) g.links.push({ ...l, from: ids[l.from], to: ids[l.to] }); });
}
provide("nodes", {
  add: () => { const r = $("nodes").getBoundingClientRect(); addMenu(N.mouse?.[0] ?? r.left + 80, N.mouse?.[1] ?? r.top + 40); }, delete: removeSelected, copy: copyNodes, paste: pasteNodes, duplicate: () => { copyNodes(); pasteNodes(); },
  all: () => { const g = graph(); if (N.sel.size) N.sel.clear(); else g.nodes.forEach(n => N.sel.add(n.id)); refreshNodes(); }, fit: fitNodes,
  mute: () => edit(null, () => graph().nodes.forEach(n => { if (N.sel.has(n.id) && n.type !== "output") n.muted = !n.muted; })),
});
// Dragging nodes, links and the background, and the editor's commands.
export function initNodes() {
  const box = $("nodes");
  box.oncontextmenu = e => { e.preventDefault(); addMenu(e.clientX, e.clientY); };
  box.addEventListener("pointerdown", e => {
    closeAdd();
    const s = e.target.closest?.(".socket");
    if (s && e.button === 0) {
      e.preventDefault(); e.stopPropagation();
      let id = +s.dataset.node, key = s.dataset.key, out = s.dataset.kind === "out";
      const l = !out && linkTo(id, key);
      // Pulling at a connected input takes the link off it.
      if (l) { edit(null, () => { const g = graph(); g.links = g.links.filter(x => x !== l); }); id = l.from; key = l.output; out = true; }
      N.drag = { kind: "link", out, id, key, socket: socketAt(id, out ? "out" : "in", key), to: at(e) };
      return;
    }
    if (e.target.closest?.(".node")) return;
    e.preventDefault();
    box.focus({ preventScroll: true });
    if (e.button === 2) return;
    N.drag = e.button === 0 && e.shiftKey ? { kind: "box", from: at(e) } : { kind: "pan", sx: e.clientX, sy: e.clientY, x: N.x, y: N.y, moved: false };
  }, true);
  window.addEventListener("pointermove", e => {
    if (!$("nodes").classList.contains("hidden")) N.mouse = [e.clientX, e.clientY];
    const d = N.drag;
    if (!d) return;
    if (d.kind === "pan") { N.x = d.x + e.clientX - d.sx; N.y = d.y + e.clientY - d.sy; d.moved ||= Math.hypot(e.clientX - d.sx, e.clientY - d.sy) > 3; view(); return; }
    d.to = at(e);
    if (d.kind === "nodes") {
      const dx = d.to[0] - d.from[0], dy = d.to[1] - d.from[1];
      if (!d.moved && Math.hypot(dx, dy) * N.zoom < 3) return;
      if (!d.moved) { d.moved = true; remember(); }
      for (const [n, x, y] of d.start) { n.x = Math.round(x + dx); n.y = Math.round(y + dy); }
      touch();
    } else drawLinks();
  });
  window.addEventListener("pointerup", e => {
    const d = N.drag;
    N.drag = null;
    if (!d) return;
    if (d.kind === "link") {
      const s = document.elementFromPoint(e.clientX, e.clientY)?.closest?.(".node .socket, .node .nrow.in"), t = s?.classList.contains("nrow") ? s.querySelector(".socket") : s;
      if (t && t.dataset.kind === (d.out ? "in" : "out")) d.out ? connect(d.id, d.key, +t.dataset.node, t.dataset.key) : connect(+t.dataset.node, t.dataset.key, d.id, d.key);
      drawLinks();
    } else if (d.kind === "box" && d.to) {
      const [x0, x1] = [d.from[0], d.to[0]].sort((a, b) => a - b), [y0, y1] = [d.from[1], d.to[1]].sort((a, b) => a - b);
      for (const n of graph().nodes) { const b = N.els.get(n.id).el; if (n.x < x1 && n.x + b.offsetWidth > x0 && n.y < y1 && n.y + b.offsetHeight > y0) N.sel.add(n.id); }
      refreshNodes();
    } else if (d.kind === "pan" && !d.moved && N.sel.size) { N.sel.clear(); refreshNodes(); }
  });
  box.addEventListener("wheel", e => {
    if (e.target.closest?.(".addlist")) return;
    e.preventDefault();
    if (!e.ctrlKey && !e.metaKey && (e.shiftKey || Math.abs(e.deltaX) > Math.abs(e.deltaY))) { N.x -= e.deltaX || e.deltaY; return view(); }
    const p = at(e), z = clamp(N.zoom * Math.exp(-clamp(e.deltaY, -80, 80) * (e.ctrlKey ? 0.01 : 0.002)), 0.25, 2);
    N.x += p[0] * (N.zoom - z); N.y += p[1] * (N.zoom - z); N.zoom = z;
    view();
  }, { passive: false });
  document.addEventListener("pointerdown", e => { if ($("addmenu") && !$("addmenu").contains(e.target)) closeAdd(); });
  new ResizeObserver(() => { if (!N.fitted && box.clientWidth) { N.fitted = true; requestAnimationFrame(fitNodes); } }).observe(box);
}
on("change", refreshNodes);
on("bounds", () => { if (S.doc) refreshNodes(); });
