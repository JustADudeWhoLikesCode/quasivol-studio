// The inputs of a formula file: values with a type that its author declares in a
// comment, so that they become settings in the app, like the sockets of a node.
//
//   # input: float scale = 2 [1, 3] How much larger each step is
//   # input: choice fold = box [box, sphere, none] How space is folded
#pragma once

#include <map>
#include <string>
#include <vector>

namespace mb {

enum class InputType { Float, Int, Bool, Angle, Vector, Choice };
const char* inputTypeName(InputType t);

struct KernelInput {
  InputType type = InputType::Float;
  std::string name;                  // as the formula knows it
  std::vector<double> value;         // the default: three for a vector, the option's number for a choice
  bool ranged = false;
  double low = 0, high = 1;          // values outside are moved to the nearest end
  std::vector<std::string> options;  // of a choice
  std::string help;
  int line = 0;

  // The names of its numbers: "offset" becomes offset_x, offset_y and offset_z.
  std::vector<std::string> parts() const;
  // A value as the formula gets it: inside the range, whole if it has to be, angles in radians.
  double given(double v) const;
};

// Settings of inputs are called in_NAME, so that they can't be mixed up with the app's own.
inline const std::string kInputPrefix = "in_";

// Reads the declarations in the text of a formula. False: err says what is wrong, and in which line.
bool parseInputs(const std::string& text, std::vector<KernelInput>& out, std::string& err);

}  // namespace mb
