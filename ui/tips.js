// Descriptions that appear while the pointer rests on a setting, box or button,
// or when the Tab key reaches it. The texts are in hints.js.
import { $, h, on, tip } from "./core.js";
import { pref } from "./prefs.js";
import { PARTS, CHOICES, COMMAND_HINTS } from "./hints.js";
import { hintFor } from "./shortcuts.js";

let box, now = null, shown = false, timer = 0, warm = 0, done = null;
const HOST = "[data-tip], [title]";

// A text such as "view:camera" stands for a command: its description, with the keys that are set right now.
function content(el) {
  const t = el.dataset.tip || "", [, area, id] = /^(app|timeline|graph|view|nodes|code):([\w.]+)$/.exec(t) || [];
  return { name: el.dataset.name || "", text: COMMAND_HINTS[t] || t, more: el.dataset.more || "", keys: id ? hintFor(area, id) : "" };
}
function show(el) {
  if (!el.isConnected || !el.dataset.tip) return hide();
  const { name, text, keys, more } = content(el);
  box.replaceChildren(...[name ? h("b", {}, name) : null, h("span", {}, text), more ? h("i", {}, more) : null, keys ? h("kbd", {}, keys) : null].filter(Boolean));
  if (box.showPopover) { if (box.matches(":popover-open")) box.hidePopover(); box.showPopover(); } else box.style.display = "block";
  shown = true;
  place(el);
}
// Puts the description where it doesn't cover what it explains.
function place(el) {
  const r = el.getBoundingClientRect(), side = el.closest("#side")?.getBoundingClientRect(), w = box.offsetWidth, t = box.offsetHeight, W = innerWidth, H = innerHeight;
  let x = r.left, y = r.bottom + 6;
  // Beside the side panel, so that it doesn't cover the next setting.
  if (side && side.left > w + 20) { x = side.left - w - 10; y = r.top; }
  else if (el.closest(".menu, #menu, #addmenu") && r.right + w + 14 < W) { x = r.right + 8; y = r.top; }
  else if (y + t > H - 6) y = r.top - t - 6;
  box.style.left = Math.max(6, Math.min(x, W - w - 6)) + "px"; box.style.top = Math.max(6, Math.min(y, H - t - 6)) + "px";
}
function hide() {
  clearTimeout(timer);
  if (shown) { warm = performance.now(); if (box.hidePopover) box.matches(":popover-open") && box.hidePopover(); else box.style.display = "none"; }
  shown = false; now = null;
}
// The mouse rests on something: its description comes after a moment.
function rest(el) {
  if (el === now) return;
  hide();
  const wait = +pref("tips");
  if (!el || !wait || el === done) return;
  done = null; now = el;
  // Once one was shown, the next one comes at once.
  timer = setTimeout(() => now === el && show(el), performance.now() - warm < 500 ? 60 : wait);
}
const hostOf = t => {
  const el = t?.closest?.(HOST);
  // Never the system's own box as well.
  if (el?.hasAttribute("title")) { tip(el, el.getAttribute("title")); el.removeAttribute("title"); }
  return el?.dataset.tip ? el : null;
};

// Prepares the box for descriptions and watches mouse and keyboard focus.
export function initTips() {
  box = h("div", { id: "tipbox", role: "tooltip", popover: "manual" });
  document.body.append(box);
  for (const [id, t] of Object.entries(PARTS)) tip($(id).closest("label") || $(id), t);
  for (const [k, t] of Object.entries(CHOICES)) { const [id, v] = k.split("/"), b = $(id).querySelector(`[data-v="${v}"], [data-page="${v}"]`); tip(b, t, b.dataset.page ? b.getAttribute("aria-label") : ""); }
  let byKey = false, lastX = -1, lastY = -1;
  addEventListener("pointerover", e => {
    if (e.pointerType === "touch" || e.buttons) return;
    // The page moved below a resting pointer: nobody asked for a description.
    if (e.screenX === lastX && e.screenY === lastY) return;
    lastX = e.screenX; lastY = e.screenY;
    const el = hostOf(e.target);
    if (done && el !== done) done = null;
    rest(el);
  });
  document.documentElement.addEventListener("pointerleave", hide);
  // A click means the person knows what it does.
  addEventListener("pointerdown", e => { byKey = false; const el = hostOf(e.target); hide(); done = el; }, true);
  addEventListener("keydown", e => { byKey = e.key === "Tab"; if (!["Shift", "Control", "Alt", "Meta"].includes(e.key)) hide(); }, true);
  addEventListener("focusin", e => { if (byKey) rest(hostOf(e.target)); });
  addEventListener("scroll", hide, true); addEventListener("wheel", hide, { capture: true, passive: true }); addEventListener("blur", hide); addEventListener("resize", hide);
  // The page changed below the pointer: an old text must not stay.
  on("change", () => { if (now && (!now.isConnected || !now.offsetParent)) hide(); else if (shown) { const { text } = content(now); if (box.querySelector("span").textContent !== text) show(now); } });
}
