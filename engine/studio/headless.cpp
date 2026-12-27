// Work without the window: see headless.h. Everything it says is in small files in the data folder.
#include "headless.h"
#include "../platform/platform.h"
#include "../platform/posix.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>

namespace qv {
namespace {
std::filesystem::path fsPath(const std::string& p) { return std::filesystem::path(reinterpret_cast<const char8_t*>(p.c_str())); }
std::string at(const char* name) { return joinPath(dataDir(), std::string("work/headless") + name); }
void rest(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
// In one step, so a reader never sees half of it.
bool replaceText(const std::string& path, const std::string& text) {
  std::error_code ec;
  if (!writeText(path + ".new", text)) return false;
  std::filesystem::rename(fsPath(path + ".new"), fsPath(path), ec);
  return !ec;
}
double age(const std::string& path) {
  std::error_code ec;
  const auto t = std::filesystem::last_write_time(fsPath(path), ec);
  return ec ? 1e9 : std::chrono::duration<double>(std::filesystem::file_time_type::clock::now() - t).count();
}
}  // namespace

std::string lastingPath() {
#ifdef __linux__
  if (const char* image = std::getenv("APPIMAGE"); image && *image && exists(image)) return image;
#endif
  return executablePath();
}

void startHeadless(Json task) {
  makeDirs(joinPath(dataDir(), "work"));
  for (const char* n : {".json", "-stop", "-watch"}) removeFile(at(n));
  task.set("after", double(getpid())).set("program", executablePath()).set("resources", resourceDir());
  if (!writeText(at("-task.json"), task.dump())) throw Error("Can't write to " + dataDir());
  std::string err;
  if (!startDetached({lastingPath(), "headless", at("-task.json")}, err)) throw Error("It could not be started: " + err);
}

Json headlessState() {
  Json s;
  std::string err;
  if (!exists(at(".json")) || !Json::parse(readText(at(".json")), s, err) || !s.isObject()) return Json();
  // It ended without a word: a power cut, or someone ended it.
  if (s["state"].string("") == "running" && (!processRuns(long(s["pid"].number())) || age(at(".json")) > 60)) {
    s.set("state", "failed");
    Json job = s["job"], result = job["result"].isObject() ? job["result"] : Json::object();
    result.set("error", "The work without a window was interrupted. Finished frames are kept; start it again to go on.");
    s.set("job", job.set("result", result));
  }
  return s;
}
void stopHeadless() { writeText(at("-stop"), "stop"); }
void clearHeadless() { removeFile(at(".json")); }
void watchHeadless() { writeText(at("-watch"), std::to_string(getpid())); }

int headlessMain(const std::vector<std::string>& args) {
  Json task;
  std::string err;
  if (args.size() != 1 || args[0] == "--help" || !Json::parse(readText(args[0]), task, err) || !task["argv"].isArray()) {
    std::fputs("usage: quasivol headless TASK.json\n\nThe app uses this for “Bake headlessly” and “Render headlessly”. In a terminal,\nuse quasivol bake and quasivol render: they have no window either.\n", stderr);
    return 2;
  }
  // The first thing: whoever looks finds it running.
  Json state = Json::object().set("pid", double(getpid())).set("state", "running").set("project", task["project"]).set("job", Json::object().set("kind", task["kind"]).set("title", task["title"]).set("info", task["info"]));
  replaceText(at(".json"), state.dump());
  for (int i = 0; i < 300 && processRuns(long(task["after"].number())); i++) rest(200);

  // An AppImage is unpacked somewhere else every time it starts.
  const std::string before = task["resources"].string(""), here = resourceDir();
  std::vector<std::string> argv;
  for (const Json& a : task["argv"].items()) {
    std::string t = a.string("");
    if (argv.empty()) t = executablePath();
    if (!before.empty() && before != here)
      for (size_t p = 0; (p = t.find(before, p)) != std::string::npos; p += here.size()) t.replace(p, before.size(), here);
    argv.push_back(t);
  }
  static Events events;
  static Jobs jobs(events);
  jobs.fullSpeed = true;
  std::string how = "failed";
  const int id = jobs.run(task["kind"].string("bake"), task["title"].string(""), argv, task["info"], err);
  if (id) {
    bool asked = false;
    for (int i = 0;; i++) {
      const Json j = jobs.get(id);
      how = j["state"].string("");
      if (i % 5 == 0 || how != "running") {
        Json pictures = Json::object(), smalls = Json::object();
        for (const auto& [frame, file] : jobs.allPictures(id)) pictures.set(std::to_string(frame), file);
        for (const auto& [frame, file] : jobs.allPictures(id, true)) smalls.set(std::to_string(frame), file);
        replaceText(at(".json"), state.set("state", how).set("job", j).set("pictures", pictures).set("smalls", smalls).dump());
      }
      if (how != "running") break;
      if (!asked && exists(at("-stop"))) asked = true, jobs.stop(id);
      rest(200);
    }
  } else {
    Json job = state["job"];
    replaceText(at(".json"), state.set("state", how).set("job", job.set("state", how).set("result", Json::object().set("error", err))).dump());
  }
  std::error_code ec;
  if (const std::string drafts = task["remove"].string(""); !drafts.empty() && isInside(drafts, dataDir())) std::filesystem::remove_all(fsPath(drafts), ec);
  // The app shows the result, unless it is open already.
  const long watcher = std::atol(readText(at("-watch")).c_str());
  std::vector<std::string> reopen;
  for (const Json& a : task["reopen"].items()) reopen.push_back(a.string(""));
  if (!reopen.empty() && !(watcher > 0 && processRuns(watcher)) && !startDetached(reopen, err)) std::fprintf(stderr, "error: %s\n", err.c_str());
  return how == "done" ? 0 : 1;
}

}  // namespace qv
