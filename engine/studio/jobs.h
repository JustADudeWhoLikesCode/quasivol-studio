// Bakes and renders run as their own processes, so stopping one can never harm
// the open project. Their progress ends up in the page's event list.
#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "../platform/platform.h"
#include "../render/device.h"
#include "json.h"

namespace qv {

// Things that happened, newest version of each kept under its name.
class Events {
 public:
  void post(const std::string& key, Json value);
  void drop(const std::string& key);
  Json since(uint64_t after, double seconds);  // waits for news

 private:
  std::mutex m_;
  std::condition_variable cv_;
  uint64_t seq_ = 0;
  std::map<std::string, std::pair<uint64_t, Json>> items_;
};

// A formula's own last words, added to the message that it stopped.
std::string withReason(const std::string& message, const std::string& output);

class Jobs {
 public:
  explicit Jobs(Events& e) : events_(e) {}
  std::function<void()> onChange = [] {};

  // Reads "@{json}" lines as progress and everything else as log text.
  int run(const std::string& kind, const std::string& title, const std::vector<std::string>& argv, Json info, std::string& err);
  // Work inside this program, such as packing a project.
  using Work = std::function<Json(const CancelFlag&, const std::function<void(const std::string&, double)>&)>;
  int work(const std::string& kind, const std::string& title, Json info, Work w);
  void stop(int id);
  void stopAll();  // waits a moment for them
  void forget(int id);
  bool busy(const char* kind = nullptr);
  Json get(int id);

 private:
  struct Job {
    int id = 0;
    std::string kind, title, state = "running";
    Json info, progress = Json::object(), result = Json::object();
    std::deque<std::string> log;
    std::unique_ptr<Process> process;
    CancelFlag cancel;
    bool stopping = false;
    double started = 0, ended = 0, posted = 0;
  };
  std::shared_ptr<Job> add(const std::string& kind, const std::string& title, Json info);
  Json describe(const Job& j) const;
  void post(Job& j, bool force);
  void end(const std::shared_ptr<Job>& j, const std::string& state);

  Events& events_;
  std::mutex m_;
  int next_ = 1;
  std::map<int, std::shared_ptr<Job>> jobs_;
};

}  // namespace qv
