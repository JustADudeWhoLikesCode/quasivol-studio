// Environment lighting. Every mode is baked to a latitude/longitude image plus
// a table for picking directions in proportion to their brightness.
#pragma once

#include "../studio/scene.h"
#include "device.h"

namespace qv {

struct EnvironmentMap {
  TextureRef texture;
  BufferRef cells;
  int cellW = 1, cellH = 1;
  float meanLuminance = 0;
  EnvironmentMap(const EnvironmentSettings& s, Device& d);
};

// Walker/Vose alias table: picks an item in proportion to its weight in constant time.
struct AliasTable {
  std::vector<float> prob;
  std::vector<uint32_t> alias;
  explicit AliasTable(const std::vector<float>& weights);
};

void parallelRows(int n, const std::function<void(int)>& body);

}  // namespace qv
