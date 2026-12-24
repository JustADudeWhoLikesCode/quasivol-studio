// Final renders: every frame of a scene to image files. Runs as its own
// process, so it can be stopped at any moment and carried on later.
#pragma once

#include <string>
#include <vector>

#include "scene.h"

namespace qv {
int renderMain(const std::vector<std::string>& args);
// Looks for pictures of this scene's frames in a folder: how many there are, and how many of
// them were made from exactly this scene.
struct EarlierRender {
  int frames = 0, there = 0, same = 0;
};
EarlierRender earlierRender(const Scene& scene, const std::string& folder);
}
