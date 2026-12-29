// Every keyboard shortcut, in one table. The menus, the list under Help, the
// settings panel and the key handling all read it, so they can't disagree.
import { S, h, toast } from "./core.js";
import { pref } from "./prefs.js";
import { COMMAND_HINTS } from "./hints.js";

const MAC = /Mac|iPhone|iPad/.test(navigator.platform);
export const AREAS = [["app", "Everywhere"], ["timeline", "Timeline"], ["graph", "Graph editor"], ["view", "Scene view"], ["paint", "Weight painting"], ["nodes", "Material nodes"], ["code", "Code"]];
// area, id, label, keys. "Mod" is Command on a Mac and Ctrl elsewhere.
const TABLE = [
  ["app", "file.new", "New project", "Alt+N", "Mod+N"],
  ["app", "file.open", "Open…", "Mod+O"],
  ["app", "file.save", "Save", "Mod+S"],
  ["app", "file.saveAs", "Save as…", "Shift+Mod+S"],
  ["app", "file.unpack", "Unpack the volumes…", "Alt+U"],
  ["app", "file.mesh", "Fractalize a mesh…", "Alt+I"],
  ["app", "file.useVolumes", "Use a folder of volumes…", "Shift+Alt+V"],
  ["app", "file.volume", "Add a volume file…", "Alt+V"],
  ["app", "file.cube", "Read a cube from Blender or Maya…", "Alt+C"],
  ["app", "file.code", "Run custom programming", "Shift+Alt+C"],
  ["app", "file.blender", "Open in Blender…", "Alt+B"],
  ["app", "file.maya", "Script for Maya…", "Alt+M"],
  ["app", "edit.undo", "Undo", "Mod+Z"],
  ["app", "edit.redo", "Redo", "Shift+Mod+Z", "Mod+Y"],
  ["app", "edit.settings", "Settings…", "Mod+,"],
  ["app", "page.fractal", "Fractal page", "Alt+1", "Mod+1"],
  ["app", "page.bake", "Bake page", "Alt+2", "Mod+2"],
  ["app", "page.scene", "Scene page", "Alt+3", "Mod+3"],
  ["app", "page.shading", "Shading page", "Alt+4", "Mod+4"],
  ["app", "page.render", "Render page", "Alt+5", "Mod+5"],
  ["app", "page.code", "Code page", "Alt+6", "Mod+6"],
  ["app", "view.preview", "Switch between sketch and volume", "P"],
  ["app", "view.side", "Show or hide the side panel", "Mod+\\"],
  ["app", "view.config", "Scene Config", "Alt+S"],
  ["app", "view.timeline", "Timeline", "Alt+T", "Shift+F12"],
  ["app", "view.graph", "Graph editor", "Alt+G", "Shift+F6"],
  ["app", "view.nodes", "Material nodes", "Alt+W", "Shift+F3"],
  ["app", "view.dock", "Show or hide the bottom editor", "Shift+Mod+\\"],
  ["app", "view.advanced", "Show or hide every advanced setting", "Alt+A"],
  ["app", "view.paint", "Weight painting", "Shift+Alt+W"],
  ["app", "view.edits", "Edit overlay", "Shift+Alt+E"],
  ["app", "view.viewopts", "Show or hide the live view settings", "Shift+Alt+L"],
  ["app", "view.full", "Full screen", "F11"],
  ["app", "view.reset", "Reset the panel sizes", "Alt+0"],
  ["app", "time.play", "Play or pause", "Space"],
  ["app", "time.previous", "One frame back", "Left"],
  ["app", "time.next", "One frame on", "Right"],
  ["app", "time.first", "First frame", "Shift+Left"],
  ["app", "time.last", "Last frame", "Shift+Right"],
  ["app", "time.keyNext", "Next keyframe", "Up"],
  ["app", "time.keyPrevious", "Previous keyframe", "Down"],
  ["app", "run.bake", "Bake the fractal", "Mod+B"],
  ["app", "run.bakeHeadless", "Bake headlessly"],
  ["app", "run.estimateBake", "Estimate the bake", "Alt+E"],
  ["app", "run.mesh", "Export as a mesh…", "Shift+Alt+M"],
  ["app", "run.render", "Render", "Mod+Enter"],
  ["app", "run.bakeRender", "Bake, then render", "Shift+Mod+Enter"],
  ["app", "run.renderHeadless", "Render headlessly"],
  ["app", "run.estimateRender", "Estimate the render", "Alt+R"],
  ["app", "run.stop", "Stop the running job", "Shift+Esc"],
  ["app", "help.find", "Search settings…", "Mod+F", "F3"],
  ["app", "help.guide", "Guide", "F1"],
  ["app", "help.keys", "Keyboard shortcuts", "?", "Shift+F1"],
  ["app", "help.blender", "Get the Blender add-on…"],
  ["app", "help.maya", "Get the Maya tools…"],

  ["timeline", "view.all", "Show everything", "Home"],
  ["timeline", "view.selected", "Show the selected keyframes", "."],
  ["timeline", "view.in", "Zoom in", "="],
  ["timeline", "view.out", "Zoom out", "-"],
  ["timeline", "select.all", "Select all", "A"],
  ["timeline", "select.none", "Select nothing", "Alt+A"],
  ["timeline", "select.column", "Select everything on the same frames", "K"],
  ["timeline", "select.before", "Select before the current frame", "["],
  ["timeline", "select.after", "Select after the current frame", "]"],
  ["timeline", "key.insert", "Add a keyframe", "I"],
  ["timeline", "key.copy", "Copy to the current frame", "Shift+D"],
  ["timeline", "key.delete", "Delete", "X", "Delete", "Backspace"],
  ["timeline", "key.earlier", "One frame earlier", "Alt+Left"],
  ["timeline", "key.later", "One frame later", "Alt+Right"],
  ["timeline", "range.start", "Start the range here", "Mod+Home"],
  ["timeline", "range.end", "End the range here", "Mod+End"],
  ["timeline", "range.fit", "Fit the range to the keyframes", "Alt+F"],

  ["graph", "view.all", "Show everything", "Home"],
  ["graph", "view.selected", "Show the selected keyframes", "."],
  ["graph", "view.frame", "Go to the current frame", "0"],
  ["graph", "view.in", "Zoom in", "="],
  ["graph", "view.out", "Zoom out", "-"],
  ["graph", "view.normalize", "Normalize the curves", "Alt+L"],
  ["graph", "view.handles", "Show all handles", "Shift+Alt+H"],
  ["graph", "view.channels", "Show or hide the channel list", "Shift+Tab"],
  ["graph", "view.panel", "Show or hide the keyframe settings", "N"],
  ["graph", "select.all", "Select all", "A"],
  ["graph", "select.none", "Select nothing", "Alt+A"],
  ["graph", "select.invert", "Invert the selection", "Mod+I"],
  ["graph", "select.box", "Box select", "B"],
  ["graph", "select.circle", "Circle select", "C"],
  ["graph", "select.column", "Select everything on the same frames", "K"],
  ["graph", "select.linked", "Select the whole curve", "L"],
  ["graph", "select.before", "Select before the current frame", "["],
  ["graph", "select.after", "Select after the current frame", "]"],
  ["graph", "select.more", "Select more", "Mod+="],
  ["graph", "select.less", "Select less", "Mod+-"],
  ["graph", "channel.hide", "Hide the selected curves", "H"],
  ["graph", "channel.solo", "Hide the other curves", "Shift+H"],
  ["graph", "channel.show", "Show all curves", "Alt+H"],
  ["graph", "channel.lock", "Lock or unlock the curve", "Shift+L"],
  ["graph", "channel.extend", "Extrapolation…", "Shift+E"],
  ["graph", "channel.bake", "Turn a formula into keyframes", "Alt+K"],
  ["graph", "key.insert", "Insert keyframes", "I"],
  ["graph", "key.delete", "Delete", "X", "Delete", "Backspace"],
  ["graph", "key.move", "Move", "G"],
  ["graph", "key.scale", "Scale", "S"],
  ["graph", "key.rotate", "Rotate", "R"],
  ["graph", "key.duplicate", "Duplicate", "Shift+D"],
  ["graph", "key.copy", "Copy", "Mod+C"],
  ["graph", "key.paste", "Paste at the current frame", "Mod+V"],
  ["graph", "key.mode", "Interpolation…", "T"],
  ["graph", "key.ease", "Easing…", "Mod+E"],
  ["graph", "key.handles", "Handle type…", "V"],
  ["graph", "key.snap", "Snap…", "Shift+S"],
  ["graph", "key.mirror", "Mirror…", "Shift+M"],
  ["graph", "key.smooth", "Smooth", "Alt+O"],
  ["graph", "key.clean", "Remove keyframes that change nothing", "Alt+X"],
  ["graph", "key.simplify", "Simplify…", "Alt+D"],
  ["graph", "key.sample", "Keyframe on every frame", "Shift+Alt+O"],
  ["graph", "key.jump", "Move the current frame to the selection", "Mod+G"],
  ["graph", "tool.pivot", "Pivot…", ","],
  ["graph", "tool.proportional", "Proportional editing", "O"],
  ["graph", "tool.snap", "Keep keyframes on whole frames", "Shift+Alt+S"],

  ["view", "move", "Move", "G"],
  ["view", "rotate", "Rotate", "R"],
  ["view", "scale", "Scale", "S"],
  ["view", "key", "Keyframe at this frame", "I"],
  ["view", "duplicate", "Duplicate", "Shift+D"],
  ["view", "delete", "Delete", "X", "Delete", "Backspace"],
  ["view", "hide", "Show or hide", "H"],
  ["view", "focus", "Look at the selected object", "F", "."],
  ["view", "all", "Show everything", "Home"],
  ["view", "camera", "Through the camera", "0"],
  ["view", "front", "From the front", "1"],
  ["view", "side", "From the side", "3"],
  ["view", "top", "From the top", "7"],
  ["view", "cameraHere", "Put the camera where you look from", "Alt+Mod+0"],
  ["view", "outlines", "Show or hide the outlines", "Shift+O"],
  ["view", "nextObject", "Select the next object", "]"],
  ["view", "previousObject", "Select the previous object", "["],

  ["paint", "tool.draw", "Draw", "D"],
  ["paint", "tool.blur", "Blur", "B"],
  ["paint", "tool.average", "Average", "V"],
  ["paint", "tool.smear", "Smear", "M"],
  ["paint", "tool.gradient", "Gradient", "G"],
  ["paint", "tool.sample", "Sample a weight", "Shift+X"],
  ["paint", "size", "Brush size, with the mouse", "F"],
  ["paint", "strength", "Strength, with the mouse", "Shift+F"],
  ["paint", "weight", "Weight, with the mouse", "Mod+F"],
  ["paint", "smaller", "Smaller brush", "["],
  ["paint", "larger", "Larger brush", "]"],
  ["paint", "fill", "Fill with the weight", "Mod+X"],
  ["paint", "clear", "Clear all weights", "Alt+X"],
  ["paint", "invert", "Invert all weights", "Mod+I"],
  ["paint", "smooth", "Smooth all weights", "Alt+O"],
  ["paint", "done", "Finish painting", "Esc"],

  ["nodes", "add", "Add a node", "Shift+A"],
  ["nodes", "delete", "Delete", "X", "Delete", "Backspace"],
  ["nodes", "duplicate", "Duplicate", "Shift+D"],
  ["nodes", "copy", "Copy", "Mod+C"],
  ["nodes", "paste", "Paste", "Mod+V"],
  ["nodes", "all", "Select all or nothing", "A"],
  ["nodes", "mute", "Turn a node off or on", "M"],
  ["nodes", "fit", "Show everything", "Home"],

  ["code", "run", "Run the formula", "Mod+Enter", "F5"],
  ["code", "stop", "Stop it", "Shift+F5"],
  ["code", "new", "New formula…", "Alt+Mod+N"],
  ["code", "open", "Import a file…", "Shift+Mod+O"],
  ["code", "save", "Save the file", "Mod+S"],
  ["code", "saveAs", "Save the file as…", "Shift+Mod+S"],
  ["code", "find", "Find", "Mod+F"],
  ["code", "replace", "Find and replace", "Alt+Mod+F"],
  ["code", "next", "Find the next one", "Mod+G", "F3"],
  ["code", "previous", "Find the one before", "Shift+Mod+G", "Shift+F3"],
  ["code", "line", "Go to a line…", "Mod+L"],
  ["code", "comment", "Turn lines into comments and back", "Mod+/"],
  ["code", "indent", "Move lines in", "Mod+]"],
  ["code", "outdent", "Move lines out", "Mod+["],
  ["code", "up", "Move lines up", "Alt+Up"],
  ["code", "down", "Move lines down", "Alt+Down"],
  ["code", "duplicate", "Duplicate lines", "Shift+Mod+D"],
].map(([area, id, label, ...keys]) => ({ area, id, label, keys, name: area + ":" + id }));
export const SHORTCUTS = TABLE;
const byName = new Map(TABLE.map(c => [c.name, c]));

// The person's own keys, from the settings, replace the usual ones.
export const keysOf = c => pref("keys")[c.name] || c.keys;
export const command = (area, id) => byName.get(area + ":" + id);
export function setKeys(c, keys) {
  const all = { ...pref("keys") };
  if (!keys || JSON.stringify(keys) === JSON.stringify(c.keys)) delete all[c.name]; else all[c.name] = keys;
  return all;
}
// Others in reach of the same key press.
export const clashes = (c, combo) => TABLE.filter(o => o !== c && (o.area === c.area || o.area === "app" || c.area === "app") && keysOf(o).includes(combo));

const NAMED = { " ": "Space", ArrowLeft: "Left", ArrowRight: "Right", ArrowUp: "Up", ArrowDown: "Down", Escape: "Esc" };
const BY_CODE = { Backslash: "\\", Period: ".", Comma: ",", Slash: "/", Minus: "-", Equal: "=", BracketLeft: "[", BracketRight: "]", Semicolon: ";", Quote: "'", Backquote: "`" };
// The name of a key press, such as "Shift+Mod+S". Mod is Command on a Mac and Ctrl elsewhere.
export function comboOf(e) {
  if (["Shift", "Control", "Alt", "Meta", "CapsLock", "Dead", "AltGraph"].includes(e.key) && !(e.altKey && e.key === "Dead") || e.isComposing) return "";
  const mod = e.ctrlKey || e.metaKey, code = e.code || "";
  let k = NAMED[e.key] || e.key, shift = e.shiftKey;
  // With Alt or Command held, the character says little about the key itself.
  if (e.altKey || mod || !k) { if (/^Key[A-Z]$/.test(code) && (e.altKey || !/^[a-z]$/i.test(k))) k = code[3]; else if (/^Digit\d$/.test(code)) k = code[5]; else if (BY_CODE[code]) k = BY_CODE[code]; }
  if (k.length === 1) { if (/[a-z]/i.test(k)) k = k.toUpperCase(); else if (!e.altKey && !mod) shift = false; }
  if (k === "+" && !shift) k = "=";
  return (shift ? "Shift+" : "") + (e.altKey ? "Alt+" : "") + (mod ? "Mod+" : "") + k;
}
const SIGNS = MAC ? { Shift: "⇧", Alt: "⌥", Mod: "⌘", Left: "←", Right: "→", Up: "↑", Down: "↓", Enter: "↩", Backspace: "⌫", Delete: "⌦", Esc: "esc" } : { Mod: "Ctrl", Left: "←", Right: "→", Up: "↑", Down: "↓", Delete: "Del" };
export function pretty(combo) {
  const plus = combo.endsWith("+") && combo.length > 1, parts = (plus ? combo.slice(0, -1) + "Plus" : combo).split("+").map(p => p === "Plus" ? "+" : SIGNS[p] || p);
  return parts.join(MAC ? (parts.slice(0, -1).every(p => p.length === 1) ? "" : " ") : "+");
}
export const hintFor = (area, id) => { const c = command(area, id), k = c && keysOf(c)[0]; return k ? pretty(k) : ""; };

// ---------- running them ----------
const actions = {};
export function provide(area, list) { Object.assign(actions[area] ||= {}, list); }
export const run = (area, id) => actions[area][id]();
// A menu entry for a command: the label and key come from the table.
export const entry = (area, id, more = {}) => ({ label: command(area, id).label, hint: COMMAND_HINTS[area + ":" + id], keys: hintFor(area, id), do: () => run(area, id), ...more });
// Runs what the pressed key stands for. False when it stands for nothing here.
export function press(area, combo, allowed = () => true) {
  const c = TABLE.find(x => x.area === area && keysOf(x).includes(combo) && allowed(x));
  if (!c || !actions[area]?.[c.id]) return false;
  try { return Promise.resolve(actions[area][c.id]()).catch(e => toast(e.message || String(e), "bad")), true; } catch (e) { toast(e.message || String(e), "bad"); return true; }
}
export function missing() { return TABLE.filter(c => !actions[c.area]?.[c.id]).map(c => c.name); }

const MOUSE = {
  timeline: [["Drag a diamond", "Move it in time, with all selected ones"], ["Drag in a row", "Select with a box; Shift adds"], ["Drag in the ruler", "Move through time; the ends of its bar set the first and last frame"], ["Double-click", "Go to that frame"], ["Scroll", "Up and down, left and right; with Ctrl or a pinch, zoom"], ["Middle button, Alt + drag", "Move the view"]],
  graph: [["Click, drag", "Select, move; empty space selects with a box"], ["Double-click", "Add a keyframe"], ["Right-click", "All actions"], ["Shift + right-click", "Place the cursor (see Pivot)"], ["Middle button, Alt + drag", "Move the view; with Ctrl, zoom"], ["Scroll", "Zoom; Shift: values only, Alt: frames only"], ["While moving", "X or Y, a number, Shift for precision, Ctrl to switch snapping"]],
  paint: [["Drag on the fractal", "Paint; Ctrl does the opposite, Shift blurs"], ["Drag beside it, right button", "Turn or move the view"], ["While changing the brush", "Type a number; click keeps it"]],
  view: [["Drag", "Turn the view; with Shift or the right button, move it"], ["Scroll", "Zoom"], ["While moving", "X, Y or Z, and a number"], ["Right-click", "How the fractal is shown, its information and its material"]],
  nodes: [["Right-click", "Add a node"], ["Drag from a square", "Connect"], ["Drag", "Move the view; Shift selects with a box"], ["Scroll", "Zoom"]],
};
export function shortcutList() {
  return AREAS.map(([area, title]) => [h("h3", {}, title), h("dl", { class: "keys" }, [...TABLE.filter(c => c.area === area && keysOf(c).length).map(c => [keysOf(c).map(pretty).join("  or  "), c.label]), ...(MOUSE[area] || [])].flatMap(([k, d]) => [h("dt", {}, k), h("dd", {}, d)]))]);
}
