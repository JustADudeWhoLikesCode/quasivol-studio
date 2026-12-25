// Placing and projecting things: the same conventions as the engine (Z up,
// rotations X then Y then Z in degrees, cameras look along their -Z).
import { S, loose } from "./core.js";

const D = Math.PI / 180;
export const add = (a, b) => a.map((x, i) => x + b[i]), sub = (a, b) => a.map((x, i) => x - b[i]), mul = (a, k) => a.map(x => x * k);
export const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2], len = a => Math.hypot(...a);
export const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
export const unit = a => mul(a, 1 / (len(a) || 1));
// Rows of the matrix Rz·Ry·Rx.
export function rotation([x, y, z]) {
  const cx = Math.cos(x * D), sx = Math.sin(x * D), cy = Math.cos(y * D), sy = Math.sin(y * D), cz = Math.cos(z * D), sz = Math.sin(z * D);
  return [[cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx], [sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx], [-sy, cy * sx, cy * cx]];
}
export const apply = (m, v) => m.map(r => dot(r, v));
export const transpose = m => [0, 1, 2].map(i => m.map(r => r[i]));
export const times = (a, b) => a.map(r => transpose(b).map(c => dot(r, c)));
export const column = (m, i) => m.map(r => r[i]);
// Angles of a rotation matrix, close to `near` so that they don't jump by a full turn.
export function angles(m, near = [0, 0, 0]) {
  const y = Math.asin(Math.max(-1, Math.min(1, -m[2][0])));
  const flat = Math.abs(m[2][0]) > 1 - 1e-12;
  const x = flat ? 0 : Math.atan2(m[2][1], m[2][2]), z = flat ? Math.atan2(-m[0][1], m[1][1]) : Math.atan2(m[1][0], m[0][0]);
  const wrap = a => a.map((v, i) => v + 360 * Math.round((near[i] - v) / 360));
  const a = wrap([x / D, y / D, z / D]), b = wrap([x / D + 180, 180 - y / D, z / D + 180]);
  const far = v => v.reduce((s, q, i) => s + Math.abs(q - near[i]), 0);
  return far(a) <= far(b) ? a : b;
}

// Position, rotation and scale at a frame, like Scene::at in the engine; for the camera also what it focuses on.
export function evaluate(o, frame, value) {
  const keys = o.keys || [], lens = o.focusDistance !== undefined, full = k => ({ transform: k.transform, value: k.value, ...(lens ? { focus: k.focus || o.focusDistance, fStop: k.fStop || o.fStop } : {}) });
  if (!keys.length) return full({ transform: o.transform, value: value ? o[value] : 0 });
  const l = loose("o:" + (o.id || "camera"), frame);  // changed here, but without a keyframe so far
  if (l) return l;
  const mode = S.doc.scene.timeline.interpolation, first = keys[0], last = keys[keys.length - 1];
  if (frame <= first.frame) return full(first);
  if (frame >= last.frame) return full(last);
  let i = 0;
  while (i + 1 < keys.length && keys[i + 1].frame <= frame) i++;
  const a = keys[i], b = keys[i + 1];
  if (mode === "constant") return full(a);
  const span = b.frame - a.frame, t = (frame - a.frame) / span, p = keys[i - 1], n = keys[i + 2];
  const f = get => {
    const y1 = get(a), y2 = get(b);
    if (mode === "linear") return y1 + (y2 - y1) * t;
    const d = (y2 - y1) / span, tan = (u, v, su, sv) => u * v <= 0 ? 0 : (su + sv) * 3 / ((2 * sv + su) / u + (sv + 2 * su) / v);
    const s0 = p ? a.frame - p.frame : 1, s1 = n ? n.frame - b.frame : 1;
    const m1 = p ? tan((y1 - get(p)) / s0, d, s0, span) : 0, m2 = n ? tan(d, (get(n) - y2) / s1, span, s1) : 0, t2 = t * t, t3 = t2 * t;
    return y1 * (2 * t3 - 3 * t2 + 1) + m1 * span * (t3 - 2 * t2 + t) + y2 * (3 * t2 - 2 * t3) + m2 * span * (t3 - t2);
  };
  const v = k => [0, 1, 2].map(c => f(q => q.transform[k][c]));
  return { transform: { position: v("position"), rotation: v("rotation"), scale: v("scale") }, value: f(q => q.value), ...(lens ? { focus: f(q => q.focus || o.focusDistance), fStop: f(q => q.fStop || o.fStop) } : {}) };
}
// Points of a volume's own space, placed in the scene.
export function placed(v, bound, frame, points) {
  const t = evaluate(v, frame).transform, R = rotation(t.rotation), un = v.undoBakedRotation ? transpose(rotation(bound.baked)) : null;
  return points.map(q => {
    let p = sub(q, v.origin);
    if (un) p = apply(un, p);
    return add(apply(R, p.map((x, k) => x * t.scale[k])), t.position);
  });
}
// The eight corners of a volume's box in the scene.
export const corners = (v, bound, frame) => placed(v, bound, frame, [...Array(8).keys()].map(i => [i & 1 ? bound.hi[0] : bound.lo[0], i & 2 ? bound.hi[1] : bound.lo[1], i & 4 ? bound.hi[2] : bound.lo[2]]));
// How far half the picture reaches at distance 1.
export const extent = (c, w, h) => { const k = c.sensorWidth / (2 * Math.max(c.focalLength, 0.1)), a = w / h; return a >= 1 ? [k, k / a] : [k * a, k]; };

// From the scene to points on the screen, for a picture in the rectangle r.
export class Projection {
  constructor(camera, r) {
    this.m = rotation(camera.transform.rotation); this.eye = camera.transform.position; this.r = r;
    this.e = extent(camera, r.w, r.h);
  }
  local(p) { return apply(transpose(this.m), sub(p, this.eye)); }
  depth(p) { return -this.local(p)[2]; }
  toScreen(l) { return [this.r.x + (l[0] / -l[2] / this.e[0] + 1) * this.r.w / 2, this.r.y + (1 - l[1] / -l[2] / this.e[1]) * this.r.h / 2]; }
  point(p) { const l = this.local(p); return l[2] < -1e-3 ? this.toScreen(l) : null; }
  unit(p) { return Math.max(this.depth(p), 1e-3) * this.e[0] * 2 / this.r.w; }  // scene units per pixel there
  segment(a, b) {
    let x = this.local(a), y = this.local(b);
    const near = -0.01;
    if (x[2] > near && y[2] > near) return null;
    if (x[2] > near) x = add(y, mul(sub(x, y), (near - y[2]) / (x[2] - y[2])));
    if (y[2] > near) y = add(x, mul(sub(y, x), (near - x[2]) / (y[2] - x[2])));
    return [this.toScreen(x), this.toScreen(y)];
  }
  ray(p) { return unit(apply(this.m, [((p[0] - this.r.x) / this.r.w * 2 - 1) * this.e[0], (1 - (p[1] - this.r.y) / this.r.h * 2) * this.e[1], -1])); }
}
