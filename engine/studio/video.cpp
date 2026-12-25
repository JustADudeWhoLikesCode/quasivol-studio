// Makes a video from rendered pictures with ffmpeg, where the system has no encoder of its own.
#include "video.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <map>

#include "../platform/platform.h"
#include "../platform/posix.h"
#include "../render/device.h"
#include "json.h"

namespace qv {
#ifndef __APPLE__
// ffmpeg does it elsewhere, if the computer has it.
static std::string ffmpeg() {
  const std::string own = env("QUASIVOL_FFMPEG");
  return own.empty() ? findProgram("ffmpeg") : own;
}
bool canMakeVideo() { return !ffmpeg().empty(); }
// Hands the pictures to ffmpeg in the right order.
void makeVideo(const VideoJob& job) {
  const std::string program = ffmpeg();
  if (program.empty()) throw Error("Videos are made with ffmpeg, which wasn't found on this computer.");
  const std::string list = joinPath(tempDir(), "quasivol-video-" + fileStem(job.output) + ".txt");
  char number[64];
  std::snprintf(number, sizeof number, "%.6f", 1 / job.fps);
  std::string text;
  for (std::string p : job.pictures) {
    std::replace(p.begin(), p.end(), '\\', '/');
    std::string quoted;
    for (char c : p) quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
    text += "file '" + quoted + "'\nduration " + number + "\n";
  }
  if (!writeText(list, text)) throw Error("Can't write to " + tempDir());
  std::snprintf(number, sizeof number, "%g", job.fps);
  const std::string crf = std::to_string(int(17 + 10 * (1 - std::clamp(job.quality, 0.0, 1.0))));
  std::string out;
  const int code = runCommand({program, "-y", "-hide_banner", "-loglevel", "error", "-f", "concat", "-safe", "0", "-i", list, "-vf", "pad=ceil(iw/2)*2:ceil(ih/2)*2,format=yuv420p", "-r", number,
                               "-c:v", "libx264", "-crf", crf, "-movflags", "+faststart", job.output}, out);
  removeFile(list);
  if (code != 0) throw Error("ffmpeg couldn't make the video. " + out.substr(0, 400));
  if (job.progress) job.progress(int(job.pictures.size()));
}
#endif

static const char* kUsage = R"(Makes a video (.mp4) from numbered pictures.

usage: quasivol video FOLDER OUT.mp4 [options]

  --fps N            pictures per second (24)
  --name TEXT        only pictures whose name starts with this, such as frame_
  --frames A-B       only these numbers
  --quality 0-1      smaller files with less than 1 (1)

macOS makes it by itself. Other systems need ffmpeg.
)";

// quasivol video.
int videoMain(const std::vector<std::string>& args) {
  bool events = false;
  auto say = [&](const Json& j) { std::printf("@%s\n", j.dump().c_str()), std::fflush(stdout); };
  try {
    VideoJob job;
    std::string folder, name;
    int first = -2000000000, last = 2000000000;
    for (size_t i = 0; i < args.size(); i++) {
      const std::string& a = args[i];
      const bool more = i + 1 < args.size();
      if (a == "--help" || a == "-h") return std::fputs(kUsage, stdout), 0;
      else if (a == "--events") events = true;
      else if (a == "--fps" && more) job.fps = std::atof(args[++i].c_str());
      else if (a == "--quality" && more) job.quality = std::atof(args[++i].c_str());
      else if (a == "--name" && more) name = args[++i];
      else if (a == "--frames" && more) {
        const int n = std::sscanf(args[++i].c_str(), "%d-%d", &first, &last);
        if (n < 1) throw Error("--frames needs a range such as 1-120");
        if (n == 1) last = first;
      } else if (a.rfind("--", 0) == 0) throw Error("Unknown option " + a);
      else if (folder.empty()) folder = absolutePath(a);
      else if (job.output.empty()) job.output = absolutePath(a);
      else throw Error("Unknown option " + a);
    }
    if (folder.empty() || job.output.empty()) return std::fputs(kUsage, stderr), 2;
    if (!(job.fps > 0 && job.fps <= 240)) throw Error("--fps needs a number from 1 to 240");
    if (!isDir(folder)) throw Error("There is no folder " + folder);
    if (fileExt(job.output) != "mp4") job.output += ".mp4";
    // name, number, extension. The kind of picture there are most of is taken.
    std::map<std::string, std::map<int, std::string>> found;
    bool raw = false;
    for (const auto& e : std::filesystem::directory_iterator(px::pathOf(folder))) {
      const std::u8string u = e.path().filename().u8string();
      const std::string p = joinPath(folder, std::string(u.begin(), u.end())), n = fileStem(p), x = fileExt(p);
      size_t d = n.size();
      while (d > 0 && n[d - 1] >= '0' && n[d - 1] <= '9') d--;
      if (d == n.size() || n.size() - d > 9 || n.rfind(name, 0) != 0) continue;
      const int number = std::atoi(n.c_str() + d);
      if (number < first || number > last) continue;
      if (x == "exr") raw = true;
      if (x == "png" || x == "jpg" || x == "jpeg" || x == "tif" || x == "tiff") found[n.substr(0, d) + "|" + x][number] = p;
    }
    if (found.empty()) throw Error(raw ? "OpenEXR pictures hold raw light and can't go into a video. Render as PNG or JPEG for that." : "No numbered pictures were found in " + folder);
    const auto best = std::max_element(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.second.size() < b.second.size(); });
    for (const auto& [number, p] : best->second) job.pictures.push_back(p);
    const int count = int(job.pictures.size());
    job.progress = [&](int n) {
      if (events) say(Json::object().set("event", "progress").set("phase", "Making the video").set("fraction", double(n) / count));
      else std::printf("\r  %d of %d", n, count), std::fflush(stdout);
    };
    makeDirs(parentPath(job.output));
    makeVideo(job);
    if (events) say(Json::object().set("event", "done").set("path", job.output).set("frames", count).set("bytes", double(fileSize(job.output))));
    else std::printf("\r  %s: %d pictures, %.1f s\n", job.output.c_str(), count, count / job.fps);
    return 0;
  } catch (std::exception& e) {
    if (events) say(Json::object().set("event", "error").set("message", e.what()));
    else std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}
}  // namespace qv
