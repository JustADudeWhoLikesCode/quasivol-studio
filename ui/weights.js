// Weights painted on the fractal: numbers from 0 to 1 in the cells of a box around it. The in-house
// effects read them to know where they come from (see WeightMap in engine/bake/effects.h).
import { F } from "./channels.js";

// { name, lo: the middle of the first cell, cell: its size, n: how many along x, y and z, layers: one text for each x }
export const weightGroups = () => F().weights || [];
export const findGroup = name => weightGroups().find(g => g.name === name);
// All of them as the program reads them. A name can hold anything but spaces and "=".
export const weightText = () => weightGroups().map(g => `${encodeURIComponent(g.name)}=${[...g.lo, g.cell, ...g.n].join(",")}:${g.layers.join(".")}`).join(" ");

// One layer of bytes as text: runs of zeros in one or two bytes, and other values after their number.
export function packLayer(v) {
  const out = [], n = v.length;
  let last = n;
  while (last > 0 && !v[last - 1]) last--;  // zeros at the end needn't be said
  for (let i = 0; i < last;) {
    let j = i;
    if (!v[i]) {
      while (j < last && !v[j] && j - i < 16384) j++;
      const k = j - i - 1;
      if (k < 64) out.push(k); else out.push(64 + (k >> 8), k & 255);
    } else {
      while (j < last && v[j] && j - i < 128) j++;
      out.push(127 + j - i);
      for (let k = i; k < j; k++) out.push(v[k]);
    }
    i = j;
  }
  let t = "";
  for (let i = 0; i < out.length; i += 8192) t += String.fromCharCode(...out.slice(i, i + 8192));
  return btoa(t);
}
export function unpackLayer(text, v) {
  const t = atob(text || "");
  for (let i = 0, at = 0; i < t.length && at < v.length;) {
    const c = t.charCodeAt(i++);
    if (c >= 128) for (let k = c - 127; k > 0 && at < v.length; k--) v[at++] = t.charCodeAt(i++);
    else at += c < 64 ? c + 1 : ((c - 64) << 8 | t.charCodeAt(i++)) + 1;
  }
  return v;
}
// The box for a fractal of this size: about 92 cells along the longest side, and two more on every side.
export function boxFor(lo, hi) {
  const cell = +(Math.max(...hi.map((x, i) => x - lo[i]), 1e-6) / 92).toPrecision(6);
  return { cell, lo: lo.map(x => +(x - 2 * cell).toPrecision(8)), n: lo.map((x, i) => Math.ceil((hi[i] - x) / cell) + 5) };
}
export const emptyGroup = (name, box) => ({ name, ...box, layers: Array(box.n[0]).fill("") });
// The values of a group, 0 to 1, with z as the fastest index.
export function valuesOf(g) {
  const [nx, ny, nz] = g.n, w = new Float32Array(nx * ny * nz), layer = new Uint8Array(ny * nz);
  for (let x = 0; x < nx; x++) {
    if (!g.layers[x]) continue;
    unpackLayer(g.layers[x], layer.fill(0));
    for (let i = 0; i < layer.length; i++) if (layer[i]) w[x * layer.length + i] = layer[i] / 255;
  }
  return w;
}
export function layerText(w, n, x) {
  const size = n[1] * n[2], v = new Uint8Array(size);
  for (let i = 0; i < size; i++) v[i] = Math.round(255 * Math.min(1, Math.max(0, w[x * size + i])));
  return packLayer(v);
}
// The value anywhere, from the eight cells around it.
export function valueIn(w, box, x, y, z) {
  const [nx, ny, nz] = box.n, a = (x - box.lo[0]) / box.cell, b = (y - box.lo[1]) / box.cell, c = (z - box.lo[2]) / box.cell;
  if (!(a >= 0 && b >= 0 && c >= 0 && a <= nx - 1 && b <= ny - 1 && c <= nz - 1)) return 0;
  const i = Math.min(a | 0, nx - 2), j = Math.min(b | 0, ny - 2), k = Math.min(c | 0, nz - 2), u = a - i, v = b - j, t = c - k, p = (i * ny + j) * nz + k, q = p + nz, r = p + ny * nz, s = r + nz;
  return (1 - u) * ((1 - v) * (w[p] * (1 - t) + w[p + 1] * t) + v * (w[q] * (1 - t) + w[q + 1] * t)) + u * ((1 - v) * (w[r] * (1 - t) + w[r + 1] * t) + v * (w[s] * (1 - t) + w[s + 1] * t));
}
