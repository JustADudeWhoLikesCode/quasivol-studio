// Final renders: every frame of a scene to image files. Runs as its own
// process, so it can be stopped at any moment and carried on later.
#pragma once

#include <string>
#include <vector>

namespace qv {
int renderMain(const std::vector<std::string>& args);
}
