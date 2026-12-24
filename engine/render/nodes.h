// The node catalogue, and the compiler that turns a material into a list of
// steps. Slider values live in a table next to it, so only changing the
// structure of a material needs a new shader.
#pragma once

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../studio/scene.h"
#include "ops.h"

namespace qv {

// A grid channel the material reads. channel -1: a scalar grid, or the average of a color grid.
struct GridSlot {
  std::string name;
  int channel = 0;
  auto operator<=>(const GridSlot&) const = default;
};

struct Operand {
  enum Kind { Register, Param, Number, Table } kind = Number;
  int index = 0;
  char type = 'F';  // F, C, S
};

class GraphCompiler {
 public:
  GraphCompiler() = default;
  // known: the file's grids; others read as zero. vectors: those with three channels.
  GraphCompiler(const NodeGraph& g, const std::set<std::string>& known, const std::set<std::string>& vectors);

  std::vector<GridSlot> slots;
  bool emission = false;
  std::string error;

  std::string metal(int index) const;            // source of graph_N and bound_N
  std::vector<uint32_t> program() const;         // for cpu_kernels.cpp
  std::vector<float4> params(const NodeGraph& g) const;  // values of g, which must have the same structure
  std::vector<float4> tables(const NodeGraph& g) const;

  // Changes only when the material has to be compiled again.
  static std::string structure(const NodeGraph& g);

  // ---- used by the node definitions
  struct Step {
    Op op;
    int out;
    char type;
    std::vector<Operand> args;
  };
  Operand call(Op op, std::vector<Operand> args);
  Operand number(float v) { return constant(v3(v), 'F'); }
  Operand color(V3 v) { return constant(v, 'C'); }
  Operand whole(int v) { return {Operand::Number, v, 'I'}; }
  Operand grid(const std::string& name, bool color);
  Operand ramp(int node);
  Operand blackbody();
  Operand convert(Operand a, char type);

 private:
  Operand constant(V3 v, char type);
  Operand param(int node, const std::string& key, char type);
  int slot(const std::string& name, int channel);

  std::set<std::string> known_, vectors_;
  std::vector<Step> steps_;
  std::map<std::string, int> paramIndex_;  // "node.input"
  std::vector<std::pair<int, V3>> constants_;
  int paramCount_ = 0;
  std::vector<int> ramps_;  // node ids
  bool usesBlackbody_ = false;
  int registers_ = 0;
  Operand result_;
};

Json nodeCatalogJson();
Node makeNode(const std::string& type, int id, double x, double y);
// Starting material for a file: density, plus fire or color when present.
NodeGraph standardMaterial(const std::vector<std::string>& grids);
V3 blackbodyColor(float kelvin);  // linear Rec.709 with luminance 1

}  // namespace qv
