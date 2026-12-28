// Baking and rendering without the window: save the project, close the app, and
// show the result once the app has opened itself again. See engine/studio/headless.cpp.
import { S, h, api, on, emit, baseName, toast } from "./core.js";
import { save } from "./files.js";

// Before the work begins: everything has to be in the project's file, or the app wouldn't find it again.
export async function readyToLeave() {
  if (Object.values(S.jobs).some(j => j.state === "running")) throw new Error("Something is still running, and closing the window would stop it. Wait for it to finish first.");
  return (S.path && !S.dirty) || await save();
}
// The work waits for this window to close.
export async function leave(r, what) {
  S.leaving = true; S.dirty = false;
  const native = window.webkit?.messageHandlers?.quasivol;
  if (native) { await new Promise(done => setTimeout(done, 400)); return void native.postMessage({ mode: "close" }); }
  document.body.append(h("div", { class: "away", role: "alert" }, h("h2", {}, `${what} “${S.name}” without this window`),
    h("p", {}, r.reopens ? "You can close this tab. The app opens again, with this project, when it is done." : "You can close this tab. Start the app again to see the result."),
    h("p", { class: "note" }, "A terminal window shows how far it is, unless that is switched off in the settings. You can also open the app earlier to see it, and to stop it.")));
  await api("quit").catch(() => {});
  window.close();
}

let awaited = "";  // a project whose work without the window has ended or still runs
const take = async () => {
  if (!awaited) return;
  const mine = S.path === awaited, r = await api("headless", { path: S.path, project: S.project });
  if (mine || !r.job) awaited = "";
};
// At the start: the project such work was for, if there is any.
export async function headlessProject() {
  const r = await api("headless", { look: true });
  return awaited = r.project || "";
}
export const showHeadless = () => take();
on("loaded", () => { if (document.body.classList.contains("ready")) take().catch(() => {}); });
on("job-end", j => {
  if (!j.info?.headless || j.state !== "done") return;
  if (j.info.project !== S.project) { if (j.kind === "bake") { awaited = j.info.home; toast(`“${baseName(j.info.home)}” is baked. Open it to use the volume.`, "good"); } }
  else if (j.kind === "bake" && !j.info.pack && !j.info.then) emit("save-quietly");
});
