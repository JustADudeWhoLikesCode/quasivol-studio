// The guide inside the app: shows the files of docs/, so it is there without a network.
import { h, complain } from "./core.js";

const slug = t => t.toLowerCase().replace(/[^\p{L}\p{N}\s_-]/gu, "").trim().replace(/\s/g, "-");
const PAGES = [["GUIDE.md", "Guide"], ["SHORTCUTS.md", "Shortcuts"], ["KERNELS.md", "Your own formulas"], ["FILE_FORMAT.md", "The .quasi file"], ["THIRD_PARTY.md", "Work by others"], ["LICENSE", "License"]];

// The part of Markdown that the documents use. It makes elements, never HTML text.
function inline(text, go) {
  const out = [], rule = /`([^`]+)`|\*\*(.+?)\*\*|\*([^*\s](?:[^*]*[^*\s])?)\*|!?\[([^\]]*)\]\(([^)]+)\)|<br>/g;
  let at = 0;
  for (const m of text.matchAll(rule)) {
    if (m.index > at) out.push(text.slice(at, m.index));
    at = m.index + m[0].length;
    if (m[1] !== undefined) out.push(h("code", {}, m[1]));
    else if (m[2] !== undefined) out.push(h("b", {}, inline(m[2], go)));
    else if (m[3] !== undefined) out.push(h("i", {}, inline(m[3], go)));
    else if (m[0] === "<br>") out.push(h("br"));
    else if (!m[0].startsWith("!")) {
      const to = m[5], file = to.split("#")[0].split("/").pop();
      if (/^https?:/.test(to)) out.push(h("a", { href: to, target: "_blank", rel: "noreferrer" }, m[4]));
      else if (!file || PAGES.some(p => p[0] === file)) out.push(h("a", { href: "#", onclick: e => { e.preventDefault(); go(file, to.split("#")[1]); } }, inline(m[4], go)));
      else out.push(...inline(m[4], go));
    }
  }
  if (at < text.length) out.push(text.slice(at));
  return out;
}
// Makes a page from the guide's Markdown: headings, lists, tables, code, pictures and links.
function markdown(text, go) {
  const lines = text.replaceAll("\r", "").split("\n"), out = [];
  const cells = l => l.trim().replace(/^\||\|$/g, "").split(/(?<!\\)\|/).map(c => c.trim().replaceAll("\\|", "|"));
  for (let i = 0; i < lines.length;) {
    const l = lines[i], head = /^(#{1,4}) (.*)/.exec(l);
    if (!l.trim()) { i++; continue; }
    if (head) { out.push(h("h" + (head[1].length + 1), { id: "g-" + slug(head[2]) }, inline(head[2], go))); i++; continue; }
    if (l.startsWith("```")) {
      const code = [];
      for (i++; i < lines.length && !lines[i].startsWith("```"); i++) code.push(lines[i]);
      i++; out.push(h("pre", {}, code.join("\n"))); continue;
    }
    if (l.startsWith("|")) {
      const rows = [];
      for (; i < lines.length && lines[i].startsWith("|"); i++) rows.push(cells(lines[i]));
      const t = h("table", {}, h("tbody", {}, rows.slice(2).map(r => h("tr", {}, r.map(c => h("td", {}, inline(c, go)))))));
      if (rows[0].some(Boolean)) t.prepend(h("thead", {}, h("tr", {}, rows[0].map(c => h("th", {}, inline(c, go))))));
      out.push(t); continue;
    }
    const list = /^(\*|-|\d+\.) /.exec(l), quote = l.startsWith(">");
    if (list) {
      const items = [];
      for (; i < lines.length && lines[i].trim(); i++) {
        const m = /^(?:\*|-|\d+\.) (.*)/.exec(lines[i]);
        if (m) items.push(m[1]); else items[items.length - 1] += " " + lines[i].trim();
      }
      out.push(h(/\d/.test(list[1]) ? "ol" : "ul", {}, items.map(x => h("li", {}, inline(x, go))))); continue;
    }
    const part = [];
    for (; i < lines.length && lines[i].trim() && !/^(#|\||```|\* |\d+\. )/.test(lines[i]) && lines[i].startsWith(">") === quote; i++) part.push(lines[i].replace(/^> ?/, ""));
    if (!part.length) part.push(lines[i++]);
    out.push(h(quote ? "blockquote" : "p", {}, inline(part.join(" "), go)));
  }
  return out;
}

// Opens the guide in a window, at a page and a heading.
export async function openGuide(page = "GUIDE.md", place = "") {
  if (document.querySelector("dialog.guide")) return;
  const body = h("div", { class: "content", tabIndex: 0 }), nav = h("nav", { "aria-label": "Contents" });
  const go = async (file, to) => {
    try {
      if (file && file !== page || !body.children.length) {
        page = file || page;
        const r = await fetch("/docs/" + page);
        if (!r.ok) throw new Error("The documents are missing next to the program.");
        const text = await r.text();
        body.replaceChildren(...(page === "LICENSE" ? [h("pre", {}, text)] : markdown(text, go)));
        nav.replaceChildren(...PAGES.flatMap(([f, name]) => [h("button", { type: "button", class: f === page ? "on" : "", onclick: () => go(f) }, name),
          ...(f === page ? [...body.querySelectorAll("h3")].map(x => h("button", { type: "button", class: "sub", onclick: () => x.scrollIntoView({ block: "start" }) }, x.textContent)) : [])]));
        body.scrollTop = 0;
      }
      if (to) body.querySelector("#g-" + CSS.escape(to))?.scrollIntoView({ block: "start" });
      body.focus();
    } catch (e) { complain(e); }
  };
  const d = h("dialog", { class: "guide", "aria-label": "Guide" }, h("header", {}, h("h2", {}, "Guide"), h("button", { type: "button", "aria-label": "Close", title: "Close the guide", onclick: () => d.close() }, "✕")), nav, body);
  d.addEventListener("close", () => d.remove());
  document.body.append(d);
  d.showModal();
  await go("", place);
}
