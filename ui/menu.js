// Menus: those of the top bar, and the ones that a right click opens.
import { h, complain } from "./core.js";

export function closeMenus() { document.querySelectorAll(".menu").forEach(m => { document.getElementById(m.dataset.of)?.setAttribute("aria-expanded", "false"); m.remove(); }); }
// items: { label, do, on, off, keys, hint }, { title } for a heading, "-" for a line. on: a tick, or a dot with `one`.
export function openMenu(items, { x, y, of = "", back }) {
  closeMenus();
  const m = h("div", { class: "popup menu", role: "menu" }, items.filter(Boolean).map(i => i === "-" ? h("hr") : i.title ? h("b", {}, i.title) : h("button", { type: "button", role: i.on === undefined ? "menuitem" : i.one ? "menuitemradio" : "menuitemcheckbox", "aria-checked": i.on === undefined ? null : String(i.on), disabled: i.off, title: i.hint || "", onclick: () => { closeMenus(); Promise.resolve().then(i.do).catch(complain); } }, h("span", {}, i.on === undefined ? null : h("i", { class: "tick", "aria-hidden": "true" }), i.label), i.keys ? h("kbd", {}, i.keys) : null)));
  m.dataset.of = of;
  document.body.append(m);
  m.style.left = Math.max(4, Math.min(x, innerWidth - m.offsetWidth - 8)) + "px";
  m.style.top = Math.max(4, of ? y : Math.min(y, innerHeight - m.offsetHeight - 8)) + "px"; m.style.maxHeight = innerHeight - (of ? y : 0) - 12 + "px";
  m.querySelector("button:not(:disabled)")?.focus();
  m.onkeydown = e => { const l = [...m.querySelectorAll("button:not(:disabled)")], k = l.indexOf(document.activeElement); if (e.key === "ArrowDown") l[(k + 1) % l.length].focus(); else if (e.key === "ArrowUp") l[(k - 1 + l.length) % l.length].focus(); else if (e.key === "Escape") { closeMenus(); back?.focus(); } else return; e.preventDefault(); e.stopPropagation(); };
  return m;
}
