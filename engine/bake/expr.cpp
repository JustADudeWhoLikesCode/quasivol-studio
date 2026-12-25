// Reads formulas such as 8 + sin(frame / 20), turns them into short programs, and calculates them
// for a frame.
#include "expr.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace mb {

namespace {

// Keyframe curves. Modes and easing match Blender's F-curves.
enum CurveMode {
  C_LINEAR, C_CONSTANT, C_BEZIER, C_SMOOTH, C_SINE, C_QUAD, C_CUBIC, C_QUART, C_QUINT, C_EXPO, C_CIRC, C_BACK,
  C_BOUNCE, C_ELASTIC
};
enum CurveEase { EASE_IN, EASE_OUT, EASE_IN_OUT };
enum CurveExtend { EXTEND_HOLD, EXTEND_LINEAR, EXTEND_CYCLE };

struct CurveKey {
  double f = 0, v = 0;
  CurveMode mode = C_LINEAR;
  CurveEase ease = EASE_IN_OUT;
  double b[4] = {0, 0, 0, 0};  // bezier: right handle of this key, left handle of the next (frame, value)
};

struct ModeDef {
  const char* name;
  CurveMode mode;
};
const ModeDef kModes[] = {
    {"linear", C_LINEAR}, {"constant", C_CONSTANT}, {"hold", C_CONSTANT}, {"bezier", C_BEZIER}, {"smooth", C_SMOOTH},
    {"sine", C_SINE},     {"quad", C_QUAD},         {"cubic", C_CUBIC},   {"quart", C_QUART},   {"quint", C_QUINT},
    {"expo", C_EXPO},     {"circ", C_CIRC},         {"back", C_BACK},     {"bounce", C_BOUNCE}, {"elastic", C_ELASTIC},
};

// 0 -> 1 ease-in shape for u in [0, 1].
double easeIn(CurveMode m, double u) {
  switch (m) {
    case C_SINE: return 1 - std::cos(u * M_PI / 2);
    case C_QUAD: return u * u;
    case C_CUBIC: return u * u * u;
    case C_QUART: return u * u * u * u;
    case C_QUINT: return u * u * u * u * u;
    case C_EXPO: return (std::pow(2, 10 * (u - 1)) - 0.0009765625) / 0.9990234375;
    case C_CIRC: return 1 - std::sqrt(std::max(0.0, 1 - u * u));
    case C_BACK: return u * u * (2.70158 * u - 1.70158);
    case C_BOUNCE: {
      double t = 1 - u;
      if (t < 1 / 2.75) return 1 - 7.5625 * t * t;
      if (t < 2 / 2.75) return t -= 1.5 / 2.75, 1 - (7.5625 * t * t + 0.75);
      if (t < 2.5 / 2.75) return t -= 2.25 / 2.75, 1 - (7.5625 * t * t + 0.9375);
      return t -= 2.625 / 2.75, 1 - (7.5625 * t * t + 0.984375);
    }
    default: return u;
  }
}

// Blender's elastic easing with its default amplitude (0.8, in value units) and
// period (4.1 frames), so it depends on the change in value and the length.
double elasticShape(CurveEase e, double u, double change, double len) {
  if (u <= 0 || u >= 1 || change == 0) return u <= 0 ? 0 : 1;
  const double period = 4.1, c = std::fabs(change);
  auto wave = [&](double t) {  // t <= 0
    double s = period / 4, f = 1, amp = 1;
    if (c > 0.8) {
      f = 0.8 / c;
      const double x = std::fabs(t * len) / s;
      if (x < 1) f = f * x + (1 - x);
    } else {
      s = period / (2 * M_PI) * std::asin(change / 0.8);
      amp = 0.8 / change;
    }
    return f * amp * std::pow(2, 10 * t) * std::sin((t * len - s) * 2 * M_PI / period);
  };
  if (e == EASE_IN) return -wave(u - 1);
  if (e == EASE_OUT) return wave(-u) + 1;
  return u < 0.5 ? -0.5 * wave(2 * u - 1) : 0.5 * wave(1 - 2 * u) + 1;
}

double easeShape(CurveMode m, CurveEase e, double u) {
  if (m == C_BACK && e == EASE_IN_OUT) {  // Blender overshoots more here
    const double s = 1.70158 * 1.525, w = u < 0.5 ? 2 * u : 2 - 2 * u, b = w * w * ((s + 1) * w - s) / 2;
    return u < 0.5 ? b : 1 - b;
  }
  if (e == EASE_IN) return easeIn(m, u);
  if (e == EASE_OUT) return 1 - easeIn(m, 1 - u);
  return u < 0.5 ? easeIn(m, 2 * u) / 2 : 1 - easeIn(m, 2 - 2 * u) / 2;
}

// The value between two keyframes, by the interpolation of the first one.
double evalSegment(const CurveKey& a, const CurveKey& b, double f) {
  const double u = (f - a.f) / (b.f - a.f);
  if (a.mode == C_CONSTANT) return a.v;
  if (a.mode == C_BEZIER) {
    // A flat segment returns its value exactly, so a pause gives identical frames.
    if (a.v == b.v && a.b[1] == a.v && a.b[3] == a.v) return a.v;
    const double x1 = std::clamp(a.b[0], a.f, b.f), x2 = std::clamp(a.b[2], a.f, b.f);
    double lo = 0, hi = 1, t = u;
    for (int i = 0; i < 60; ++i) {
      const double s = 1 - t;
      const double x = s * s * s * a.f + 3 * s * s * t * x1 + 3 * s * t * t * x2 + t * t * t * b.f;
      (x < f ? lo : hi) = t;
      t = (lo + hi) / 2;
    }
    const double s = 1 - t;
    return s * s * s * a.v + 3 * s * s * t * a.b[1] + 3 * s * t * t * a.b[3] + t * t * t * b.v;
  }
  double e = u;
  if (a.mode == C_SMOOTH) e = u * u * (3 - 2 * u);
  else if (a.mode == C_ELASTIC) e = elasticShape(a.ease, u, b.v - a.v, b.f - a.f);
  else if (a.mode != C_LINEAR) e = easeShape(a.mode, a.ease, u);
  return a.v + (b.v - a.v) * e;
}

// The value of a whole curve, also before its first and after its last keyframe.
double evalCurve(const std::vector<CurveKey>& k, CurveExtend ext, double f) {
  const CurveKey &a = k.front(), &z = k.back();
  if (k.size() > 1 && ext == EXTEND_CYCLE) {
    const double len = z.f - a.f;
    f = a.f + (f - a.f) - len * std::floor((f - a.f) / len);
  }
  if (f == a.f) return a.v;
  if (f == z.f) return z.v;
  if (f < a.f || f > z.f) {
    if (k.size() < 2 || ext != EXTEND_LINEAR) return f < a.f ? a.v : z.v;
    // Continue with the slope at the end of the curve.
    const bool left = f < a.f;
    const CurveKey& p = left ? k[0] : k[k.size() - 2];
    const CurveKey& q = left ? k[1] : z;
    double df = q.f - p.f, dv = p.mode == C_CONSTANT ? 0 : q.v - p.v;
    if (p.mode == C_BEZIER) {
      df = left ? p.b[0] - p.f : q.f - p.b[2];
      dv = left ? p.b[1] - p.v : q.v - p.b[3];
    }
    const double slope = df > 0 ? dv / df : 0;
    return left ? a.v + slope * (f - a.f) : z.v + slope * (f - z.f);
  }
  const auto it = std::upper_bound(k.begin(), k.end(), f, [](double x, const CurveKey& c) { return x < c.f; });
  return evalSegment(*(it - 1), *it, f);
}

}  // namespace

struct Expr::Node {
  enum Kind { Num, Var, Neg, Bin, Call, Curve } kind = Num;
  double value = 0;
  int index = 0;  // variable id or function id
  char op = 0;
  std::vector<std::shared_ptr<Node>> kids;
  std::vector<CurveKey> keys;  // Curve
  CurveExtend extend = EXTEND_HOLD;
};

namespace {

enum VarId { V_FRAME, V_T, V_TIME, V_START, V_END, V_FPS };

struct VarDef {
  const char* name;
  int id;
};
const VarDef kVars[] = {{"frame", V_FRAME}, {"f", V_FRAME}, {"t", V_T},       {"time", V_TIME},
                        {"start", V_START}, {"end", V_END}, {"fps", V_FPS}};

struct ConstDef {
  const char* name;
  double value;
};
const ConstDef kConsts[] = {{"pi", M_PI}, {"tau", 2.0 * M_PI}, {"e", M_E}};

enum FnId {
  F_SIN, F_COS, F_TAN, F_ASIN, F_ACOS, F_ATAN, F_ATAN2, F_SQRT, F_ABS, F_EXP, F_LOG, F_LOG2, F_LOG10,
  F_POW, F_MIN, F_MAX, F_CLAMP, F_MIX, F_LERP, F_SMOOTHSTEP, F_FLOOR, F_CEIL, F_ROUND, F_FRACT,
  F_SIGN, F_MOD, F_RAD, F_DEG, F_PINGPONG, F_STEP
};

struct FnDef {
  const char* name;
  int id;
  int arity;
};
const FnDef kFns[] = {
    {"sin", F_SIN, 1},       {"cos", F_COS, 1},     {"tan", F_TAN, 1},
    {"asin", F_ASIN, 1},     {"acos", F_ACOS, 1},   {"atan", F_ATAN, 1},
    {"atan2", F_ATAN2, 2},   {"sqrt", F_SQRT, 1},   {"abs", F_ABS, 1},
    {"exp", F_EXP, 1},       {"log", F_LOG, 1},     {"ln", F_LOG, 1},
    {"log2", F_LOG2, 1},     {"log10", F_LOG10, 1}, {"pow", F_POW, 2},
    {"min", F_MIN, 2},       {"max", F_MAX, 2},     {"clamp", F_CLAMP, 3},
    {"mix", F_MIX, 3},       {"lerp", F_LERP, 3},   {"smoothstep", F_SMOOTHSTEP, 3},
    {"floor", F_FLOOR, 1},   {"ceil", F_CEIL, 1},   {"round", F_ROUND, 1},
    {"fract", F_FRACT, 1},   {"sign", F_SIGN, 1},   {"mod", F_MOD, 2},
    {"rad", F_RAD, 1},       {"deg", F_DEG, 1},     {"pingpong", F_PINGPONG, 2},
    {"step", F_STEP, 2},
};

using NodeP = std::shared_ptr<Expr::Node>;

// Turns the text into a tree, by the usual order: conditions, sums, products, powers, single values.
class Parser {
 public:
  explicit Parser(const std::string& s) : s_(s) {}

  NodeP parseAll(std::string& err, bool& constant) {
    NodeP n = expr();
    skipWs();
    if (err_.empty() && pos_ < s_.size()) fail(std::string("unexpected '") + s_[pos_] + "'");
    if (!err_.empty()) {
      err = err_;
      return nullptr;
    }
    constant = !usesVar_;
    return n;
  }

 private:
  void fail(const std::string& msg) {
    if (err_.empty()) err_ = msg + " at position " + std::to_string(pos_ + 1);
  }
  void skipWs() {
    while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
  }
  bool accept(char c) {
    skipWs();
    if (pos_ < s_.size() && s_[pos_] == c) {
      ++pos_;
      return true;
    }
    return false;
  }
  static NodeP num(double v) {
    auto n = std::make_shared<Expr::Node>();
    n->kind = Expr::Node::Num;
    n->value = v;
    return n;
  }
  NodeP bin(char op, NodeP a, NodeP b) {
    if (++parts_ > 500) fail("the formula is too long");
    if (!err_.empty()) return a;
    auto n = std::make_shared<Expr::Node>();
    n->kind = Expr::Node::Bin;
    n->op = op;
    n->kids = {std::move(a), std::move(b)};
    return n;
  }

  bool number(double& v) {
    skipWs();
    const char* begin = s_.c_str() + pos_;
    const char* digits = begin + (*begin == '-' || *begin == '+');
    if (!std::isdigit(static_cast<unsigned char>(*digits)) && *digits != '.') return false;
    char* end = nullptr;
    v = std::strtod(begin, &end);
    if (end == begin) return false;
    pos_ += size_t(end - begin);
    return true;
  }
  std::string word() {
    skipWs();
    std::string w;
    while (pos_ < s_.size() && (std::isalpha(static_cast<unsigned char>(s_[pos_])) || (s_[pos_] == '-' && !w.empty())))
      w += char(std::tolower(static_cast<unsigned char>(s_[pos_++])));
    return w;
  }

  // keys(frame value [mode], ... [, extend linear|cycle])
  NodeP curve() {
    auto n = std::make_shared<Expr::Node>();
    n->kind = Expr::Node::Curve;
    usesVar_ = true;
    do {
      CurveKey k;
      if (!number(k.f)) {
        const std::string w = word(), how = w == "extend" ? word() : "";
        if (how == "linear") n->extend = EXTEND_LINEAR;
        else if (how == "cycle") n->extend = EXTEND_CYCLE;
        else if (how != "hold") fail("keys(): expected 'frame value' or 'extend linear|cycle|hold'");
        continue;
      }
      if (!number(k.v)) fail("keys(): expected a value after the frame number");
      std::string w = word();
      if (!w.empty()) {
        const size_t dash = w.find('-');
        const std::string ease = dash == std::string::npos ? "" : w.substr(dash + 1);
        w = w.substr(0, dash);
        const ModeDef* def = nullptr;
        for (const auto& m : kModes)
          if (w == m.name) def = &m;
        if (!def) fail("keys(): unknown mode '" + w + "'");
        else k.mode = def->mode;
        if (ease == "in") k.ease = EASE_IN;
        else if (ease == "out") k.ease = EASE_OUT;
        else if (!ease.empty() && ease != "in-out") fail("keys(): use -in, -out or -in-out after the mode");
        if (k.mode == C_BEZIER)
          for (double& b : k.b)
            if (!number(b)) fail("keys(): bezier needs 4 numbers (frame value of each handle)");
      }
      n->keys.push_back(k);
    } while (err_.empty() && accept(','));
    if (!accept(')')) fail("expected ')'");
    if (n->keys.empty()) {
      fail("keys() needs at least one keyframe");
      return num(0);
    }
    std::stable_sort(n->keys.begin(), n->keys.end(), [](const CurveKey& a, const CurveKey& b) { return a.f < b.f; });
    for (size_t i = 1; i < n->keys.size(); ++i)
      if (n->keys[i].f == n->keys[i - 1].f) fail("keys(): two keyframes on the same frame");
    return n;
  }

  NodeP expr() {
    NodeP left = term();
    for (;;) {
      if (accept('+')) left = bin('+', left, term());
      else if (accept('-')) left = bin('-', left, term());
      else return left;
    }
  }
  NodeP term() {
    NodeP left = unary();
    for (;;) {
      if (accept('*')) left = bin('*', left, unary());
      else if (accept('/')) left = bin('/', left, unary());
      else if (accept('%')) left = bin('%', left, unary());
      else return left;
    }
  }
  // Every way to nest goes through here. A formula from a project of someone
  // else must not use up the stack.
  NodeP unary() {
    struct Level {
      int& n;
      ~Level() { --n; }
    } level{++depth_};
    if (depth_ > 100) {
      fail("the formula is nested too deeply");
      return num(0);
    }
    if (accept('-')) {
      auto n = std::make_shared<Expr::Node>();
      n->kind = Expr::Node::Neg;
      n->kids = {unary()};
      return n;
    }
    if (accept('+')) return unary();
    return power();
  }
  NodeP power() {
    NodeP base = atom();
    if (accept('^')) return bin('^', base, unary());  // right-associative
    return base;
  }
  // A number, a name, a function with its arguments, or something in brackets.
  NodeP atom() {
    skipWs();
    if (pos_ >= s_.size()) {
      fail("unexpected end of expression");
      return num(0);
    }
    const char c = s_[pos_];
    if (std::isdigit(static_cast<unsigned char>(c)) || c == '.') {
      const char* begin = s_.c_str() + pos_;
      char* end = nullptr;
      const double v = std::strtod(begin, &end);
      if (end == begin) {
        fail("bad number");
        return num(0);
      }
      pos_ += size_t(end - begin);
      return num(v);
    }
    if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
      const size_t b = pos_;
      while (pos_ < s_.size() &&
             (std::isalnum(static_cast<unsigned char>(s_[pos_])) || s_[pos_] == '_'))
        ++pos_;
      std::string id = s_.substr(b, pos_ - b);
      for (char& ch : id) ch = char(std::tolower(static_cast<unsigned char>(ch)));
      if (accept('(')) {
        if (id == "keys") return curve();
        const FnDef* fn = nullptr;
        for (const auto& f : kFns)
          if (id == f.name) fn = &f;
        if (!fn) {
          fail("unknown function '" + id + "'");
          return num(0);
        }
        auto n = std::make_shared<Expr::Node>();
        n->kind = Expr::Node::Call;
        n->index = fn->id;
        if (!accept(')')) {
          do {
            n->kids.push_back(expr());
          } while (accept(','));
          if (!accept(')')) fail("expected ')'");
        }
        if (int(n->kids.size()) != fn->arity)
          fail("function '" + id + "' takes " + std::to_string(fn->arity) + " argument(s)");
        return n;
      }
      for (const auto& v : kVars) {
        if (id == v.name) {
          auto n = std::make_shared<Expr::Node>();
          n->kind = Expr::Node::Var;
          n->index = v.id;
          usesVar_ = true;
          return n;
        }
      }
      for (const auto& k : kConsts)
        if (id == k.name) return num(k.value);
      fail("unknown name '" + id + "'");
      return num(0);
    }
    if (accept('(')) {
      NodeP n = expr();
      if (!accept(')')) fail("expected ')'");
      return n;
    }
    fail(std::string("unexpected '") + c + "'");
    return num(0);
  }

  const std::string& s_;
  size_t pos_ = 0;
  std::string err_;
  bool usesVar_ = false;
  int depth_ = 0, parts_ = 0;
};

// Calculates the tree for one frame.
double evalNode(const Expr::Node& n, const ExprContext& ctx) {
  switch (n.kind) {
    case Expr::Node::Num:
      return n.value;
    case Expr::Node::Var:
      switch (n.index) {
        case V_FRAME: return ctx.frame;
        case V_T: return ctx.t;
        case V_TIME: return ctx.time;
        case V_START: return ctx.start;
        case V_END: return ctx.end;
        case V_FPS: return ctx.fps;
      }
      return 0;
    case Expr::Node::Curve:
      return evalCurve(n.keys, n.extend, ctx.frame);
    case Expr::Node::Neg:
      return -evalNode(*n.kids[0], ctx);
    case Expr::Node::Bin: {
      const double a = evalNode(*n.kids[0], ctx), b = evalNode(*n.kids[1], ctx);
      switch (n.op) {
        case '+': return a + b;
        case '-': return a - b;
        case '*': return a * b;
        case '/': return a / b;
        case '%': return a - b * std::floor(a / b);
        case '^': return std::pow(a, b);
      }
      return 0;
    }
    case Expr::Node::Call: {
      double a[3] = {0, 0, 0};
      for (size_t i = 0; i < n.kids.size() && i < 3; ++i) a[i] = evalNode(*n.kids[i], ctx);
      switch (n.index) {
        case F_SIN: return std::sin(a[0]);
        case F_COS: return std::cos(a[0]);
        case F_TAN: return std::tan(a[0]);
        case F_ASIN: return std::asin(a[0]);
        case F_ACOS: return std::acos(a[0]);
        case F_ATAN: return std::atan(a[0]);
        case F_ATAN2: return std::atan2(a[0], a[1]);
        case F_SQRT: return std::sqrt(a[0]);
        case F_ABS: return std::fabs(a[0]);
        case F_EXP: return std::exp(a[0]);
        case F_LOG: return std::log(a[0]);
        case F_LOG2: return std::log2(a[0]);
        case F_LOG10: return std::log10(a[0]);
        case F_POW: return std::pow(a[0], a[1]);
        case F_MIN: return std::min(a[0], a[1]);
        case F_MAX: return std::max(a[0], a[1]);
        case F_CLAMP: return std::min(std::max(a[0], a[1]), a[2]);
        case F_MIX:
        case F_LERP: return a[0] + (a[1] - a[0]) * a[2];
        case F_SMOOTHSTEP: {
          const double t = std::clamp((a[2] - a[0]) / (a[1] - a[0]), 0.0, 1.0);
          return t * t * (3 - 2 * t);
        }
        case F_FLOOR: return std::floor(a[0]);
        case F_CEIL: return std::ceil(a[0]);
        case F_ROUND: return std::round(a[0]);
        case F_FRACT: return a[0] - std::floor(a[0]);
        case F_SIGN: return (a[0] > 0) - (a[0] < 0);
        case F_MOD: return a[0] - a[1] * std::floor(a[0] / a[1]);
        case F_RAD: return a[0] * M_PI / 180.0;
        case F_DEG: return a[0] * 180.0 / M_PI;
        case F_PINGPONG: {
          const double len = a[1];
          if (len == 0) return 0;
          const double m = a[0] - 2 * len * std::floor(a[0] / (2 * len));
          return len - std::fabs(m - len);
        }
        case F_STEP: return a[1] >= a[0] ? 1.0 : 0.0;
      }
      return 0;
    }
  }
  return 0;
}

}  // namespace

std::shared_ptr<const Expr> Expr::parse(const std::string& text, std::string& error) {
  Parser p(text);
  bool constant = true;
  NodeP root = p.parseAll(error, constant);
  if (!root) return nullptr;
  auto e = std::make_shared<Expr>();
  e->text_ = text;
  e->root_ = root;
  e->constant_ = constant;
  return e;
}

double Expr::eval(const ExprContext& ctx) const { return root_ ? evalNode(*root_, ctx) : 0.0; }

const char* exprFunctionList() {
  return "sin cos tan asin acos atan atan2 sqrt abs exp log log2 log10 pow min max clamp "
         "mix/lerp smoothstep floor ceil round fract sign mod rad deg pingpong step keys";
}

}  // namespace mb
