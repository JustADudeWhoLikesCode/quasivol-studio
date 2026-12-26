// The bake as a command, and the way for other parts of the program to take over its frames.
#pragma once

#include <string>

namespace mb {

// Takes every finished frame of a bake, such as into a project file. The bake
// goes on with the next one only when it returns, so files never pile up.
struct FrameTaker {
  virtual ~FrameTaker() = default;
  // The frame is in the file at `path`, which belongs to the taker from now on.
  virtual bool take(int frame, int count, const std::string& path, std::string& err) = 0;
  // The frame has the same content as `path`, which was taken before.
  virtual bool repeat(int frame, const std::string& path, const std::string& same, std::string& err) = 0;
};

}  // namespace mb

int bakeMain(int argc, char** argv, mb::FrameTaker* taker = nullptr);
