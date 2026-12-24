// quasivol serve: the program behind the app's page.
#pragma once

#include <string>
#include <vector>

namespace qv {
int serveMain(const std::vector<std::string>& args);
std::string findBlender();  // empty when it isn't installed
}
