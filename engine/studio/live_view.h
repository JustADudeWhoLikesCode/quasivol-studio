// The picture in the Scene and Shading pages: a background thread that keeps
// refining it, and starts over as soon as something changes.
#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

#include "../render/renderer.h"

namespace qv {

class LiveView {
 public:
  struct Frame {
    uint64_t number = 0, revision = 0;  // revision: which show() it belongs to
    int width = 0, height = 0;
    std::shared_ptr<std::string> rgba;
  };
  std::function<void(Json)> onStatus = [](Json) {};
  std::function<void(Json)> onBounds = [](Json) {};  // size of each volume, for the outlines on the page

  void setDevice(const std::string& which, int threads);
  uint64_t show(const Scene& s, int width, int height, Pass pass);
  // While a render runs, the view stops and gives its memory back.
  void setPaused(bool p);
  // Waits until there is a newer picture than `after`. False when none came in time.
  bool frame(uint64_t after, double seconds, Frame& out);

 private:
  struct Request {
    Scene scene;
    int width = 0, height = 0;
    Pass pass = Pass::beauty;
    std::string key, files;
  };
  void loop();
  void draw(Renderer& r, const Request& q, uint64_t seen, const CancelFlag* cancel);
  bool changed(uint64_t seen) { std::lock_guard<std::mutex> l(m_); return revision_ != seen; }
  void report(bool force = false);

  std::mutex m_;
  std::condition_variable wake_, ready_;
  Request request_;
  uint64_t revision_ = 0;
  std::shared_ptr<CancelFlag> cancel_;
  std::string loading_, device_ = "auto";
  int threads_ = 0;
  bool paused_ = false, started_ = false, reopen_ = false;
  Frame frame_;

  // used by the thread only
  Json status_ = Json::object();
  double lastStatus_ = 0, cost_ = 0;
  std::unique_ptr<Film> film_;
  std::unique_ptr<Resolved> resolved_;
  std::string bounds_;
};

}  // namespace qv
