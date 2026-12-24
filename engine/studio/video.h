// Makes a video from rendered pictures.
#pragma once
#include <functional>
#include <string>
#include <vector>

namespace qv {
struct VideoJob {
  std::vector<std::string> pictures;
  std::string output;
  double fps = 24;
  double quality = 1;  // 1 = high; 0.5 = about half the size
  std::function<void(int)> progress;  // pictures done so far
};
bool canMakeVideo();
void makeVideo(const VideoJob& job);  // throws Error
int videoMain(const std::vector<std::string>& args);
}  // namespace qv
