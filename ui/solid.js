// Draws the surfaces of the volumes with the graphics card: plain, as a wireframe, or with the
// weights painted on them. The program finds the surfaces (surface() in engine/studio/studio.cpp).
import { S, $, raw, emit } from "./core.js";
import { F } from "./channels.js";
import { showsBaked } from "./viewport.js";
import { add, sub, apply, transpose, column, placed, corners } from "./scene_math.js";

const VERTEX = `#version 300 es
in vec3 p; in vec3 n; in float w;
uniform mat3 A, V; uniform vec3 T, E; uniform vec2 e; uniform vec2 z; uniform float push;
out vec3 at, no; out float we;
void main() {
  vec3 s = A * p + T, l = V * (s - E);
  at = l; no = V * (A * n); we = w;
  float d = -l.z * (1.0 - push);
  gl_Position = vec4(l.x / e.x, l.y / e.y, (d * (z.y + z.x) - 2.0 * z.y * z.x) / (z.y - z.x), d);
  gl_Position.xy *= 1.0 - push;
}`, FRAGMENT = `#version 300 es
precision highp float;
in vec3 at, no; in float we;
uniform int how; uniform bool bare; uniform vec3 tint;
out vec4 color;
vec3 hue(float w) {  // from blue over green to red
  float h = (1.0 - clamp(w, 0.0, 1.0)) * 4.0;
  return clamp(vec3(2.0 - h, h < 2.0 ? h : 4.0 - h, h - 2.0), 0.0, 1.0);
}
void main() {
  if (how == 1) { color = vec4(tint, 1.0); return; }
  vec3 n = normalize(no), eye = normalize(-at);
  if (dot(n, eye) < 0.0) n = -n;
  float key = max(dot(n, normalize(vec3(-0.45, 0.65, 0.7))), 0.0), rim = pow(1.0 - max(dot(n, eye), 0.0), 3.0);
  float light = 0.28 + 0.62 * key + 0.14 * max(dot(n, eye), 0.0);
  vec3 c = how == 2 ? (bare && we < 0.004 ? vec3(0.03) : hue(we)) : tint;
  color = vec4(c * light + rim * 0.10, 1.0);
}`;
const G = { gl: null, bad: "" };
function start() {
  const cv = $("solid"), gl = cv.getContext("webgl2", { antialias: true, alpha: true, preserveDrawingBuffer: true });
  if (!gl) { G.bad = "This computer's graphics can't show surfaces here (WebGL 2 is missing)."; return false; }
  const pr = gl.createProgram();
  for (const [kind, text] of [[gl.VERTEX_SHADER, VERTEX], [gl.FRAGMENT_SHADER, FRAGMENT]]) {
    const s = gl.createShader(kind);
    gl.shaderSource(s, text); gl.compileShader(s); gl.attachShader(pr, s);
    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS) && !gl.isContextLost()) console.error(gl.getShaderInfoLog(s));
  }
  ["p", "n", "w"].forEach((a, i) => gl.bindAttribLocation(pr, i, a));
  gl.linkProgram(pr);
  G.gl = gl; G.pr = pr; G.u = Object.fromEntries(["A", "V", "T", "E", "e", "z", "push", "how", "bare", "tint"].map(u => [u, gl.getUniformLocation(pr, u)]));
  cv.addEventListener("webglcontextlost", e => { e.preventDefault(); G.gl = null; for (const s of store.values()) delete s.mesh?.gl; });
  cv.addEventListener("webglcontextrestored", () => emit("surface"));
  return true;
}
const ready = () => !!G.gl || (!G.bad && start());
export const solidProblem = () => ready() ? "" : G.bad;

// ---------- the surfaces ----------
const store = new Map();  // by volume: { key, mesh, error, busy }
// Which file a volume shows now, and what tells it from the one before.
function fileOf(v) {
  const b = F().baked, path = v.id !== "fractal" ? v.path : showsBaked() ? b.path : S.draft.path;
  return path && { path, key: [path, v.id === "fractal" ? (path === b?.path ? b.of || b.key : S.draft.key) : "", S.frame - (v.frameOffset || 0)].join("|") };
}
// The surface of a volume at this frame. While a new one is on its way, the one before.
export function surfaceOf(v) {
  const f = fileOf(v);
  if (!store.has(v.id)) store.set(v.id, {});
  const s = store.get(v.id);
  if (s.project !== S.project) Object.assign(s, { project: S.project, key: "", mesh: null, error: "" });
  if (f && s.key !== f.key && !s.busy) fetchSurface(v, s, f);
  return s;
}
async function fetchSurface(v, s, f) {
  const project = S.project;
  s.busy = true;
  try {
    const r = await raw("surface", { path: f.path, frame: S.frame - (v.frameOffset || 0), detail: 180 });
    if ((r.headers.get("Content-Type") || "").includes("json")) throw new Error((await r.json()).error || "The surface can't be shown.");
    const b = await r.arrayBuffer();
    if (project !== S.project) return;
    const [points, triangles, longest] = new Uint32Array(b, 0, 4), p = new Float32Array(b, 16, points * 3), c = new Uint32Array(b, 16 + points * 12, triangles * 3);
    Object.assign(s, { mesh: { p, c, n: normals(p, c), longest }, error: triangles ? "" : "This frame is empty." });
  } catch (e) { Object.assign(s, { mesh: null, error: e.message }); } finally { s.busy = false; s.key = f.key; }
  emit("surface");
}
function normals(p, c) {
  const n = new Float32Array(p.length);
  for (let i = 0; i < c.length; i += 3) {
    const a = c[i] * 3, b = c[i + 1] * 3, d = c[i + 2] * 3, ux = p[b] - p[a], uy = p[b + 1] - p[a + 1], uz = p[b + 2] - p[a + 2], vx = p[d] - p[a], vy = p[d + 1] - p[a + 1], vz = p[d + 2] - p[a + 2];
    const x = uy * vz - uz * vy, y = uz * vx - ux * vz, z = ux * vy - uy * vx;
    for (const k of [a, b, d]) { n[k] += x; n[k + 1] += y; n[k + 2] += z; }
  }
  for (let i = 0; i < n.length; i += 3) { const l = Math.hypot(n[i], n[i + 1], n[i + 2]) || 1; n[i] /= l; n[i + 1] /= l; n[i + 2] /= l; }
  return n;
}
function upload(m) {
  const gl = G.gl, fill = (kind, data, use = gl.STATIC_DRAW) => { const b = gl.createBuffer(); gl.bindBuffer(kind, b); gl.bufferData(kind, data, use); return b; };
  const vao = gl.createVertexArray();
  gl.bindVertexArray(vao);
  fill(gl.ARRAY_BUFFER, m.p); gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 0, 0);
  fill(gl.ARRAY_BUFFER, m.n); gl.enableVertexAttribArray(1); gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 0, 0);
  const w = fill(gl.ARRAY_BUFFER, m.w || new Float32Array(m.p.length / 3), gl.DYNAMIC_DRAW); gl.enableVertexAttribArray(2); gl.vertexAttribPointer(2, 1, gl.FLOAT, false, 0, 0);
  const faces = fill(gl.ELEMENT_ARRAY_BUFFER, m.c);
  m.gl = { vao, w, faces, lines: null, of: gl };
}
// Every edge once, for the wireframe.
function edges(m) {
  const { c } = m, out = new Uint32Array(c.length * 2);
  let k = 0;
  for (let i = 0; i < c.length; i += 3) for (const [a, b] of [[c[i], c[i + 1]], [c[i + 1], c[i + 2]], [c[i + 2], c[i]]]) if (a < b) { out[k++] = a; out[k++] = b; }
  m.lines = k;
  return out.subarray(0, k);
}
// How a volume stands in the scene, as a matrix and a shift.
export function placeOf(v) {
  const b = S.bounds[v.id] || { baked: [0, 0, 0] }, q = placed(v, b, S.frame, [[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 1]]), t = q[0];
  return { t, m: transpose(q.slice(1).map(x => sub(x, t))) };
}
// how: "solid", "wire" or "weights". bare: what has no weight is black. mesh over the weights: lines.
export function drawSolid(q, volumes, { how = "solid", bare = false, lines = false } = {}) {
  if (!ready()) return;
  const gl = G.gl, u = G.u, cv = $("solid"), dpr = Math.min(window.devicePixelRatio || 1, 2), r = q.r, W = Math.max(1, Math.round(r.w * dpr)), H = Math.max(1, Math.round(r.h * dpr));
  if (cv.width !== W || cv.height !== H) { cv.width = W; cv.height = H; }
  Object.assign(cv.style, { left: r.x + "px", top: r.y + "px", width: r.w + "px", height: r.h + "px" });
  gl.viewport(0, 0, W, H); gl.clearColor(0, 0, 0, 0); gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT); gl.enable(gl.DEPTH_TEST); gl.useProgram(G.pr);
  const V = transpose(q.m), three = m => [0, 1, 2].flatMap(i => column(m, i));  // the card wants columns
  for (const v of volumes) {
    const m = surfaceOf(v).mesh;
    if (!m || !m.c.length) continue;
    if (m.gl?.of !== gl) upload(m);
    gl.bindVertexArray(m.gl.vao);
    if (m.fresh) { gl.bindBuffer(gl.ARRAY_BUFFER, m.gl.w); gl.bufferSubData(gl.ARRAY_BUFFER, 0, m.w); m.fresh = false; }
    const at = placeOf(v), b = S.bounds[v.id], deep = b ? corners(v, b, S.frame).map(p => q.depth(p)) : [1, 100], far = Math.max(...deep, 0.01) * 1.05;
    gl.uniformMatrix3fv(u.A, false, three(at.m)); gl.uniformMatrix3fv(u.V, false, three(V)); gl.uniform3fv(u.T, at.t); gl.uniform3fv(u.E, q.eye); gl.uniform2fv(u.e, q.e);
    gl.uniform2f(u.z, Math.max(Math.min(...deep) * 0.8, far / 2000), far); gl.uniform1i(u.bare, bare ? 1 : 0); gl.uniform1f(u.push, 0);
    gl.uniform3fv(u.tint, how === "wire" ? [0.06, 0.075, 0.06] : [0.72, 0.76, 0.72]); gl.uniform1i(u.how, how === "weights" && m.w ? 2 : how === "wire" ? 1 : 0);
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, m.gl.faces); gl.drawElements(gl.TRIANGLES, m.c.length, gl.UNSIGNED_INT, 0);
    if (how === "wire" || lines) {
      if (!m.gl.lines) { m.gl.lines = gl.createBuffer(); const e = edges(m); gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, m.gl.lines); gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, e, gl.STATIC_DRAW); }
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, m.gl.lines);
      gl.uniform1i(u.how, 1); gl.uniform1f(u.push, 0.0015); gl.uniform3fv(u.tint, how === "wire" ? [0.36, 0.85, 0.36] : [0.05, 0.05, 0.05]);
      gl.drawElements(gl.LINES, m.lines, gl.UNSIGNED_INT, 0);
    }
  }
  gl.bindVertexArray(null);
}
// Where a line from the eye first meets the surface, in the volume's own space: { p, n, scene, unit } or null.
export function hitOn(v, m, q, mouse) {
  const at = placeOf(v), inv = inverse(at.m);
  if (!inv) return null;
  const o = apply(inv, sub(q.eye, at.t)), d = apply(inv, q.ray(mouse)), { p, c } = m, [ox, oy, oz] = o, [dx, dy, dz] = d;
  let best = Infinity, which = -1;
  for (let i = 0; i < c.length; i += 3) {
    const a = c[i] * 3, b = c[i + 1] * 3, e = c[i + 2] * 3, ax = p[a], ay = p[a + 1], az = p[a + 2], ux = p[b] - ax, uy = p[b + 1] - ay, uz = p[b + 2] - az, vx = p[e] - ax, vy = p[e + 1] - ay, vz = p[e + 2] - az;
    const hx = dy * vz - dz * vy, hy = dz * vx - dx * vz, hz = dx * vy - dy * vx, det = ux * hx + uy * hy + uz * hz;
    if (det === 0) continue;
    const f = 1 / det, sx = ox - ax, sy = oy - ay, sz = oz - az, s = f * (sx * hx + sy * hy + sz * hz);
    if (s < 0 || s > 1) continue;
    const gx = sy * uz - sz * uy, gy = sz * ux - sx * uz, gz = sx * uy - sy * ux, t = f * (dx * gx + dy * gy + dz * gz);
    if (t < 0 || s + t > 1) continue;
    const k = f * (vx * gx + vy * gy + vz * gz);
    if (k > 0 && k < best) { best = k; which = i; }
  }
  if (which < 0) return null;
  const local = o.map((x, i) => x + d[i] * best), scene = add(apply(at.m, local), at.t), k = c[which] * 3;
  return { p: local, n: [m.n[k], m.n[k + 1], m.n[k + 2]], scene, eye: o, scale: Math.cbrt(Math.abs(determinant(at.m))) || 1 };
}
const determinant = m => m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
function inverse(m) {
  const d = determinant(m), c = (a, b, e, f) => (m[a][b] * m[e][f] - m[a][f] * m[e][b]) / d;
  return Math.abs(d) < 1e-30 ? null : [[c(1, 1, 2, 2), c(0, 2, 2, 1), c(0, 1, 1, 2)], [c(1, 2, 2, 0), c(0, 0, 2, 2), c(0, 2, 1, 0)], [c(1, 0, 2, 1), c(0, 1, 2, 0), c(0, 0, 1, 1)]];
}
