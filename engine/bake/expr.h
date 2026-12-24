// Tiny math-expression language used for animated parameters, e.g.
//   power = 2 + 10 * smoothstep(0, 1, t)
//   phi_phase = 360 * t
// Variables: frame, t (0..1 over the frame range), time (seconds), start, end, fps.
// Keyframes (what the graph editor writes):
//   power = keys(1 8, 90 8 smooth, 150 5 bezier 170 5 190 7, 210 7)
// Each entry is "frame value [mode]"; the mode shapes the segment after that key.
// Constants: pi, tau, e.  Operators: + - * / % ^ and parentheses.
#pragma once

#include <memory>
#include <string>

namespace mb {

struct ExprContext {
  double frame = 1;
  double t = 0;
  double time = 0;
  double start = 1;
  double end = 1;
  double fps = 24;
};

class Expr {
 public:
  struct Node;

  // Returns nullptr and fills `error` on a syntax error.
  static std::shared_ptr<const Expr> parse(const std::string& text, std::string& error);

  double eval(const ExprContext& ctx) const;
  bool isConstant() const { return constant_; }
  const std::string& text() const { return text_; }

 private:
  std::string text_;
  std::shared_ptr<Node> root_;
  bool constant_ = true;
};

// Human-readable list of functions for --help.
const char* exprFunctionList();

}  // namespace mb
