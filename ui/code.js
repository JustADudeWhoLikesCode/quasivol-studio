// The Code page: formulas in Python, C++ or Lean, opened as files, edited and run.
// It stays hidden until somebody asks for it under File > Run custom programming.
import { S, $, h, api, edit, refresh, on, emit, tip, dialog, toast, complain, pick, baseName, dirName, duration, plain, fingerprint } from "./core.js";
import { Editor, startOf } from "./editor.js";
import { F, get, put, hasMesh } from "./channels.js";
import { home, pref } from "./prefs.js";
import { provide } from "./shortcuts.js";
import { retryDraft, stopDraft, isBaked, usesOwn } from "./viewport.js";
import { wraps } from "./page_fractal.js";
import { fromFile, filePath, suggest, forgetText, languageOf, TYPES } from "./formula.js";

export const LANGS = [["python", "Python"], ["cpp", "C++"], ["lean", "Lean 4"]];
const EXT = { python: "py", cpp: "cpp", lean: "lean" };
const nameOf = l => LANGS.find(x => x[0] === l)[1];

// An open file. saved: the text in the file, or null as long as there is none.
let files = [], active = null, started = 0, sought = "";
export const file = () => active;
export const changed = f => f.saved === null || f.ed.text !== f.saved;
export const inUse = f => !!f && fromFile() && !!f.path && f.path === filePath();

function add({ path = "", name = baseName(path), text = "", saved = null, bundled = false, trusted = true }) {
  const f = { path, name, saved, bundled, trusted, ran: null };
  f.ed = new Editor(text, languageOf(name), { input: () => typed(f), moved: () => f === active && drawPlace() });
  files.push(f);
  $("code_files").append(f.ed.el);
  return show(f);
}
function show(f) {
  if (active && active !== f) active.at = [active.ed.el.scrollTop, active.ed.el.scrollLeft];
  active = f;
  for (const x of files) x.ed.el.classList.toggle("hidden", x !== f);
  if (f?.at) [f.ed.el.scrollTop, f.ed.el.scrollLeft] = f.at;
  keep(); refresh();
  return f;
}
let pause = 0;
// After every change to the text.
function typed(f) {
  if (f.bundled && f.ed.text !== f.saved) {
    // The included formulas stay as they are; a change makes a copy of one's own.
    Object.assign(f, { bundled: false, path: "", saved: null, trusted: true, name: f.name.replace(/(\.\w+)$/, "_mine$1") });
    toast(`This is your own copy now: ${f.name}. The included formula stays as it is.`);
  }
  keep(); refresh();
  clearTimeout(pause);
  if (pref("codeAuto") && f.trusted && inUse(f)) pause = setTimeout(() => f === active && changed(f) && runIt(true), 1200);
}
// What is open, with text that isn't saved, is there again after the next start.
let keeping = 0;
function keep() {
  clearTimeout(keeping);
  keeping = setTimeout(() => api("kernel", { do: "keep", active: files.indexOf(active), files: files.map(f => ({ path: f.path, name: f.name, trusted: f.trusted, ...(changed(f) ? { text: f.ed.text } : {}) })) }).catch(() => {}), 600);
}

// ---------- opening ----------
export async function openCode(path) {
  path ||= await pick({ title: "Import a formula", types: TYPES, start: active?.path && !active.bundled ? dirName(active.path) : home() });
  if (!path) return null;
  const old = files.find(f => f.path === path);
  if (old) return show(old);
  const r = await api("kernel", { do: "read", path });
  return add({ path: r.path, text: r.text, saved: r.text, bundled: r.bundled, trusted: r.trusted });
}
// Files that were dropped on the editor.
async function dropped(list) {
  for (const d of list) {
    if (!languageOf(d.name)) { toast(`${d.name} isn't a Python, C++ or Lean file.`, "bad"); continue; }
    if (d.size > 2e6) { toast(`${d.name} is too large for a formula.`, "bad"); continue; }
    const text = await d.text();
    if (text.includes("\0")) { toast(`${d.name} isn't a text file.`, "bad"); continue; }
    add({ name: d.name, text, trusted: false });
  }
}
// The formulas that come with the app.
export const included = () => S.hello.kernels.map(k => ({ ...k, title: k.name.replace(/\.\w+$/, "").replace(/_/g, " ").replace(/^./, c => c.toUpperCase()) }));
// A new file, begun from one of the included formulas. Asks for the language unless it is given.
export async function newCode(language, like) {
  if (!language) {
    const l = h("select", { "aria-label": "Language" }, LANGS.map(([v, t]) => new Option(t, v, false, v === (active?.ed.language || (fromFile() ? get("engine") : "python"))))), from = h("select", { "aria-label": "Start from" }), name = h("input", { type: "text", value: "my_formula", spellcheck: false, "aria-label": "Name" });
    const about = h("p", { class: "note" }), fill = () => {
      const t = S.hello.tools[l.value]; from.replaceChildren(...included().filter(k => k.language === l.value).map(k => new Option(k.title, k.path, false, /^mandelbulb/i.test(k.name))), new Option("An empty file", ""));
      about.textContent = t ? "" : { python: "Python 3 with NumPy wasn't found on this computer, so it can't run yet. You find it at python.org.", cpp: "No C++ compiler was found on this computer, so it can't run yet.", lean: "Lean wasn't found on this computer, so it can't run yet. You find it at lean-lang.org." }[l.value];
    };
    l.onchange = fill; fill();
    const line = (t, c, tipText) => h("div", { class: "row", title: tipText }, h("label", {}, t), c);
    const yes = await dialog("New formula", [h("div", { class: "rows" }, line("Language", l, "Python is the easiest to begin with, C++ the fastest."), line("Start from", from, "A copy of an included formula, so that there is something to change."), line("Name", name, "The name of its file.")), about], [["Cancel", undefined], ["Create", true, "primary"]]);
    if (!yes) return null;
    language = l.value; like = from.value;
    active_name = name.value.trim().replace(/\.(py|cpp|cc|cxx|lean)$/i, "") || "my_formula";
  }
  const text = like ? (await api("kernel", { do: "read", path: like })).text : "";
  const f = add({ name: `${active_name || "my_formula"}.${EXT[language]}`, text });
  active_name = "";
  f.ed.box.focus({ preventScroll: true }); f.ed.select(0);
  return f;
}
let active_name = "";
// Closes a file, after asking about changes that aren't saved.
async function closeCode(f = active) {
  if (!f) return;
  if (changed(f) && !(f.saved === null && !f.ed.text.trim())) {
    show(f);
    const a = await dialog("Save this formula?", h("p", {}, `“${f.name}” has changes that aren't saved.`), [["Cancel", undefined], ["Don't save", "no"], ["Save", "yes", "primary"]]);
    if (!a || (a === "yes" && !(await saveCode(f)))) return;
  }
  const i = files.indexOf(f);
  if (i < 0) return;
  files.splice(i, 1); f.ed.el.remove();
  if (active === f) { active = null; show(files[Math.min(i, files.length - 1)] || null); } else { keep(); refresh(); }
}

// ---------- saving and running ----------
// place: undefined asks for one if there is none, "" lets the app choose.
async function write(f, path, trust) {
  const same = path === f.path, text = f.ed.text;
  let r = await api("kernel", { do: "save", path, name: f.name, text, trust, ...(same && f.saved !== null ? { before: f.saved } : {}) });
  if (r.changed) {
    const a = await dialog("The file has changed", h("p", {}, `Another program has changed “${f.name}” since it was opened here.`), [["Cancel", undefined], ["Use that version", "load"], ["Keep mine", "mine", "primary"]]);
    if (a === "load") { f.ed.load(r.text); Object.assign(f, { saved: r.text, trusted: r.trusted }); keep(); refresh(); }
    if (a !== "mine") return false;
    r = await api("kernel", { do: "save", path, text, trust });
  }
  Object.assign(f, { path: r.path, name: baseName(r.path), saved: text, bundled: false });
  f.ed.language = languageOf(f.name); f.ed.draw();
  forgetText(r.path); keep(); refresh();
  return true;
}
// Saves a file, and asks where if it is new or `as` is set. False if it wasn't saved.
export async function saveCode(f = active, as) {
  if (!f || (f.bundled && !as)) return !!f;
  let path = as ? "" : f.path;
  if (!path) {
    const ext = f.name.split(".").pop();
    path = await pick({ mode: "save", title: "Save the formula", types: [ext], name: f.bundled ? f.name.replace(/(\.\w+)$/, "_mine$1") : f.name, start: f.path && !f.bundled ? dirName(f.path) : S.path ? dirName(S.path) : home() });
    if (!path) return false;
    if (languageOf(path) !== f.ed.language) path += "." + ext;
  }
  const used = inUse(f), was = f.path;
  if (!(await write(f, path, f.trusted))) return false;
  if (used && was !== f.path) edit(null, () => put("kernel", f.path));
  return true;
}
let running = false;
// Tests the open formula and shows what the program or the compiler says. A file from elsewhere is asked about first.
async function runIt(quiet) {
  const f = active;
  if (!f || running) return;
  running = true;
  try {
    if (!f.trusted) {
      const yes = await dialog("Run this code?", h("p", {}, `“${f.name}” wasn't written here. It is a ${nameOf(f.ed.language)} program that can do anything you can do on this computer. Run it only if you have read it, or trust where it comes from.`), [["Don't run", false, "primary"], ["I trust it, run it", true]]);
      if (!yes) return;
    }
    if (!f.bundled) { f.trusted = true; if (!(await write(f, f.path, true))) return; }
    const text = f.ed.text, language = f.ed.language, path = f.bundled && language !== "cpp" && /^mandelbulb\./i.test(f.name) ? "" : f.path, rev = f.bundled ? undefined : fingerprint(text);
    if (get("engine") !== language || get("kernel") !== path || !wraps() || F().kernelRev?.[1] !== rev) edit(null, () => {
      const other = get("engine") !== language || get("kernel") !== path;
      if (get("engine") !== language) { put("engine", language); put("kernel_tool", ""); }
      put("kernel", path);
      if (hasMesh()) put("relief", "formula");  // on a mesh it becomes the relief
      if (rev) F().kernelRev = [baseName(path), rev]; else delete F().kernelRev;
      if (other) suggest(f.path, wanted(text));
    }, true);
    f.ran = text; f.ed.setMark(null); S.draft.said = ""; started = performance.now(); sought = "";
    if (!quiet || !isBaked()) retryDraft();
  } catch (e) { complain(e); } finally { running = false; refresh(); }
}
// "suggested: power=2, iterations=9" in the text of a formula: values it looks good with.
const wanted = t => Object.fromEntries([.../\bsuggested: ([^\n]*)/.exec(t)?.[1].matchAll(/(\w+) *= *(-?[\d.]+(?:e-?\d+)?|[a-z_]+)/g) || []].map(m => [m[1], isNaN(m[2]) ? m[2] : +m[2]]));

// ---------- showing the page ----------
export const codeShown = () => !!S.settings.layout?.codeTab;
let begun = false;
// When the page is opened. The first time, it brings back what was open before the app closed.
export async function enterCode() {
  if (!begun) {
    begun = true;
    const k = await api("kernel", { do: "kept" }).catch(() => ({}));
    for (const x of k.files || []) {
      if (!languageOf(x.name || "")) continue;
      const r = x.path ? await api("kernel", { do: "read", path: x.path }).catch(() => null) : null;
      if (r) { const f = add({ path: r.path, text: x.text ?? r.text, saved: r.text, bundled: r.bundled, trusted: x.text === undefined ? r.trusted : !!x.trusted }); if (f.bundled) f.ed.load(r.text); }
      else if (typeof x.text === "string") add({ name: x.name, text: x.text, trusted: !!x.trusted });
    }
    if (files[k.active]) show(files[k.active]);
  }
  await showUsed();
}
// The formula of the open project, if it has one of its own.
export async function showUsed() {
  if (S.page !== "code" || !fromFile()) return;
  const path = filePath();
  if (path && active?.path !== path) await openCode(path).catch(complain);
}
on("loaded", () => { for (const f of files) f.ran = null; if (begun) showUsed(); });
// The person came back from another program, which may have changed a file.
async function lookAgain() {
  const f = active;
  if (S.page !== "code" || !f?.path || f.bundled || changed(f)) return;
  const r = await api("kernel", { do: "read", path: f.path }).catch(() => null);
  if (r && f === active && !changed(f) && r.text !== f.saved) { f.ed.load(r.text); Object.assign(f, { saved: r.text, trusted: r.trusted }); forgetText(f.path); keep(); toast(`${f.name} was changed by another program and is read again.`); refresh(); }
}

// ---------- what is going on, below the text ----------
function state() {
  const f = active, d = S.draft;
  if (!f) return ["", ""];
  if (!inUse(f)) return ["", f.bundled ? "One of the included formulas. Run it, or change it: that makes a copy of your own." : "Run it to see it as a fractal."];
  if (!wraps()) return ["", "The mesh has a built-in relief. Run this one to lay it on the mesh instead."];
  if (d.busy || d.wanted) { const s = (performance.now() - started) / 1000; return ["busy", started && s > 1 ? `Running… ${Math.round(s)} s` : "Running…"]; }
  if (d.ask) return ["bad", "It hasn't been allowed to run."];
  if (d.error && !isBaked()) return ["bad", d.error.split("\n\n")[0]];
  if (f.ran !== null ? f.ed.text !== f.ran : changed(f)) return ["changed", "Changed. Run it to see what that does."];
  if (usesOwn()) return ["", "The scene shows volumes from a folder, not this. The Bake page has the way back."];
  if (isBaked()) return ["good", "Shown as it was baked."];
  return d.path ? ["good", `It runs. The draft took ${duration(d.took / 1000)}.`] : ["", ""];
}
function drawPlace() { $("code_place").textContent = active ? `Line ${active.ed.line}, column ${active.ed.column}` : ""; }
let drawn = "";
// Shows or hides the page and draws the names of the open files.
function drawCode() {
  const page = S.page === "code";
  $("codebox").classList.toggle("hidden", !page); $("code_split").classList.toggle("hidden", !page);
  $("tabs").querySelector("[data-page=code]").classList.toggle("hidden", !codeShown());
  if (!page) return;
  $("codebox").style.setProperty("--code-size", pref("codeSize") + "px");
  const list = files.map(f => [f.name, f.path, f === active, changed(f), inUse(f)]), key = JSON.stringify(list);
  if (key !== drawn) {
    drawn = key;
    $("code_tabs").replaceChildren(...files.map((f, i) => {
      const t = h("button", { type: "button", role: "tab", "aria-selected": f === active ? "true" : "false", class: list[i][4] ? "used" : "", title: `${f.path || "Not saved as a file yet."}${list[i][3] ? "\nIt has changes that aren't saved." : ""}${list[i][4] ? "\nThe fractal uses this formula." : ""}`, onclick: () => { show(f); f.ed.box.focus({ preventScroll: true }); } }, h("span", { class: "what" }, f.name), list[i][3] ? h("span", { class: "dot", "aria-label": "not saved" }, "●") : null);
      t.onauxclick = e => { if (e.button === 1) closeCode(f); };
      return h("span", { class: "filetab" + (f === active ? " on" : "") }, t, h("button", { type: "button", class: "x", "aria-label": `Close ${f.name}`, title: "Close this file. The file itself stays.", onclick: () => closeCode(f).catch(complain) }, "✕"));
    }));
  }
  $("code_start").classList.toggle("hidden", files.length > 0); $("code_foot").classList.toggle("hidden", !files.length);
  for (const id of ["cb_run", "cb_save", "cb_find"]) $(id).disabled = !active;
  if (active) $("cb_save").disabled = active.bundled || !changed(active);
  const [how, say] = state(), line = how === "bad" ? +(/ in line (\d+)/.exec(say)?.[1] || 0) : 0;
  $("code_say").dataset.how = how; $("code_text").textContent = plain(say);
  $("cb_stop").classList.toggle("hidden", how !== "busy"); $("cb_line").classList.toggle("hidden", !line); $("cb_line").textContent = `Go to line ${line}`;
  // Marks the mistake once, so that the mark can move along while the text changes.
  if (line && sought !== say) { sought = say; active.ed.setMark(line); if (document.activeElement !== active.ed.box) active.ed.go(line); } else if (!line && how !== "changed") { sought = ""; active?.ed.setMark(null); }
  const more = how === "bad" ? S.draft.error.split("\n\n").slice(1).join("\n\n").trim() : how === "good" || how === "changed" ? (S.draft.said || "").trim() : "";
  $("code_out").classList.toggle("hidden", !more); if ($("code_said").textContent !== more) $("code_said").textContent = more;
  $("code_out").querySelector("summary").textContent = how === "bad" ? "All that the compiler said" : "What it printed";
  drawPlace();
}
on("change", drawCode); on("live", () => S.page === "code" && drawCode());
on("prefs", k => k === "codeSize" && drawCode());

// ---------- find and replace ----------
function matches() {
  const f = active, q = $("cf_find").value;
  if (!f || !q) return [];
  const sense = $("cf_case").getAttribute("aria-pressed") === "true", t = sense ? f.ed.text : f.ed.text.toLowerCase(), w = sense ? q : q.toLowerCase(), out = [];
  if (t.length !== f.ed.text.length) return [];
  for (let i = t.indexOf(w); i >= 0 && out.length < 1e5; i = t.indexOf(w, i + w.length)) out.push(i);
  return out;
}
// Goes to the next match (by 1) or the one before (-1), around the end.
function find(by, stay) {
  const m = matches(), e = active?.ed, q = $("cf_find").value;
  if (!e) return;
  if (!m.length) { $("cf_count").textContent = q ? "Nothing found" : ""; return; }
  let i = by > 0 ? m.findIndex(x => stay ? x >= e.from : x > e.from || (x === e.from && e.to !== x + q.length)) : m.findLastIndex(x => x < e.from);
  if (i < 0) i = by > 0 ? 0 : m.length - 1;
  e.select(m[i], m[i] + q.length);
  $("cf_count").textContent = `${i + 1} of ${m.length}`;
}
// Replaces the match that is selected, or all of them.
function replace(all) {
  const e = active?.ed, q = $("cf_find").value, w = $("cf_with").value, m = matches(), back = document.activeElement;
  if (!e || !m.length) return find(1);
  if (all) {
    let t = "", at = 0;
    for (const i of m) { t += e.text.slice(at, i) + w; at = i + q.length; }
    e.put(0, e.text.length, t + e.text.slice(at), 0); $("cf_count").textContent = `${m.length} replaced`;
  } else if (m.includes(e.from) && e.to === e.from + q.length) { const a = e.from; e.put(a, e.to, w); find(1, true); } else find(1, true);
  back?.focus();
}
function openFind(both) {
  if (!active) return;
  const e = active.ed, sel = e.text.slice(e.from, e.to);
  $("code_find").classList.remove("hidden"); $("cf_more").classList.toggle("hidden", !both);
  if (sel && !sel.includes("\n")) $("cf_find").value = sel;
  $("cf_find").focus(); $("cf_find").select(); find(1, true);
}
function closeFind() { $("code_find").classList.add("hidden"); active?.ed.box.focus({ preventScroll: true }); }
async function goTo() {
  if (!active) return;
  const b = h("input", { type: "number", min: 1, max: active.ed.lines, value: active.ed.line, "aria-label": "Line" });
  b.onkeydown = e => { if (e.key === "Enter") b.closest("dialog").querySelector(".primary").click(); };
  const n = await dialog("Go to a line", h("div", { class: "row" }, h("label", {}, `1 to ${active.ed.lines}`), b), [["Cancel", undefined], ["Go", () => +b.value, "primary"]]);
  if (n) active.ed.go(n);
}

export function insertName(t) { if (active) active.ed.insert(t); }
// Connects the page's commands, buttons and dropped files.
export function initCode() {
  const ed = fn => () => active && fn(active.ed);
  provide("code", {
    run: () => runIt(), stop: stopDraft, new: () => newCode(), open: () => openCode(), save: () => saveCode(), saveAs: () => saveCode(active, true),
    find: () => openFind(false), replace: () => openFind(true), next: () => $("code_find").classList.contains("hidden") ? openFind() : find(1), previous: () => find(-1), line: goTo,
    comment: ed(e => e.comment()), indent: ed(e => e.indent(false)), outdent: ed(e => e.indent(true)), up: ed(e => e.move(-1)), down: ed(e => e.move(1)), duplicate: ed(e => e.duplicate()),
  });
  const act = (id, fn) => { $(id).onclick = () => Promise.resolve(fn()).catch(complain); };
  act("cb_run", () => runIt()); act("cb_stop", stopDraft); act("cb_new", () => newCode()); act("cb_open", () => openCode()); act("cb_save", () => saveCode()); act("cb_find", () => $("code_find").classList.contains("hidden") ? openFind(true) : closeFind());
  act("cs_new", () => newCode()); act("cs_open", () => openCode());
  act("cb_line", () => { const n = active?.ed.mark || +/\d+/.exec($("cb_line").textContent)[0]; active?.ed.go(n); });
  act("cf_next", () => find(1)); act("cf_prev", () => find(-1)); act("cf_one", () => replace(false)); act("cf_all", () => replace(true)); act("cf_close", closeFind);
  act("cf_case", () => { const b = $("cf_case"); b.setAttribute("aria-pressed", b.getAttribute("aria-pressed") !== "true"); find(1, true); });
  $("cf_find").oninput = () => find(1, true);
  $("cf_find").onkeydown = e => { if (e.key === "Enter") { find(e.shiftKey ? -1 : 1); e.preventDefault(); } };
  $("cf_with").onkeydown = e => { if (e.key === "Enter") { replace(false); e.preventDefault(); } };
  $("code_find").addEventListener("keydown", e => { if (e.key === "Escape") { closeFind(); e.preventDefault(); e.stopPropagation(); } });
  $("cs_list").replaceChildren(...included().map(k => h("button", { type: "button", title: "Opens this included formula. It stays as it is: a change makes a copy of your own.", onclick: () => openCode(k.path).catch(complain) }, `${k.title} · ${nameOf(k.language)}`)));
  const box = $("codebox");
  box.addEventListener("dragover", e => { if ([...e.dataTransfer.types].includes("Files")) { e.preventDefault(); e.dataTransfer.dropEffect = "copy"; box.classList.add("drop"); } });
  box.addEventListener("dragleave", e => { if (!box.contains(e.relatedTarget)) box.classList.remove("drop"); });
  box.addEventListener("drop", e => { box.classList.remove("drop"); if (e.dataTransfer.files.length) { e.preventDefault(); dropped([...e.dataTransfer.files]).catch(complain); } });
  addEventListener("focus", lookAgain);
  setInterval(() => { if (S.page === "code" && S.draft.busy) drawCode(); }, 500);
  tip($("code_place"), "Where the cursor is.");
}
// "Edit the formula" on other pages.
export async function editUsed() {
  emit("page", "code");
  await enterCode();
  const n = +(/ in line (\d+)/.exec(S.draft.error || "")?.[1] || 0);
  if (active && n) active.ed.go(n); else active?.ed.box.focus({ preventScroll: true });
}
export { startOf };
