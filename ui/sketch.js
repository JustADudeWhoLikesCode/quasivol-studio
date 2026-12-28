// The quick sketch on the Fractal page: a ray marcher on the graphics card that
// uses the same formula as engine/bake/fractal.cpp. Only the built-in formula can be sketched.
import { pref } from "./prefs.js";
import { S, $, emit } from "./core.js";
import { CHANS, CHANNELS, get, valueAt, errorOf } from "./channels.js";

const V = { yaw: 0.64, pitch: 0.42, half: 1.45, scale: 1, still: 1, times: 0, drawn: "", ok: false, queued: false, moving: false };
const VIEWS = { angle: [0.64, 0.42], front: [0, 0], side: [Math.PI / 2, 0], top: [0, Math.PI / 2] };
const PV_FS = `precision highp float;
uniform vec2 res; uniform float hw, P, M, B, TH, PH, MX; uniform vec3 J, R, U, F; uniform int IT; uniform bool LAT; uniform float ED;
float trap; bool solid;
float de(vec3 p) {
  vec3 z = p, c = (1. - MX) * p + MX * J; float dr = 1.; trap = 1e9; solid = false;
  for (int i = 0; i <= 64; i++) {
    float r = length(z); trap = min(trap, r);
    if (r > B) return max(0., .5 * (log(r) - pow(P, float(i) - M) * log(B)) * r / dr);
    if (i >= IT) { solid = true; return 0.; }
    float rho = length(z.xy), th = (LAT ? atan(z.z, max(rho, 1e-12)) : atan(max(rho, 1e-12), z.z)) * P + TH;
    float ph = (rho > 1e-9 ? atan(z.y, z.x) : 0.) * P + PH, rp = pow(max(r, 1e-9), P);
    dr = min(P * rp / max(r, 1e-9) * dr + 1. - MX, 1e30);
    z = rp * (LAT ? vec3(cos(th) * cos(ph), cos(th) * sin(ph), sin(th)) : vec3(sin(th) * cos(ph), sin(th) * sin(ph), cos(th))) + c;
  }
  solid = true; return 0.;
}
void main() {
  vec2 q = (2. * gl_FragCoord.xy - res) / res.y * hw; float px = 2. * hw / res.y, t = 0., far = 4.8; bool hit = false; float n = 0., film = 0., lim = max(ED, 0.);
  vec3 o = q.x * R + q.y * U - 2.4 * F, p = o;
  for (int i = 0; i < 420; i++) {
    p = o + t * F; float d = de(p);
    if (solid || d < lim) { hit = true; break; }
    if (d < px * .55) film += 1.; else if (film < 1.) n += 1.;
    t += max(d * .95, px * .45); if (t > far) break;
  }
  vec3 col = vec3(.012, .018, .012);
  if (hit) {
    float tr = trap; vec2 e = vec2(1., -1.) * px * 1.2; vec3 s = p - F * px * 1.5;
    vec3 N = e.xyy * de(s + e.xyy) + e.yyx * de(s + e.yyx) + e.yxy * de(s + e.yxy) + e.xxx * de(s + e.xxx);
    N = length(N) > 1e-12 ? normalize(N) : -F;
    vec3 base = mix(vec3(.1, .62, .08), vec3(.86, 1., .74), smoothstep(.25, 1., tr));
    float l = .25 + .75 * max(dot(N, normalize(-F + .55 * U - .45 * R)), 0.) + .18 * max(dot(N, R), 0.);
    col = base * l * mix(1., .28, clamp(n / 70., 0., 1.)) * mix(1.1, .55, clamp((t - 1.2) / 2.6, 0., 1.));
  }
  col = pow(clamp(col, 0., 1.), vec3(hit ? .6 : 1.));
  if (!hit && film > 0.) col += vec3(.05, .2, .04) * min(1., .35 + film * .03);  // thin film: nearly nothing in the render
  gl_FragColor = vec4(col, hit ? 1. : film > 0. ? .5 : 0.);
}`;
const SOLID_PX = 80;
// Width of the soft edge in fractal units, if it is wide enough to show up in a render; otherwise 0.
function softEdge() {
  const vox = get("voxel_size") || 2.4 / (get("resolution") || 512), w = valueAt("edge") * vox;
  return w >= 0.02 ? w / 2 : 0;
}
// How much of what the picture shows is solid: 1 = all, 0 = only film, null = nothing there.
function solidShare() {
  const gl = V.gl, n = SOLID_PX, a = new Uint8Array(n * n * 4);
  gl.bindFramebuffer(gl.FRAMEBUFFER, V.fb); gl.viewport(0, 0, n, n); gl.uniform2f(V.u.res, n, n);
  gl.drawArrays(gl.TRIANGLES, 0, 3); gl.readPixels(0, 0, n, n, gl.RGBA, gl.UNSIGNED_BYTE, a);
  gl.bindFramebuffer(gl.FRAMEBUFFER, null);
  let solid = 0, film = 0;
  for (let i = 3; i < a.length; i += 4) if (a[i] > 200) solid++; else if (a[i] > 60) film++;
  return solid + film ? solid / (solid + film) : null;
}
const message = m => { $("sk_msg").textContent = m; $("sk_msg").classList.toggle("hidden", !m); };
// Prepares the quick view, which the graphics card draws in the page itself.
export function initSketch() {
  const cv = $("sketch"), gl = cv.getContext("webgl", { antialias: false, alpha: false });
  const fail = m => { V.problem = m; message(m); };
  if (!gl) return fail("The sketch needs WebGL, which is turned off here. Use the Volume preview instead.");
  const sh = (type, src) => { const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s); return s; };
  const pr = gl.createProgram();
  gl.attachShader(pr, sh(gl.VERTEX_SHADER, "attribute vec2 a; void main() { gl_Position = vec4(a, 0., 1.); }"));
  const fs = sh(gl.FRAGMENT_SHADER, PV_FS);
  gl.attachShader(pr, fs); gl.linkProgram(pr);
  if (!gl.getProgramParameter(pr, gl.LINK_STATUS)) return fail("The sketch couldn't start on this graphics card. Use the Volume preview instead. " + (gl.getShaderInfoLog(fs) || gl.getProgramInfoLog(pr)));
  gl.useProgram(pr);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0); gl.bindAttribLocation(pr, 0, "a"); gl.vertexAttribPointer(gl.getAttribLocation(pr, "a"), 2, gl.FLOAT, false, 0, 0);
  V.u = Object.fromEntries(["res", "hw", "P", "M", "B", "TH", "PH", "MX", "J", "R", "U", "F", "IT", "LAT", "ED"].map(n => [n, gl.getUniformLocation(pr, n)]));
  // a small hidden copy of the picture, to count how much of it is solid and how much is film
  const tex = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, SOLID_PX, SOLID_PX, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  V.fb = gl.createFramebuffer(); gl.bindFramebuffer(gl.FRAMEBUFFER, V.fb);
  gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, tex, 0);
  gl.bindFramebuffer(gl.FRAMEBUFFER, null);
  V.gl = gl; V.ok = true;
  cv.addEventListener("webglcontextlost", e => { e.preventDefault(); V.ok = false; fail("The graphics card reset the sketch. Reload the page to bring it back."); });
  let drag = null;
  cv.onpointerdown = e => { drag = [e.clientX, e.clientY, V.yaw, V.pitch]; cv.setPointerCapture(e.pointerId); };
  cv.onpointermove = e => {
    if (!drag) return;
    V.yaw = drag[2] - (e.clientX - drag[0]) * 1e-4 * pref("turnSpeed");
    V.pitch = Math.min(Math.max(drag[3] + (e.clientY - drag[1]) * 1e-4 * pref("turnSpeed"), -Math.PI / 2), Math.PI / 2);
    drawSketch(true);
  };
  cv.onpointerup = cv.onpointercancel = e => {
    const still = drag && Math.hypot(e.clientX - drag[0], e.clientY - drag[1]) < 3;
    drag = null; drawSketch();
    if (still && e.type === "pointerup" && (e.button === 2 || (e.ctrlKey && /Mac/.test(navigator.platform)))) emit("view-menu", { x: e.clientX, y: e.clientY, id: "fractal", sketch: true });
  };
  cv.addEventListener("wheel", e => { e.preventDefault(); V.half = Math.min(Math.max(V.half * Math.exp(e.deltaY * 1e-5 * pref("zoomSpeed")), 0.15), 3); drawSketch(); }, { passive: false });
  cv.ondblclick = () => lookFrom("angle");
  new ResizeObserver(() => drawSketch()).observe(cv.parentElement);
}
export function lookFrom(v) { [V.yaw, V.pitch] = VIEWS[v]; V.half = 1.45; drawSketch(); }
// The inverse of R = Rz·Ry·Rx (degrees), the rotation that the engine bakes.
function unrotate(rx, ry, rz) {
  const d = Math.PI / 180, cx = Math.cos(rx * d), sx = Math.sin(rx * d), cy = Math.cos(ry * d), sy = Math.sin(ry * d), cz = Math.cos(rz * d), sz = Math.sin(rz * d);
  return (x, y, z) => [cz * cy * x + sz * cy * y - sy * z,
    (cz * sy * sx - sz * cx) * x + (sz * sy * sx + cz * cx) * y + cy * sx * z,
    (cz * sy * cx + sz * sx) * x + (sz * sy * cx - cz * sx) * y + cy * cx * z];
}
export const sketchWaits = () => !!V.queued;
export function drawSketch(moving) {
  V.moving = moving;
  if (V.queued) return;
  V.queued = true;
  requestAnimationFrame(() => { V.queued = false; render(); emit("sketched"); });
}
// Draws the sketch at the current frame, if anything about it has changed. Without a graphics card one picture can
// take seconds, so slow computers get a coarser one.
function render() {
  const cv = $("sketch"), box = cv.parentElement;
  if (!V.ok || !box.clientWidth || !S.doc) return;
  const v = Object.fromEntries(CHANS.map(k => [k, valueAt(k)]));
  const bad = CHANS.slice(0, 12).find(k => !Number.isFinite(v[k]));
  const m = bad ? `${CHANNELS[bad].label}: ${errorOf(bad) || "not a number"}` : v.power < 1 || v.power > 32 ? "Power must be between 1 and 32." : v.iterations < 1 ? "Detail must be at least 1." : v.bailout < 1.05 ? "Bailout must be at least 1.05." : "";
  message(m);
  if (m) return;
  const gl = V.gl, [most, wide] = { fast: [1, 480], standard: [1.5, 900], sharp: [2, 1600] }[pref("sketch")] || [1.5, 900], dpr = Math.min(window.devicePixelRatio || 1, most), side = Math.min(box.clientWidth, box.clientHeight);
  const k = Math.min(1, wide / (side * dpr)) * dpr * (V.moving ? Math.min(V.scale, V.still) : V.still), W = Math.max(96, Math.round(box.clientWidth * k)), H = Math.max(96, Math.round(box.clientHeight * k));
  const key = [W, H, V.yaw, V.pitch, V.half, get("formula"), softEdge(), ...Object.values(v)].join();
  if (key === V.drawn) return;
  V.drawn = key;
  if (cv.width !== W || cv.height !== H) { cv.width = W; cv.height = H; }
  const cy = Math.cos(V.yaw), sy = Math.sin(V.yaw), cp = Math.cos(V.pitch), sp = Math.sin(V.pitch), u = V.u;
  const turn = unrotate(v.rotation_x, v.rotation_y, v.rotation_z);  // turning the fractal = turning the camera the other way
  gl.uniform3f(u.R, ...turn(cy, sy, 0));                         // front view: X to the right, Z up, looking along +Y
  gl.uniform3f(u.F, ...turn(-sy * cp, cy * cp, -sp));
  gl.uniform3f(u.U, ...turn(-sy * sp, cy * sp, cp));
  gl.uniform1f(u.hw, V.half * Math.max(1, H / W));
  gl.uniform1f(u.P, v.power); gl.uniform1f(u.M, v.iterations);
  gl.uniform1f(u.B, Math.min(v.bailout, 10 ** (17 / v.power)));
  gl.uniform1f(u.TH, v.theta_phase * Math.PI / 180 % (2 * Math.PI)); gl.uniform1f(u.PH, v.phi_phase * Math.PI / 180 % (2 * Math.PI));
  gl.uniform1f(u.MX, v.julia_mix); gl.uniform3f(u.J, v.julia_x, v.julia_y, v.julia_z);
  gl.uniform1i(u.IT, Math.min(Math.ceil(v.iterations - 1e-9), 64)); gl.uniform1i(u.LAT, get("formula") === "latitude" ? 1 : 0);
  gl.uniform1f(u.ED, softEdge());
  const t0 = performance.now(), share = solidShare();
  $("sk_film").textContent = share === null ? "Nothing here: this frame would be empty." : share < 0.03 ? "Only a thin film, nothing solid: this would render almost empty. Try fewer iterations or smaller Julia values."
    : share < 0.35 ? "See-through parts are only a thin film and will hardly show in a render." : "";
  gl.viewport(0, 0, W, H); gl.uniform2f(u.res, W, H);
  gl.drawArrays(gl.TRIANGLES, 0, 3);
  gl.readPixels(0, 0, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array(4));  // wait for the card, to pick a size that moves smoothly
  const ms = performance.now() - t0;
  if (++V.times === 1) {  // the first one includes preparing the shader, so it is judged by a second
    if (ms > 150) { V.still = 0.4; drawSketch(V.moving); }
    return;
  }
  if (!V.moving) {
    if (ms > 150) V.still = Math.max(0.25, V.still * Math.sqrt(150 / ms));
    else if (ms < 40 && V.still < 1) { V.still = Math.min(1, V.still * 1.5); drawSketch(); }  // there is time for a finer one
    return;
  }
  V.scale = Math.min(1, Math.max(0.25, V.scale * (ms > 30 ? 0.85 : ms < 14 ? 1.06 : 1)));
}
