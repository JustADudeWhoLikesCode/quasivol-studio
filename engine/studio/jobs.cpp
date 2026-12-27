// Starts bakes and renders as their own processes, reads their progress, and stops them.
#include "jobs.h"
#include "../platform/platform.h"

#include <chrono>
#include <thread>

namespace qv {

// Adds the last useful line of a program's output to a message.
std::string withReason(const std::string& message, const std::string& output) {
  if (message.find(" stopped before answering") == std::string::npos && message.find(" stopped while computing") == std::string::npos) return message;
  std::string last, source;
  for (size_t at = 0; at < output.size();) {
    const size_t e = std::min(output.find('\n', at), output.size());
    if (e > at && output[at] != '@' && output[at] != ' ' && output.compare(at, 6, "error:") != 0) last = output.substr(at, e - at);
    at = e + 1;
  }
  // Python names the line in its own file; the last mention is the one that failed.
  std::string line;
  const size_t from = message.find("formula ");
  const std::string name = from == std::string::npos ? "" : message.substr(from + 8, message.find(" stopped") - from - 8);
  if (const size_t at = output.rfind(name + "\", line "); !name.empty() && at != std::string::npos)
    for (size_t i = at + name.size() + 8; i < output.size() && output[i] >= '0' && output[i] <= '9'; i++) line += output[i];
  // Without a line it said nothing about a mistake, and its last words can be anything.
  if (line.empty()) return message;
  const size_t at = output.find('\n', output.rfind(name + "\", line "));
  if (at != std::string::npos) source = output.substr(at + 1, output.find('\n', at + 1) - at - 1);
  source.erase(0, std::min(source.find_first_not_of(" \t"), source.size()));
  return "The formula " + name + " has a mistake in line " + line + ": " + last + (source.empty() || source == last ? "" : "\n" + source);
}



void Events::post(const std::string& key, Json v) {
  std::lock_guard<std::mutex> l(m_);
  items_[key] = {++seq_, std::move(v)};
  cv_.notify_all();
}
void Events::drop(const std::string& key) { post(key, Json()); }
Json Events::since(uint64_t after, double seconds) {
  std::unique_lock<std::mutex> l(m_);
  if (after > seq_) after = 0;
  cv_.wait_for(l, std::chrono::duration<double>(seconds), [&] { return seq_ > after; });
  Json items = Json::object();
  for (const auto& [k, v] : items_)
    if (v.first > after) items.set(k, v.second);
  return Json::object().set("seq", seq_).set("items", items);
}

std::shared_ptr<Jobs::Job> Jobs::add(const std::string& kind, const std::string& title, Json info) {
  auto j = std::make_shared<Job>();
  std::lock_guard<std::mutex> l(m_);
  j->id = next_++, j->kind = kind, j->title = title, j->info = std::move(info), j->started = now();
  jobs_[j->id] = j;
  return j;
}
Json Jobs::describe(const Job& j) const {
  Json log = Json::array();
  for (const auto& s : j.log) log.push(s);
  return Json::object().set("id", j.id).set("kind", j.kind).set("title", j.title).set("state", j.state).set("stopping", j.stopping).set("info", j.info).set("progress", j.progress).set("result", j.result)
      .set("log", log).set("seconds", (j.ended > 0 ? j.ended : now()) - j.started);
}
void Jobs::post(Job& j, bool force) {
  if (!force && now() - j.posted < 0.1) return;
  j.posted = now();
  events_.post("job:" + std::to_string(j.id), describe(j));
}
void Jobs::end(const std::shared_ptr<Job>& j, const std::string& state) {
  {
    std::lock_guard<std::mutex> l(m_);
    j->state = state, j->ended = now();
    post(*j, true);
  }
  onChange();
}

// Starts a program and reads its messages line by line.
int Jobs::run(const std::string& kind, const std::string& title, const std::vector<std::string>& argv, Json info, std::string& err) {
  Process::Options o;
  o.pipeOut = o.mergeErr = true;
  o.lowPriority = !fullSpeed;
  auto p = Process::start(argv, o, err);
  if (!p) return 0;
  const auto j = add(kind, title, std::move(info));
  {
    std::lock_guard<std::mutex> l(m_);
    j->process = std::move(p);
    post(*j, true);
  }
  onChange();
  std::thread([this, j] {
    std::string text;
    char buf[8192];
    bool ok = false;
    auto line = [&](std::string s) {
      while (!s.empty() && (s.back() == '\r' || s.back() == ' ')) s.pop_back();
      if (const size_t r = s.rfind('\r'); r != std::string::npos) s = s.substr(r + 1);
      if (s.empty()) return;
      std::lock_guard<std::mutex> l(m_);
      Json e;
      std::string bad;
      if (s[0] == '@' && Json::parse(s.substr(1), e, bad)) {
        const std::string what = e["event"].string("");
        if (what == "progress") {
          j->progress = e;
        } else if (what == "log" || what == "warning") {
          j->log.push_back((what == "warning" ? "Warning: " : "") + e["message"].string(""));
        } else if (what == "frame") {
          j->result.set("last", e);
          if (const std::string f = e["file"].string(""); !f.empty()) j->pictures[e["frame"].integer()] = f;
          if (const std::string f = e["small"].string(""); !f.empty()) j->smalls[e["frame"].integer()] = f;
          j->result.set("frames", j->result["frames"].integer() + 1);
        } else if (what == "preview") {
          j->result.set("preview", e["file"]).set("previews", j->result["previews"].integer() + 1);
        } else if (what == "error") {
          if (e["stopped"].boolean()) j->stopping = true;
          else {
            std::string all;
            for (const auto& l : j->log) all += l + "\n";
            j->result.set("error", withReason(e["message"].string("It failed."), all));
          }
        } else {
          if (what == "done" || what == "estimate") ok = true;
          j->result.set(what, e);
        }
        post(*j, what != "progress");
      } else {
        j->log.push_back(s);
        post(*j, false);
      }
      while (j->log.size() > 120) j->log.pop_front();
    };
    for (;;) {
      const long n = j->process->readSome(buf, sizeof buf);
      if (n <= 0) break;
      text.append(buf, size_t(n));
      size_t at;
      while ((at = text.find('\n')) != std::string::npos) line(text.substr(0, at)), text.erase(0, at + 1);
    }
    line(text);
    const int code = j->process->wait();
    if (!ok && !j->stopping && code != 0 && !j->result.has("error")) {
      std::lock_guard<std::mutex> l(m_);
      j->result.set("error", j->log.empty() ? "It ended unexpectedly (code " + std::to_string(code) + ")." : j->log.back());
    }
    end(j, code == 0 ? "done" : j->stopping ? "stopped" : "failed");
  }).detach();
  return j->id;
}

std::string Jobs::picture(int id, int frame, bool small) {
  std::lock_guard<std::mutex> l(m_);
  const auto j = jobs_.find(id);
  if (j == jobs_.end() || j->second->pictures.empty()) return "";
  if (small)
    if (const auto s = j->second->smalls.find(frame); s != j->second->smalls.end()) return s->second;
  const auto& p = j->second->pictures;
  auto at = p.upper_bound(frame);
  return at == p.begin() ? at->second : std::prev(at)->second;
}
std::vector<int> Jobs::pictures(int id) {
  std::lock_guard<std::mutex> l(m_);
  std::vector<int> r;
  if (const auto j = jobs_.find(id); j != jobs_.end())
    for (const auto& [f, p] : j->second->pictures) r.push_back(f);
  return r;
}

std::map<int, std::string> Jobs::allPictures(int id, bool small) {
  std::lock_guard<std::mutex> l(m_);
  const auto j = jobs_.find(id);
  return j == jobs_.end() ? std::map<int, std::string>{} : small ? j->second->smalls : j->second->pictures;
}

int Jobs::adopt(const Json& first, Json info, std::function<Json()> look, std::function<void()> halt, std::function<void(const std::string&)> ended) {
  const Json job = first["job"];
  const auto j = add(job["kind"].string("bake"), job["title"].string(""), std::move(info));
  auto take = [this, j](const Json& s) {
    const Json job = s["job"];
    j->progress = job["progress"].isObject() ? job["progress"] : Json::object();
    j->result = job["result"].isObject() ? job["result"] : Json::object();
    j->log.clear();
    for (const Json& line : job["log"].items()) j->log.push_back(line.string(""));
    for (const auto& [frame, file] : s["pictures"].members()) j->pictures[std::atoi(frame.c_str())] = file.string("");
    for (const auto& [frame, file] : s["smalls"].members()) j->smalls[std::atoi(frame.c_str())] = file.string("");
    j->started = now() - job["seconds"].number(0);
    const std::string state = s["state"].string("failed");
    if (state != "running") j->state = state, j->ended = now();
    post(*j, true);
    return state;
  };
  std::string state;
  {
    std::lock_guard<std::mutex> l(m_);
    j->halt = halt;
    state = take(first);
  }
  onChange();
  if (state != "running") {
    ended(state);
    return j->id;
  }
  std::thread([this, j, take, look, ended] {
    for (std::string state = "running"; state == "running";) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      const Json s = look();
      std::lock_guard<std::mutex> l(m_);
      state = take(s);
      if (state != "running") ended(state);
    }
    onChange();
  }).detach();
  return j->id;
}

// The same for work inside this program, on a thread of its own.
int Jobs::work(const std::string& kind, const std::string& title, Json info, Work w) {
  const auto j = add(kind, title, std::move(info));
  {
    std::lock_guard<std::mutex> l(m_);
    post(*j, true);
  }
  onChange();
  std::thread([this, j, w] {
    std::string state = "done";
    try {
      Json r = w(j->cancel, [&](const std::string& what, double f) {
        std::lock_guard<std::mutex> l(m_);
        j->progress = Json::object().set("phase", what).set("fraction", f);
        post(*j, false);
      });
      std::lock_guard<std::mutex> l(m_);
      j->result = std::move(r);
    } catch (Cancelled&) {
      state = "stopped";
    } catch (std::exception& e) {
      std::lock_guard<std::mutex> l(m_);
      j->result.set("error", e.what());
      state = "failed";
    }
    end(j, state);
  }).detach();
  return j->id;
}

// Asks nicely first; what doesn't end within seconds is ended.
void Jobs::stop(int id) {
  std::shared_ptr<Job> j;
  {
    std::lock_guard<std::mutex> l(m_);
    const auto i = jobs_.find(id);
    if (i == jobs_.end() || i->second->state != "running") return;
    j = i->second;
    const bool again = j->stopping;
    j->stopping = true;
    j->cancel.cancel();
    if (j->process) again ? j->process->kill() : j->process->interrupt();
    post(*j, true);
    if (j->halt) return j->halt();
  }
  // Something that doesn't react is ended after a while.
  std::thread([this, j] {
    std::this_thread::sleep_for(std::chrono::seconds(8));
    std::lock_guard<std::mutex> l(m_);
    if (j->state == "running" && j->process) j->process->kill();
  }).detach();
}
void Jobs::stopAll() {
  std::vector<int> ids;
  {
    std::lock_guard<std::mutex> l(m_);
    for (const auto& [id, j] : jobs_)
      if (j->state == "running" && !j->halt) ids.push_back(id);
  }
  for (const int id : ids) stop(id);
  for (int i = 0; i < 120 && ownWork(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  std::lock_guard<std::mutex> l(m_);
  for (const auto& [id, j] : jobs_)
    if (j->state == "running" && j->process) j->process->kill();
}
void Jobs::forget(int id) {
  std::lock_guard<std::mutex> l(m_);
  const auto i = jobs_.find(id);
  if (i == jobs_.end() || i->second->state == "running") return;
  jobs_.erase(i);
  events_.drop("job:" + std::to_string(id));
}
bool Jobs::busy(const char* kind) {
  std::lock_guard<std::mutex> l(m_);
  for (const auto& [id, j] : jobs_)
    if (j->state == "running" && (!kind || j->kind == kind)) return true;
  return false;
}
bool Jobs::ownWork() {
  std::lock_guard<std::mutex> l(m_);
  for (const auto& [id, j] : jobs_)
    if (j->state == "running" && !j->halt) return true;
  return false;
}
bool Jobs::packing(const std::string& project) {
  std::lock_guard<std::mutex> l(m_);
  for (const auto& [id, j] : jobs_)
    if (j->state == "running" && j->info["pack"].string("") == project) return true;
  return false;
}
Json Jobs::get(int id) {
  std::lock_guard<std::mutex> l(m_);
  const auto i = jobs_.find(id);
  return i == jobs_.end() ? Json() : describe(*i->second);
}

}  // namespace qv
