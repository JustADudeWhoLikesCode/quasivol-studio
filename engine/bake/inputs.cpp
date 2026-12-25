// Reads the inputs that a formula file declares in its comments.
#include "inputs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <sstream>

#include "common.h"

namespace mb {

namespace {
const char* const kTypes[] = {"float", "int", "bool", "angle", "vector", "choice"};
// What the app already sends to every formula.
const std::set<std::string> kTaken = {"protocol", "power", "iterations", "max_steps", "bailout", "theta_phase", "phi_phase", "julia_mix", "julia_x", "julia_y", "julia_z", "formula", "trap", "trap_radius", "inputs"};

std::string tidy(std::string s) {
  const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
  return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
std::vector<std::string> list(const std::string& s) {
  std::vector<std::string> out;
  std::stringstream ss(s);
  for (std::string w; std::getline(ss, w, ',');) out.push_back(tidy(w));
  return out;
}
bool isName(const std::string& s) {
  return !s.empty() && s.size() <= 40 && !std::isdigit(static_cast<unsigned char>(s[0])) && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
}

// One declaration, without the comment sign and "input:".
bool parseOne(const std::string& s, KernelInput& in, std::string& err) {
  std::stringstream ss(s);
  std::string type;
  ss >> type;
  const auto t = std::find(std::begin(kTypes), std::end(kTypes), type);
  // A sentence that begins with "input:" isn't meant as one.
  if (t == std::end(kTypes) && s.find('=') == std::string::npos) return in.name.clear(), true;
  if (t == std::end(kTypes)) return err = "an input is a float, int, bool, angle, vector or choice, not '" + type + "'", false;
  in.type = InputType(t - std::begin(kTypes));
  std::string rest;
  std::getline(ss, rest);
  const size_t eq = rest.find('=');
  in.name = tidy(rest.substr(0, eq));
  if (!isName(in.name)) return err = "an input needs a name of letters, numbers and _, as in: input: " + type + " size = 1", false;
  if (std::any_of(in.name.begin(), in.name.end(), [](unsigned char c) { return std::isupper(c); })) return err = "the input " + in.name + " needs a name in small letters", false;
  if (eq == std::string::npos) return err = "the input " + in.name + " needs a value to begin with, as in: " + in.name + " = 1", false;
  rest = tidy(rest.substr(eq + 1));

  // The value ends at the range, or after as many words as the type has numbers.
  std::string value, range;
  const size_t open = rest.find('['), close = rest.find(']');
  if (open != std::string::npos && close != std::string::npos && open < close) {
    value = tidy(rest.substr(0, open)), range = rest.substr(open + 1, close - open - 1), in.help = tidy(rest.substr(close + 1));
  } else {
    size_t end = 0;
    for (int commas = in.type == InputType::Vector ? 2 : 0; end < rest.size(); end++) {
      if (rest[end] == ',') commas--;
      else if (std::isspace(static_cast<unsigned char>(rest[end])) && commas <= 0 && end > 0 && rest[end - 1] != ',') break;
    }
    value = tidy(rest.substr(0, end)), in.help = tidy(rest.substr(end));
  }

  if (in.type == InputType::Choice) {
    in.options = list(range);
    if (in.options.size() < 2 || in.options.size() > 40) return err = "the choice " + in.name + " needs its options, as in: " + in.name + " = box [box, sphere]", false;
    const auto o = std::find(in.options.begin(), in.options.end(), value);
    if (o == in.options.end()) return err = "the choice " + in.name + " begins with '" + value + "', which isn't one of its options", false;
    in.value = {double(o - in.options.begin())};
    in.ranged = true, in.low = 0, in.high = double(in.options.size() - 1);
    return true;
  }
  if (in.type == InputType::Bool) {
    if (value != "true" && value != "false" && value != "on" && value != "off") return err = "the input " + in.name + " is true or false, not '" + value + "'", false;
    in.value = {value == "true" || value == "on" ? 1.0 : 0.0};
    in.ranged = true, in.low = 0, in.high = 1;
    return true;
  }
  for (const std::string& w : list(value)) {
    double v;
    if (!parseNumber(w, v) || !std::isfinite(v)) return err = "the input " + in.name + " needs a number, not '" + w + "'", false;
    in.value.push_back(v);
  }
  if (in.value.size() != (in.type == InputType::Vector ? 3u : 1u)) return err = in.type == InputType::Vector ? "the vector " + in.name + " needs three numbers, as in: " + in.name + " = 1, 1, 1" : "the input " + in.name + " needs one number", false;
  if (!range.empty()) {
    const auto r = list(range);
    if (r.size() != 2 || !parseNumber(r[0], in.low) || !parseNumber(r[1], in.high) || !(in.low < in.high)) return err = "the range of " + in.name + " is written as [lowest, highest]", false;
    in.ranged = true;
    for (const double v : in.value)
      if (v < in.low || v > in.high) return err = "the input " + in.name + " begins outside its own range", false;
  }
  return true;
}
}  // namespace

const char* inputTypeName(InputType t) { return kTypes[int(t)]; }

std::vector<std::string> KernelInput::parts() const {
  if (type != InputType::Vector) return {name};
  return {name + "_x", name + "_y", name + "_z"};
}

double KernelInput::given(double v) const {
  if (ranged) v = std::clamp(v, low, high);
  if (type == InputType::Int || type == InputType::Choice || type == InputType::Bool) v = std::round(v);
  return type == InputType::Angle ? v * M_PI / 180 : v;
}

// Finds all lines that begin with "input:" and checks type, value and range of each.
bool parseInputs(const std::string& text, std::vector<KernelInput>& out, std::string& err) {
  out.clear();
  std::set<std::string> names;
  std::stringstream ss(text);
  int number = 0;
  for (std::string line; std::getline(ss, line);) {
    number++;
    const size_t at = line.find_first_not_of(" \t#/*-");  // the comment signs of all three languages
    if (at == std::string::npos || line.compare(at, 6, "input:") != 0) continue;
    std::string s = line.substr(at + 6);
    for (const char* end : {"*/", "-/"})
      if (const size_t e = s.rfind(end); e != std::string::npos) s.resize(e);
    KernelInput in;
    in.line = number;
    bool ok = parseOne(tidy(s), in, err);
    if (ok && in.name.empty()) continue;
    if (ok)
      for (const std::string& p : in.parts()) {
        if (kTaken.count(p)) ok = false, err = "'" + p + "' is a setting that every formula has. Give the input another name";
        else if (!names.insert(p).second) ok = false, err = "there are two inputs called " + p;
        if (!ok) break;
      }
    if (ok && names.size() > 200) ok = false, err = "a formula can have 200 inputs at most";
    if (!ok) {
      err = "in line " + std::to_string(number) + ": " + err;
      return false;
    }
    out.push_back(in);
  }
  return true;
}

}  // namespace mb
