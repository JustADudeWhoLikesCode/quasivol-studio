// Writes the bake's messages to the terminal, with colors and one live line where the terminal
// can show them.
#include "console.h"

#include "../platform/posix.h"
#ifndef _WIN32
#include <sys/ioctl.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "common.h"

namespace mb {

Console con;

void Console::init(bool noColor) {
  tty_ = isatty(STDOUT_FILENO) != 0;
#ifdef _WIN32
  SetConsoleOutputCP(CP_UTF8);
  DWORD mode = 0;
  HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (tty_ && GetConsoleMode(out, &mode)) SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#endif
  const char* nc = std::getenv("NO_COLOR");
  const char* term = std::getenv("TERM");
  color_ = tty_ && !noColor && !(nc && *nc) && !(term && std::string(term) == "dumb");
}

int Console::width() const {
#ifdef _WIN32
  CONSOLE_SCREEN_BUFFER_INFO i;
  if (tty_ && GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &i)) return i.srWindow.Right - i.srWindow.Left + 1;
#else
  struct winsize ws {};
  if (tty_ && ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 20) return ws.ws_col;
#endif
  return 120;
}

std::string Console::wrap(const char* code, const std::string& s) const {
  if (!color_) return s;
  return std::string("\033[") + code + "m" + s + "\033[0m";
}

size_t Console::visibleLength(const std::string& s) {
  size_t n = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == 0x1b) {  // skip ANSI escape
      while (i < s.size() && s[i] != 'm') ++i;
      continue;
    }
    if ((c & 0xc0) != 0x80) ++n;  // count UTF-8 lead bytes only
  }
  return n;
}

// A progress bar made of block characters.
std::string Console::bar(double f, int w) const {
  static const char* parts[] = {"", "▏", "▎", "▍", "▌", "▋", "▊", "▉"};
  f = std::clamp(f, 0.0, 1.0);
  const double cells = f * w;
  const int full = int(cells);
  const int part = int((cells - full) * 8);
  std::string done, rest;
  for (int i = 0; i < full; ++i) done += "█";
  int used = full;
  if (full < w) {
    done += parts[part];
    used += part > 0 ? 1 : 0;
  }
  for (int i = used; i < w; ++i) rest += "·";
  return dim("▕") + cyan(done) + dim(rest) + dim("▏");
}

void Console::endLive() {
  if (liveActive_ && tty_) {
    std::fputs("\r\033[2K", stdout);
    std::fflush(stdout);
  }
  liveActive_ = false;
}

void Console::print(const std::string& s) {
  if (quiet) return;
  endLive();
  std::fputs(s.c_str(), stdout);
  std::fputc('\n', stdout);
  std::fflush(stdout);
}

void Console::detail(const std::string& s) {
  if (verbose) print(dim(s));
}

void Console::error(const std::string& s) {
  endLive();
  std::fprintf(stderr, "%s %s\n", red("error:").c_str(), s.c_str());
  std::fflush(stderr);
}

void Console::warn(const std::string& s) {
  endLive();
  std::fprintf(stderr, "%s %s\n", yellow("warning:").c_str(), s.c_str());
  std::fflush(stderr);
}

// Rewrites the last line, shortened to the width of the terminal. Without one, a plain line now and then.
void Console::live(const std::vector<std::string>& segments) {
  if (quiet) return;
  if (!tty_) {
    // Redirected output (log files, pipes): a plain progress line every 5
    // seconds of a long phase; short phases print only their summary line.
    const double now = nowSeconds();
    if (!liveActive_) {
      liveActive_ = true;
      lastPlain_ = now;
      return;
    }
    if (now - lastPlain_ < 5.0) return;
    lastPlain_ = now;
    std::string line;
    for (const auto& s : segments) line += (line.empty() ? "" : "  ") + s;
    std::fputs((line + "\n").c_str(), stdout);
    std::fflush(stdout);
    return;
  }
  const size_t maxw = size_t(width() - 1);
  std::string line;
  for (const auto& s : segments) {
    const std::string next = line.empty() ? s : line + "  " + s;
    if (visibleLength(next) > maxw) break;
    line = next;
  }
  std::fputs(("\r\033[2K" + line).c_str(), stdout);
  std::fflush(stdout);
  liveActive_ = true;
}

}  // namespace mb
