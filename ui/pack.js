// What a project file carries inside: the "What to pack" panel of Scene Config,
// the same choices in the save window, and the list of files a project uses.
import { S, h, api, quietly, markChanged, refresh, bytes, on } from "./core.js";
import { Panel, check, select, note } from "./controls.js";
import { HINTS } from "./hints.js";
import { pref } from "./prefs.js";

// The names are those of PackOptions in engine/studio/project.h.
export const KINDS = [
  ["volumes", "Volumes"], ["sequences", "Animated volumes"], ["mesh", "Meshes"], ["meshFrames", "Animated meshes"],
  ["code", "Code files"], ["images", "Image textures"], ["thumbnail", "Preview picture"],
];
const LARGE = ["volumes", "sequences", "mesh", "meshFrames", "images"];
export const COMPRESSION = [["none", "None"], ["fast", "Fast"], ["balanced", "Balanced"], ["smallest", "Smallest"]];
export const PRECISION = [["exact", "Exact"], ["high", "High"], ["compact", "Compact"]];

// Fills in what older projects don't have: until 0.1.31, one switch was for everything large.
export function complete(p) {
  const all = !!p?.volumes;
  return { volumes: all, sequences: p?.sequences ?? all, mesh: p?.mesh ?? all, meshFrames: p?.meshFrames ?? all, images: p?.images ?? all, code: p?.code ?? true, thumbnail: p?.thumbnail ?? true,
    compression: p?.compression || "balanced", precision: p?.precision || "exact" };
}
export const packing = () => complete(S.doc.pack || pref("pack"));
export const packsLarge = p => LARGE.some(k => p[k]);

// ---- the files of the project, asked for when something changed
let files = [], asked = "", whole = () => S.doc;
export const useWhole = f => { whole = f; };  // from files.js, which knows where the baked fractal is
export async function projectFiles() {
  const doc = whole();
  return (await api("files", { doc: { fractal: { settings: { mesh: doc.fractal.settings.mesh, kernel: doc.fractal.settings.kernel } }, scene: { volumes: doc.scene.volumes, environment: doc.scene.environment } } })).files;
}
function look() {
  const d = whole(), key = JSON.stringify([d.scene.volumes.map(v => v.path), d.scene.environment.hdriPath, d.fractal.settings.mesh, d.fractal.settings.kernel, d.fractal.baked?.key]);
  if (key === asked) return;
  asked = key;
  projectFiles().then(f => { files = f; refresh(); }).catch(() => { files = []; });
}
on("loaded", () => { asked = ""; });
export function sizeOf(kind) {
  const mine = files.filter(f => f.kind === kind), sum = mine.reduce((n, f) => n + f.bytes, 0);
  return !mine.length ? "" : mine.every(f => f.missing) ? "missing" : bytes(sum);
}

// Shared by Scene Config and the settings window, where new projects get their start.
export function packPanel(defaults) {
  const get = () => defaults ? complete(pref("pack")) : packing(), put = defaults || (p => { quietly(() => { S.doc.pack = p; }); markChanged(); refresh(); });
  const title = defaults ? "What new projects pack" : "What to pack";
  return new Panel(title, [
    note("Packed files travel inside the .quasi file, so it works on any computer. The others are only remembered by their place."),
    ...KINDS.map(([k, label]) => {
      const c = check({ label, get: () => get()[k], set: v => put({ ...get(), [k]: v }) });
      if (defaults) return c;
      const size = h("span", { class: "size" }), r = c.refresh;
      c.el.append(size);
      return { ...c, refresh: () => { r(); look(); size.textContent = sizeOf(k); } };
    }),
    select({ label: "Compression", names: "pack.compression", hint: HINTS["pack.compression"], options: COMPRESSION, get: () => get().compression, set: v => put({ ...get(), compression: v }), off: () => !packsLarge(get()) }),
    select({ label: "Precision", names: "pack.precision", hint: HINTS["pack.precision"], options: PRECISION, get: () => get().precision, set: v => put({ ...get(), precision: v }), off: () => !(get().volumes || get().sequences) }),
    !defaults && note(() => {
      const p = get(), sum = files.filter(f => p[f.kind] && !f.missing).reduce((n, f) => n + f.bytes, 0), gone = files.filter(f => f.missing).map(f => f.name);
      return (packsLarge(p) && sum ? `The next save packs ${bytes(sum)}, before compression.` : "The next save packs nothing large.") + (gone.length ? ` Not found: ${gone.join(", ")}.` : "");
    }),
  ].filter(Boolean));
}

// The same choices as plain elements, for the window that asks where to save.
export function packChoices(p) {
  const boxes = KINDS.map(([k, label]) => [k, h("input", { type: "checkbox", id: "pk_" + k, checked: p[k] }), label]);
  const list = (id, options, now) => h("select", { id }, options.map(([v, t]) => new Option(t, v, false, v === now)));
  const c = list("pk_c", COMPRESSION, p.compression), q = list("pk_p", PRECISION, p.precision);
  const read = () => ({ ...Object.fromEntries(boxes.map(([k, b]) => [k, b.checked])), compression: c.value, precision: q.value });
  const more = h("div", { class: "rows" }, ...[["pk_c", "Compression", c], ["pk_p", "Precision", q]].map(([id, label, el]) => h("div", { class: "row", title: HINTS["pack." + label.toLowerCase()] }, h("label", { for: id }, label), el)));
  const show = () => more.classList.toggle("hidden", !packsLarge(read()));
  const el = h("div", { class: "rows" }, h("p", { class: "note" }, "What should travel inside the project file? The rest is only remembered by its place."),
    ...boxes.map(([k, b, label]) => { b.onchange = show; return h("div", { class: "row check", title: HINTS[label] }, b, h("label", { for: "pk_" + k }, label), h("span", { class: "size" }, sizeOf(k))); }), more);
  show();
  return { el, read };
}
