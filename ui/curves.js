// Formulas and keyframe curves. The bake engine evaluates the same text (engine/bake/expr.cpp),
// so both must agree; tests/ui.mjs compares them.

const C_FN = {
  sin: [1, Math.sin], cos: [1, Math.cos], tan: [1, Math.tan], asin: [1, Math.asin], acos: [1, Math.acos], atan: [1, Math.atan],
  atan2: [2, Math.atan2], sqrt: [1, Math.sqrt], abs: [1, Math.abs], exp: [1, Math.exp], log: [1, Math.log], ln: [1, Math.log],
  log2: [1, Math.log2], log10: [1, Math.log10], pow: [2, Math.pow], min: [2, Math.min], max: [2, Math.max],
  clamp: [3, (x, a, b) => Math.min(Math.max(x, a), b)], mix: [3, (a, b, u) => a + (b - a) * u], lerp: [3, (a, b, u) => a + (b - a) * u],
  smoothstep: [3, (a, b, x) => { const t = Math.min(Math.max((x - a) / (b - a), 0), 1); return t * t * (3 - 2 * t); }],
  floor: [1, Math.floor], ceil: [1, Math.ceil], round: [1, x => Math.sign(x) * Math.floor(Math.abs(x) + 0.5)], fract: [1, x => x - Math.floor(x)],
  sign: [1, Math.sign], mod: [2, (a, b) => a - b * Math.floor(a / b)], rad: [1, x => x * Math.PI / 180], deg: [1, x => x * 180 / Math.PI],
  pingpong: [2, (x, n) => { if (!n) return 0; const m = x - 2 * n * Math.floor(x / (2 * n)); return n - Math.abs(m - n); }],
  step: [2, (e, x) => x >= e ? 1 : 0],
};
const C_VARS = { frame: "frame", f: "frame", t: "t", time: "time", start: "start", end: "end", fps: "fps" };
const C_CONST = { pi: Math.PI, tau: 2 * Math.PI, e: Math.E };
export const EASES = ["sine", "quad", "cubic", "quart", "quint", "expo", "circ", "back", "bounce", "elastic"];
export const MODES = ["constant", "linear", "bezier", ...EASES];

// Blender's shapes of movement, from 0 to 1.
function easeIn(m, u) {
  switch (m) {
    case "sine": return 1 - Math.cos(u * Math.PI / 2);
    case "quad": return u * u;
    case "cubic": return u ** 3;
    case "quart": return u ** 4;
    case "quint": return u ** 5;
    case "expo": return (2 ** (10 * (u - 1)) - 0.0009765625) / 0.9990234375;
    case "circ": return 1 - Math.sqrt(Math.max(0, 1 - u * u));
    case "back": return u * u * (2.70158 * u - 1.70158);
    case "bounce": {
      let t = 1 - u;
      if (t < 1 / 2.75) return 1 - 7.5625 * t * t;
      if (t < 2 / 2.75) { t -= 1.5 / 2.75; return 1 - (7.5625 * t * t + 0.75); }
      if (t < 2.5 / 2.75) { t -= 2.25 / 2.75; return 1 - (7.5625 * t * t + 0.9375); }
      t -= 2.625 / 2.75; return 1 - (7.5625 * t * t + 0.984375);
    }
  }
  return u;
}
// Blender's elastic easing with its default amplitude (0.8) and period (4.1 frames).
function elasticShape(e, u, change, len) {
  if (u <= 0 || u >= 1 || change === 0) return u <= 0 ? 0 : 1;
  const period = 4.1, c = Math.abs(change);
  const wave = t => {
    let s = period / 4, f = 1, amp = 1;
    if (c > 0.8) { f = 0.8 / c; const x = Math.abs(t * len) / s; if (x < 1) f = f * x + (1 - x); }
    else { s = period / (2 * Math.PI) * Math.asin(change / 0.8); amp = 0.8 / change; }
    return f * amp * 2 ** (10 * t) * Math.sin((t * len - s) * 2 * Math.PI / period);
  };
  if (e === "in") return -wave(u - 1);
  if (e === "out") return wave(-u) + 1;
  return u < 0.5 ? -0.5 * wave(2 * u - 1) : 0.5 * wave(1 - 2 * u) + 1;
}
// The same, at the start, at the end or on both sides.
function easeShape(m, e, u) {
  if (m === "back" && e === "in-out") {
    const s = 1.70158 * 1.525, w = u < 0.5 ? 2 * u : 2 - 2 * u, b = w * w * ((s + 1) * w - s) / 2;
    return u < 0.5 ? b : 1 - b;
  }
  if (e === "in") return easeIn(m, u);
  if (e === "out") return 1 - easeIn(m, 1 - u);
  return u < 0.5 ? easeIn(m, 2 * u) / 2 : 1 - easeIn(m, 2 - 2 * u) / 2;
}
// The value between two keyframes.
function evalSegment(a, b, f) {
  if (a.mode === "constant") return a.v;
  const u = (f - a.f) / (b.f - a.f);
  if (a.mode === "bezier") {
    const h = a.b;
    if (a.v === b.v && h[1] === a.v && h[3] === a.v) return a.v;
    const x1 = Math.min(Math.max(h[0], a.f), b.f), x2 = Math.min(Math.max(h[2], a.f), b.f);
    let lo = 0, hi = 1, t = u;
    for (let i = 0; i < 60; i++) {
      const s = 1 - t, x = s * s * s * a.f + 3 * s * s * t * x1 + 3 * s * t * t * x2 + t * t * t * b.f;
      if (x < f) lo = t; else hi = t;
      t = (lo + hi) / 2;
    }
    const s = 1 - t;
    return s * s * s * a.v + 3 * s * s * t * h[1] + 3 * s * t * t * h[3] + t * t * t * b.v;
  }
  const e = a.mode === "smooth" ? u * u * (3 - 2 * u) : a.mode === "linear" ? u
    : a.mode === "elastic" ? elasticShape(a.ease, u, b.v - a.v, b.f - a.f) : easeShape(a.mode, a.ease, u);
  return a.v + (b.v - a.v) * e;
}
// The value of a curve at a frame, also before its first and after its last keyframe.
function evalCurve(c, f) {
  const k = c.keys, a = k[0], z = k[k.length - 1];
  if (k.length > 1 && c.extend === "cycle") { const n = z.f - a.f; f = f - n * Math.floor((f - a.f) / n); }
  if (f === a.f) return a.v;
  if (f === z.f) return z.v;
  if (f < a.f || f > z.f) {
    const left = f < a.f;
    if (k.length < 2 || c.extend !== "linear") return left ? a.v : z.v;
    const p = left ? k[0] : k[k.length - 2], q = left ? k[1] : z;
    let df = q.f - p.f, dv = p.mode === "constant" ? 0 : q.v - p.v;
    if (p.mode === "bezier") { df = left ? p.b[0] - p.f : q.f - p.b[2]; dv = left ? p.b[1] - p.v : q.v - p.b[3]; }
    const m = df > 0 ? dv / df : 0;
    return left ? a.v + m * (f - a.f) : z.v + m * (f - z.f);
  }
  let lo = 0, hi = k.length - 1;
  while (hi - lo > 1) { const m = (lo + hi) >> 1; if (k[m].f <= f) lo = m; else hi = m; }
  return evalSegment(k[lo], k[hi], f);
}

// text -> { fn(ctx), constant, curve (when the whole text is one keys(...)), error }
const compiled = new Map();
// Turns a text such as "8", "4+3*t" or "keys(...)" into a function of the frame. Results are kept.
export function compile(text) {
  let r = compiled.get(text);
  if (!r) {
    if (compiled.size > 400) compiled.clear();
    try { r = parseFormula(text); } catch (e) { r = { error: e.message, fn: () => NaN }; }
    compiled.set(text, r);
  }
  return r;
}
// Reads a formula. It follows the same rules as engine/bake/expr.cpp; the tests compare the two.
function parseFormula(s) {
  let i = 0, uses = false;
  const fail = m => { throw new Error(m); };
  const ws = () => { while (i < s.length && /\s/.test(s[i])) i++; };
  const eat = c => { ws(); if (s[i] === c) { i++; return true; } return false; };
  const number = () => {
    ws();
    const m = /^[-+]?(\d+\.?\d*|\.\d+)(e[-+]?\d+)?/i.exec(s.slice(i, i + 40));
    if (!m) return null;
    i += m[0].length;
    return Number(m[0]);
  };
  const word = () => { ws(); const m = /^[a-z][a-z-]*/i.exec(s.slice(i)); if (!m) return ""; i += m[0].length; return m[0].toLowerCase(); };
  const keys = () => {
    const c = { keys: [], extend: "hold" };
    uses = true;
    do {
      const f = number();
      if (f === null) {
        const how = word() === "extend" ? word() : "";
        if (!["linear", "cycle", "hold"].includes(how)) fail("keys(): expected 'frame value' or 'extend linear|cycle|hold'");
        c.extend = how;
        continue;
      }
      const v = number();
      if (v === null) fail("keys(): expected a value after the frame number");
      const k = { f, v, mode: "linear", ease: "in-out" };
      const w = word();
      if (w) {
        const d = w.indexOf("-"), m = d < 0 ? w : w.slice(0, d), e = d < 0 ? "" : w.slice(d + 1);
        k.mode = m === "hold" ? "constant" : m;
        if (!MODES.includes(k.mode) && m !== "smooth") fail(`keys(): unknown mode '${m}'`);
        if (e && !["in", "out", "in-out"].includes(e)) fail("keys(): use -in, -out or -in-out after the mode");
        if (e) k.ease = e;
        if (m === "bezier") {
          k.b = [number(), number(), number(), number()];
          if (k.b.includes(null)) fail("keys(): bezier needs 4 numbers (frame value of each handle)");
        }
      }
      c.keys.push(k);
    } while (eat(","));
    if (!eat(")")) fail("expected ')'");
    if (!c.keys.length) fail("keys() needs at least one keyframe");
    c.keys.sort((a, b) => a.f - b.f);
    for (let j = 1; j < c.keys.length; j++) if (c.keys[j].f === c.keys[j - 1].f) fail("keys(): two keyframes on the same frame");
    return c;
  };
  const expr = () => {
    let a = term();
    for (;;) {
      const x = a;
      if (eat("+")) { const b = term(); a = c => x(c) + b(c); }
      else if (eat("-")) { const b = term(); a = c => x(c) - b(c); }
      else return a;
    }
  };
  const term = () => {
    let a = unary();
    for (;;) {
      const x = a;
      if (eat("*")) { const b = unary(); a = c => x(c) * b(c); }
      else if (eat("/")) { const b = unary(); a = c => x(c) / b(c); }
      else if (eat("%")) { const b = unary(); a = c => { const p = x(c), q = b(c); return p - q * Math.floor(p / q); }; }
      else return a;
    }
  };
  const unary = () => {
    if (eat("-")) { const a = unary(); return c => -a(c); }
    if (eat("+")) return unary();
    const a = atom();
    if (eat("^")) { const b = unary(); return c => Math.pow(a(c), b(c)); }
    return a;
  };
  const atom = () => {
    ws();
    if (i >= s.length) fail("unexpected end");
    if (/[\d.]/.test(s[i])) { const v = number(); if (v === null) fail("bad number"); return () => v; }
    const m = /^[a-z_]\w*/i.exec(s.slice(i));
    if (m) {
      i += m[0].length;
      const id = m[0].toLowerCase();
      if (eat("(")) {
        if (id === "keys") { const c = keys(); return x => evalCurve(c, x.frame); }
        const fn = C_FN[id];
        if (!fn) fail(`unknown function '${id}'`);
        const a = [];
        if (!eat(")")) { do a.push(expr()); while (eat(",")); if (!eat(")")) fail("expected ')'"); }
        if (a.length !== fn[0]) fail(`function '${id}' takes ${fn[0]} argument(s)`);
        return c => fn[1](...a.map(g => g(c)));
      }
      if (C_VARS[id]) { uses = true; const n = C_VARS[id]; return c => c[n]; }
      if (id in C_CONST) return () => C_CONST[id];
      fail(`unknown name '${id}'`);
    }
    if (eat("(")) { const a = expr(); if (!eat(")")) fail("expected ')'"); return a; }
    fail(`unexpected '${s[i]}'`);
  };
  const only = /^\s*keys\s*\(/i.exec(s);
  if (only) {
    i = only[0].length;
    const c = keys();
    ws();
    if (i >= s.length) return { fn: x => evalCurve(c, x.frame), constant: false, curve: c };
    i = 0;
  }
  const fn = expr();
  ws();
  if (i < s.length) fail(`unexpected '${s[i]}'`);
  return { fn, constant: !uses };
}

// ---------- editable curves: keyframes with two handles each, like Blender's F-curves ----------
let keyId = 1;
export const nextKeyId = () => keyId++;
export const newKey = (f, v, mode = "bezier", ease = "auto") =>
  ({ id: keyId++, f, v, mode, ease, l: [f, v], r: [f, v], tl: "auto_clamped", tr: "auto_clamped", s: false, sl: false, sr: false });

// Blender's automatic easing: ease in, except back / bounce / elastic, which ease out.
const easeOf = k => k.ease !== "auto" ? k.ease : ["back", "bounce", "elastic"].includes(k.mode) ? "out" : "in";
export const tidy = (x, d = 6) => String(+(+x).toFixed(d));
// Moves every keyframe of a curve, with its handles, to another time.
export function retime(c, at) {
  for (const k of c.keys) { k.f = +tidy(at(k.f), 3); k.l = [at(k.l[0]), k.l[1]]; k.r = [at(k.r[0]), k.r[1]]; }
  calcHandles(c);
}

// Places the automatic handles of a curve, as Blender does.
export function calcHandles(c) {
  const K = c.keys, isAuto = t => t === "auto" || t === "auto_clamped";
  K.forEach((k, i) => {
    const p = K[i - 1], n = K[i + 1];
    if (!p && !n) {
      if (k.tl !== "free" && k.tl !== "aligned") k.l = [k.f - 5, k.v];
      if (k.tr !== "free" && k.tr !== "aligned") k.r = [k.f + 5, k.v];
      return;
    }
    const P = p || { f: 2 * k.f - n.f, v: 2 * k.v - n.v }, N = n || { f: 2 * k.f - p.f, v: 2 * k.v - p.v };
    const ax = k.f - P.f, ay = k.v - P.v, bx = N.f - k.f, by = N.v - k.v;
    if (isAuto(k.tl) || isAuto(k.tr)) {
      const ty = by / bx + ay / ax, len = 2 * 2.5614, la = Math.min(ax, 5 * bx), lb = Math.min(bx, 5 * ax);
      const flatEnd = (!p || !n) && c.extend !== "linear";
      const extreme = p && n && ((P.v <= k.v && N.v <= k.v) || (P.v >= k.v && N.v >= k.v));
      let lv = k.v - ty * la / len, rv = k.v + ty * lb / len;
      const lx = k.f - 2 * la / len, rx = k.f + 2 * lb / len;
      const clamp = (v, to) => to <= k.v ? Math.max(v, to) : Math.min(v, to);
      if (isAuto(k.tl) && k.tl === "auto_clamped") {
        const was = lv;
        lv = extreme ? k.v : p ? clamp(lv, P.v) : lv;
        if (lv !== was && isAuto(k.tr)) rv = k.v + (k.v - lv) * (rx - k.f) / (k.f - lx);
      }
      if (isAuto(k.tr) && k.tr === "auto_clamped") {
        const was = rv;
        rv = extreme ? k.v : n ? clamp(rv, N.v) : rv;
        if (rv !== was && isAuto(k.tl)) lv = k.v - (rv - k.v) * (k.f - lx) / (rx - k.f);
      }
      if (flatEnd) lv = rv = k.v;
      if (isAuto(k.tl)) k.l = [lx, lv];
      if (isAuto(k.tr)) k.r = [rx, rv];
    }
    if (k.tl === "vector") k.l = [k.f - ax / 3, k.v - ay / 3];
    if (k.tr === "vector") k.r = [k.f + bx / 3, k.v + by / 3];
    k.l[0] = Math.min(k.l[0], k.f);
    k.r[0] = Math.max(k.r[0], k.f);
  });
}
// The two handles of a segment, shortened (as Blender does) when they reach past the other keyframe.
function segHandles(a, b) {
  const n = b.f - a.f, cut = (p, h) => { const d = Math.abs(h[0] - p.f), s = d > n ? n / d : 1; return [p.f + (h[0] - p.f) * s, p.v + (h[1] - p.v) * s]; };
  return [...cut(a, a.r), ...cut(b, b.l)];
}
// Writes a curve as the text the engine reads.
export function curveText(c) {
  const out = c.keys.map((k, i) => {
    const n = c.keys[i + 1];
    let s = `${tidy(k.f, 3)} ${tidy(k.v)}`;
    const linearEnd = c.extend === "linear" && (i === 0 || i === c.keys.length - 2);
    if (!n) return s;
    if (k.mode === "bezier") {
      const h = segHandles(k, n), flat = tidy(h[1]) === tidy(k.v) && tidy(h[3]) === tidy(n.v), d = (n.f - k.f) / 3;
      if (flat && tidy(k.v) === tidy(n.v)) return s;
      if (flat && !linearEnd && Math.abs(h[0] - k.f - d) < 1e-3 && Math.abs(n.f - h[2] - d) < 1e-3) return s + " smooth";
      return s + " bezier " + [tidy(h[0], 4), tidy(h[1]), tidy(h[2], 4), tidy(h[3])].join(" ");
    }
    if (k.mode === "linear" || tidy(k.v) === tidy(n.v)) return s;
    return s + " " + (k.mode === "constant" ? "hold" : k.mode + "-" + easeOf(k));
  });
  if (c.extend !== "hold") out.push("extend " + c.extend);
  return `keys(${out.join(", ")})`;
}
// Editable form of a keys(...) text. Shapes are kept exactly; handles given as numbers stay where they are.
export function curveFrom(raw) {
  const soft = raw.keys.some(k => k.mode === "smooth" || k.mode === "bezier");
  const K = raw.keys.map(k => newKey(k.f, k.v, k.mode === "smooth" ? "bezier" : k.mode, k.ease));
  const set = new Set();
  raw.keys.forEach((k, i) => {
    const a = K[i], b = K[i + 1];
    if (!b) { a.mode = i ? K[i - 1].mode : "bezier"; return; }
    const d = (b.f - a.f) / 3, pause = soft && k.mode === "linear" && a.v === b.v;
    if (pause) a.mode = "bezier";
    if (a.mode !== "bezier") return;
    const h = k.b || [a.f + d, a.v, b.f - d, b.v];
    a.r = [h[0], h[1]]; a.tr = "free"; b.l = [h[2], h[3]]; b.tl = "free";
    set.add(a.id + "r"); set.add(b.id + "l");
  });
  for (const k of K) {
    if (!set.has(k.id + "l") || !set.has(k.id + "r")) continue;
    const ml = (k.v - k.l[1]) / (k.f - k.l[0] || 1), mr = (k.r[1] - k.v) / (k.r[0] - k.f || 1);
    if (Math.abs(ml - mr) < 1e-6) k.tl = k.tr = "aligned";
  }
  const c = { keys: K, extend: raw.extend };
  calcHandles(c);
  return c;
}
// Few keyframes that follow any formula: split at the worst frame until every frame fits.
export function bakeCurve(fn, a, b, error = 2e-4) {
  const V = new Map(), at = f => { if (!V.has(f)) V.set(f, fn(f)); return V.get(f); };
  let lo = Infinity, hi = -Infinity;
  for (let f = a; f <= b; f++) { lo = Math.min(lo, at(f)); hi = Math.max(hi, at(f)); }
  const tol = Math.max((hi - lo) * error, 1e-6), ends = new Set([a, b]);
  const slope = (f, side) => side > 0 ? (f + 1 <= b ? -1.5 * at(f) + 2 * at(f + 1) - 0.5 * at(Math.min(f + 2, b)) : 0)
                                      : (f - 1 >= a ? 1.5 * at(f) - 2 * at(f - 1) + 0.5 * at(Math.max(f - 2, a)) : 0);
  const seg = (p, q) => { const d = (q - p) / 3; return { mode: "bezier", f: p, v: at(p), b: [p + d, at(p) + slope(p, 1) * d, q - d, at(q) - slope(q, -1) * d] }; };
  const fit = (p, q) => {
    if (q - p < 2) return;
    const s = seg(p, q), e = { f: q, v: at(q) };
    let worst = 0, w = p;
    for (let f = p + 1; f < q; f++) { const d = Math.abs(evalSegment(s, e, f) - at(f)); if (d > worst) { worst = d; w = f; } }
    if (worst <= tol) return;
    ends.add(w); fit(p, w); fit(w, q);
  };
  if (b > a) fit(a, b);
  const F = [...ends].sort((x, y) => x - y);
  return curveFrom({ extend: "hold", keys: F.map((f, i) => i < F.length - 1 ? (F[i + 1] - f < 2 ? { f, v: at(f), mode: "linear", ease: "in-out" } : { ...seg(f, F[i + 1]), ease: "in-out" })
                                                                          : { f, v: at(f), mode: "linear", ease: "in-out" }) });
}
// The same curve with fewer keyframes, no farther from it than `error` times its range.
export function simplifyCurve(c, error) {
  const a = Math.round(c.keys[0].f), b = Math.round(c.keys[c.keys.length - 1].f);
  if (c.keys.length < 3 || b - a < 2 || c.keys.some(k => k.mode === "constant")) return c;
  const fn = compile(curveText(c)).fn, r = bakeCurve(f => fn({ frame: f }), a, b, error);
  if (r.keys.length >= c.keys.length) return c;
  r.extend = c.extend;
  for (const k of r.keys) k.s = true;
  return r;
}
