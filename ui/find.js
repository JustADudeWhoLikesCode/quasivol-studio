// Help > Search settings: finds any setting or command by its name or its
// description, then opens the right page and panel and points at it.
import { S, h, on, toast, dialog, complain, refresh } from "./core.js";
import { allPanels } from "./controls.js";
import { HINTS, PANEL_HINTS } from "./hints.js";
import { SHORTCUTS, run, hintFor } from "./shortcuts.js";
import { openSettings, settingRows } from "./settings.js";
import { selected } from "./viewport.js";

// What people call things in other programs.
const ALSO = { "Escape distance": "bailout", "Detail (iterations)": "iterations max steps", "Fold": "theta phase", "Twist": "phi phase", "Precision": "bit depth half float", "Resolution": "voxels quality size", "Frames per second": "fps frame rate",
  "Shadows and light": "emission", "Noise removal": "denoise denoiser", "Surroundings": "world environment hdri background sky", "Focus distance": "depth of field dof", "Focal length": "lens fov zoom", "What to pack": "embed include share" };
const PAGE = { fractal: "Fractal", code: "Code", bake: "Bake", scene: "Scene", shading: "Shading", render: "Render", config: "Scene Config" };

// main.js hands over how the pages are made and shown.
let app = null;
export const initFind = a => { app = a; };

// Every page is built once, unseen, to read what is on it. The Scene page depends
// on what is selected, so it is built for one object of each kind.
function collect() {
  const list = [], seen = new Set(), was = S.selection;
  const add = (page, panels, select) => {
    for (const p of allPanels(panels)) {
      const rows = [...p.rows, ...(p.now ? p.now.rows() : [])].flatMap(r => r.list ? r.list.map(([, b]) => ({ label: b.label, about: HINTS[b.label] || "" })) : [r]);
      for (const r of [{ label: p.title, about: PANEL_HINTS[p.title] || "", heading: true }, ...rows]) {
        const label = typeof r.label === "string" ? r.label : "", id = [p.title, label].join("|");  // the camera is on two pages
        if (!label || seen.has(id)) continue;
        seen.add(id);
        const about = r.hint || HINTS[`${p.title}/${label}`] || HINTS[r.names] || HINTS[label] || r.about || "";
        list.push({ label, about: typeof about === "string" ? about : "", where: `${PAGE[page]} › ${p.title}`, words: ALSO[label] || "", go: () => show(page, p.title, label, select) });
      }
    }
  };
  try {
    for (const page of ["fractal", "bake", "scene", "shading", "render", "config"]) {
      const s = S.doc.scene, picks = page === "scene" ? ["fractal", ...s.volumes.slice(0, 1).map(v => v.id), ...["sun", "spot", "point"].map(k => s.lights.find(l => l.kind === k)?.id), "environment", "camera"].filter(Boolean) : [was];
      for (const id of new Set(picks)) { S.selection = id; if (page === "scene" && !selected() && id !== "environment") continue; add(page, app.pages[page](), page === "scene" ? id : undefined); }
    }
  } finally { S.selection = was; }
  for (const [title, panel, label, about] of settingRows()) list.push({ label, about, where: `Settings › ${title} › ${panel}`, words: ALSO[label] || "", go: () => openSettings(title, label) });
  for (const { area, id, label } of SHORTCUTS) if (area === "app" && id !== "help.find") list.push({ label: label.replace(/…$/, ""), about: "", where: "Command", keys: hintFor(area, id), words: "", go: () => run(area, id) });
  return list;
}

// Opens the place of a setting and makes it blink. The panels may be built anew meanwhile, such as when the first
// picture of a volume arrives, so the setting is looked up again after every drawing until the blinking is over.
let stopShowing = () => {};
function show(page, panel, label, select) {
  stopShowing();
  if (select !== undefined && select !== S.selection) S.selection = select;
  app.open(page);
  let marked = null, frames = 0, timer = 0;
  const stop = () => { off(); clearTimeout(timer); marked?.classList.remove("found"); marked = null; };
  const place = () => {
    const all = app.shown(), p = allPanels(all).find(x => x.title === panel);
    if (!p) return;
    const r = label === panel ? null : p.rows.find(x => x.label === label || x.list?.some(([, b]) => b.label === label));
    if (frames < 3) {
      // Panels can be inside others.
      const open = l => l.some(x => { const here = x === p || open(x.inside); if (here) x.el.open = true; return here; });
      open(all);
      if (r?.adv && r.el.classList.contains("hidden") && p.tick && !p.tick.checked) { p.tick.checked = true; p.tick.onchange(); }
    }
    if (++frames < 3) { refresh(); return; }  // opened panels need a moment until they can be scrolled to
    const el = r ? r.el : p.head, at = el.offsetParent ? el : p.head;
    if (at === marked) return;
    at.classList.add("found");
    if (!marked) {
      if (r && !el.offsetParent) toast(`“${label}” isn't shown now, because another setting here makes it unnecessary.`);
      at.scrollIntoView({ block: "center" });
      el.querySelector?.("input:not([type=checkbox]), select, button")?.focus({ preventScroll: true });
      // Counted from when it can be seen, which takes a while on a slow computer.
      requestAnimationFrame(() => requestAnimationFrame(() => { if (marked) timer = setTimeout(stop, 2200); }));
    }
    marked = at;
  };
  const off = on("drawn", place);
  stopShowing = stop;
}

// Every word has to be there; a hit in the name counts more than one in the description.
function rank(x, words) {
  const label = x.label.toLowerCase(), all = `${label} ${x.words} ${x.where} ${x.about}`.toLowerCase();
  if (!words.every(w => all.includes(w))) return 0;
  return words.reduce((n, w) => n + (label === w ? 60 : label.startsWith(w) ? 40 : label.split(/[^a-z0-9]+/).some(p => p.startsWith(w)) ? 30 : label.includes(w) ? 20 : x.words.includes(w) ? 18 : x.where.toLowerCase().includes(w) ? 8 : 2), x.where === "Command" ? 0 : 1);
}
// The window to search all settings and commands.
export function openFind() {
  if (document.querySelector("dialog[open]") || !S.doc) return;
  let list, hits = [], at = 0;
  try { list = collect(); } catch (e) { return complain(e); }
  const input = h("input", { type: "search", placeholder: "Search settings, such as “resolution” or “fog”", role: "combobox", "aria-expanded": "true", "aria-controls": "find_list", "aria-label": "Search settings" });
  const box = h("div", { id: "find_list", role: "listbox", "aria-label": "Results" });
  const end = x => { d.querySelector(".actions button").click(); if (x) setTimeout(x.go, 0); };
  const mark = i => { at = Math.max(0, Math.min(hits.length - 1, i)); [...box.children].forEach((b, n) => b.setAttribute("aria-selected", n === at)); box.children[at]?.scrollIntoView({ block: "nearest" }); };
  const draw = () => {
    const words = input.value.trim().toLowerCase().split(/\s+/).filter(Boolean);
    hits = words.length ? list.map(x => [rank(x, words), x]).filter(x => x[0]).sort((a, b) => b[0] - a[0]).slice(0, 40).map(x => x[1]) : [];
    box.replaceChildren(...hits.map(x => h("div", { role: "option", class: "hit", onclick: () => end(x) }, h("b", {}, x.label), h("span", { class: "size" }, x.keys || x.where), x.about ? h("p", {}, x.about) : null)),
      ...(hits.length ? [] : [h("p", { class: "note" }, words.length ? "Nothing found. Try another word, or open the guide with F1." : `${list.length} settings and commands. Type a word to find one.`)]));
    mark(0);
  };
  input.oninput = draw;
  input.onkeydown = e => { const n = { ArrowDown: 1, ArrowUp: -1 }[e.key]; if (n) { mark(at + n); e.preventDefault(); } else if (e.key === "Enter" && hits[at]) { e.preventDefault(); end(hits[at]); } };
  dialog("Search settings", h("div", { class: "find" }, input, box), [["Close", undefined]], { wide: true });
  const d = box.closest("dialog");
  draw(); input.focus();
}
