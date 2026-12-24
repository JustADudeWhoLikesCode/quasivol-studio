// Terminal output: colours, a live single-line status (TTY) or periodic plain
// progress lines (when output is redirected to a log file).
#pragma once

#include <string>
#include <vector>

namespace mb {

class Console {
 public:
  void init(bool noColor);
  bool tty() const { return tty_; }
  int width() const;

  bool quiet = false;
  bool verbose = false;

  void print(const std::string& s);   // normal line
  void detail(const std::string& s);  // only with --verbose
  void error(const std::string& s);   // always, to stderr
  void warn(const std::string& s);

  // Live status line. `segments` are joined with two spaces and trailing ones
  // are dropped if the terminal is too narrow.
  void live(const std::vector<std::string>& segments);
  void endLive();

  std::string bold(const std::string& s) const { return wrap("1", s); }
  std::string dim(const std::string& s) const { return wrap("2", s); }
  std::string green(const std::string& s) const { return wrap("32", s); }
  std::string yellow(const std::string& s) const { return wrap("33", s); }
  std::string red(const std::string& s) const { return wrap("31", s); }
  std::string cyan(const std::string& s) const { return wrap("36", s); }
  std::string magenta(const std::string& s) const { return wrap("35", s); }
  std::string bar(double fraction, int width) const;

  static size_t visibleLength(const std::string& s);

 private:
  std::string wrap(const char* code, const std::string& s) const;
  bool tty_ = false, color_ = false, liveActive_ = false;
  double lastPlain_ = -1e9;
};

extern Console con;

}  // namespace mb
