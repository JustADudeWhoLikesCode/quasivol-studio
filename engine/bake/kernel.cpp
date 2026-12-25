// Starts a Python, C++ or Lean formula as its own program, and exchanges points and results with
// it.
#include "kernel.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

#include "../platform/platform.h"
#include "common.h"
#include "fractal.h"
#include "inputs.h"

namespace mb {

namespace {
std::mutex gMutex;
std::vector<std::string> gCommand;                  // how to start the kernel; empty: built in
std::vector<std::unique_ptr<qv::Process>> gIdle;    // started and waiting
std::string gName;                                  // its file, for messages
std::string gError;
std::vector<KernelInput> gInputs;                   // what the file declares

// A formula with an endless loop never answers, so a stopped bake would wait for it
// forever. This ends the formulas that are still busy a moment after the stop.
struct Watch {
  std::mutex m;
  std::vector<qv::Process*> all;
};
// Ends a formula that gives no answer for too long, so that a bake can't hang.
Watch& watch() {
  static Watch* w = [] {
    auto* n = new Watch;  // never deleted: its thread runs until the program ends
    std::thread([n] {
      for (int since = 0;; std::this_thread::sleep_for(std::chrono::milliseconds(100))) {
        since = g_interrupted.load() ? since + 1 : 0;
        if (since < 15) continue;
        std::lock_guard<std::mutex> l(n->m);
        for (qv::Process* p : n->all) p->kill();
      }
    }).detach();
    return n;
  }();
  return *w;
}

void failKernel(const std::string& what) {
  std::lock_guard<std::mutex> l(gMutex);
  if (g_interrupted.load()) return;  // stopped by the person, or another copy has failed already
  if (gError.empty()) gError = what;
  g_interrupted = true;  // stops the bake; the caller reports gError
}

std::string hashOf(const std::string& s) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
  return sfmt("%016llx", (unsigned long long)h);
}

std::string firstOf(const std::string& chosen, const char* envName, std::initializer_list<const char*> names) {
  if (!chosen.empty()) return qv::findProgram(qv::expandHome(chosen));
  if (const std::string e = qv::env(envName); !e.empty()) return qv::findProgram(e);
  for (const char* n : names)
    if (std::string p = qv::findProgram(n); !p.empty()) return p;
  return {};
}

// Compiled kernels are kept, named after their source and compiler.
// " has a mistake in line 32: expected ';'" and the line itself, from what the compiler said.
std::string firstMistake(const std::string& said, const std::string& source, const std::string& name) {
  size_t at = said.find(": error: "), skip = 9;
  if (const size_t f = said.find(": fatal error: "); f < at) at = f, skip = 15;
  if (at == std::string::npos) return " didn't compile:";
  const std::string what = said.substr(at + skip, said.find_first_of("\r\n", at) - at - skip);
  // before it: FILE:LINE:COLUMN
  const size_t c = said.rfind(':', at - 1), l = c == std::string::npos || c == 0 ? c : said.rfind(':', c - 1);
  const int line = l == std::string::npos ? 0 : std::atoi(said.c_str() + l + 1);
  // The mistake may be in a file that this one includes.
  const size_t begin = l == std::string::npos ? 0 : said.find_last_of("\r\n", l) + 1;
  if (line < 1 || said.substr(begin, l - begin).find(name) == std::string::npos) return " didn't compile: " + what;
  size_t from = 0;
  for (int i = 1; i < line && from != std::string::npos; i++) from = source.find('\n', from) == std::string::npos ? std::string::npos : source.find('\n', from) + 1;
  std::string text = from == std::string::npos ? "" : source.substr(from, source.find_first_of("\r\n", from) - from);
  text.erase(0, std::min(text.find_first_not_of(" \t"), text.size()));
  return " has a mistake in line " + std::to_string(line) + ": " + what + (text.empty() ? "" : "\n" + text);
}

// Every change of a formula leaves a program behind, so only the newest are kept.
void forgetOldest(const std::string& folder, size_t most) {
  namespace fs = std::filesystem;
  std::error_code e;
  std::vector<std::pair<fs::file_time_type, fs::path>> all;
  for (fs::directory_iterator i(fs::path(reinterpret_cast<const char8_t*>(folder.c_str())), e), end; !e && i != end; i.increment(e)) {
    std::error_code skip;
    if (i->is_directory(skip)) all.emplace_back(i->last_write_time(skip), i->path());
  }
  std::sort(all.begin(), all.end());
  for (size_t i = 0; i + most < all.size(); i++) fs::remove_all(all[i].second, e);
}

// Builds a C++ or Lean formula. The program is kept, so the same text is built only once.
bool compile(const KernelChoice& c, const std::string& source, std::string& exe, std::string& err) {
  bool ok = false;
  const std::string text = qv::readText(source, &ok);
  if (!ok) {
    err = "Can't read the kernel " + source;
    return false;
  }
  const bool lean = c.language == "lean";
  const std::string tool = lean ? firstOf(c.tool, "QUASIVOL_LEAN", {"lean"}) : firstOf(c.tool, "CXX", {"clang++", "c++", "g++"});
  if (tool.empty()) {
    err = lean ? "Lean isn't installed, or can't be found. Install it from https://lean-lang.org/install, or set its path under Edit > Settings > Programs."
               : "A C++ compiler isn't installed, or can't be found. Install clang or g++, or set its path under Edit > Settings > Programs.";
    return false;
  }
  const std::string header = lean ? "" : qv::readText(qv::resource("kernels/cpp/quasivol_kernel.h"));
  const std::string dir = qv::joinPath(qv::dataDir(), "kernels/" + hashOf(text + header + tool));
  exe = qv::joinPath(dir, std::string("kernel") + (std::string(qv::kSystem) == "windows" ? ".exe" : ""));
  if (qv::exists(exe)) return true;
  qv::makeDirs(dir);
  std::string out;
  int code;
  const std::string built = exe + sfmt(".%d.new", int(getpid()));
  forgetOldest(qv::parentPath(dir), 60);
  if (lean) {
    const std::string mid = qv::joinPath(dir, "kernel.c");
    // Lean refuses files outside its root, which is the current folder unless told otherwise.
    code = qv::runCommand({tool, "--root=" + qv::parentPath(source), "--c=" + mid, source}, out);
    if (code == 0) {
      const std::string leanc = qv::findProgram(qv::joinPath(qv::parentPath(tool), fileExists(tool + ".exe") ? "leanc.exe" : "leanc"));
      code = qv::runCommand({leanc.empty() ? "leanc" : leanc, "-O3", "-DNDEBUG", "-o", built, mid}, out);
    }
  } else {
    code = qv::runCommand({tool, "-std=c++17", "-O3", "-ffast-math", "-I", qv::resource("kernels/cpp"), "-o", built, source}, out);
  }
  if (code != 0 || !qv::replaceFile(built, exe)) {
    err = "The formula " + qv::fileName(source) + firstMistake(out, text, qv::fileName(source)) + "\n\n" + (out.size() > 4000 ? out.substr(0, 4000) + "\n..." : out);
    return false;
  }
  return true;
}
}  // namespace

// Finds the language's program and gets the formula ready, or says what is missing.
bool prepareKernel(const KernelChoice& choice, std::string& description, std::string& err) {
  // A file's own ending says its language, whatever --engine is set to.
  KernelChoice c = choice;
  if (const std::string x = qv::fileExt(c.file); x == "py") c.language = "python";
  else if (x == "lean") c.language = "lean";
  else if (x == "cpp" || x == "cc" || x == "cxx") c.language = "cpp";
  std::lock_guard<std::mutex> l(gMutex);
  gCommand.clear();
  gIdle.clear();
  gError.clear();
  gInputs.clear();
  description = "C++ (built in)";
  if (c.builtIn()) return true;
  const char* shipped = c.language == "python" ? "kernels/python/mandelbulb.py" : c.language == "lean" ? "kernels/lean/Mandelbulb.lean" : "kernels/cpp/mandelbulb.cpp";
  const std::string file = c.file.empty() ? qv::resource(shipped) : qv::absolutePath(qv::expandHome(c.file));
  gName = qv::fileName(file);
  if (!qv::exists(file)) {
    err = "The formula " + file + " doesn't exist.";
    return false;
  }
  if (std::string wrong; !parseInputs(qv::readText(file), gInputs, wrong)) {
    err = "The formula " + gName + " has a mistake " + wrong;
    return false;
  }
  if (c.language == "python") {
    const std::string py = firstOf(c.tool, "QUASIVOL_PYTHON", {"python3", "python", "py"});
    if (py.empty()) {
      err = "Python isn't installed, or can't be found. Install it from https://www.python.org, or set its path under Edit > Settings > Programs.";
      return false;
    }
    // The helper module is found from any folder, and nothing is written next to it.
    const std::string old = qv::env("PYTHONPATH");
    qv::setEnv("PYTHONPATH", qv::resource("kernels/python") + (old.empty() ? "" : std::string(1, qv::kPathListSeparator) + old));
    qv::setEnv("PYTHONDONTWRITEBYTECODE", "1");
    // The helper comes first, so that a print() before the formula's own import can't get into its answers either.
    gCommand = {py, "-u", "-c", "import sys, os, runpy; f = sys.argv[1]; sys.argv = [f]; sys.path[0] = os.path.dirname(f); import quasivol_kernel; runpy.run_path(f, run_name='__main__')", file};
    description = "Python, " + qv::fileName(file);
  } else {
    std::string exe;
    if (!compile(c, file, exe, err)) return false;
    gCommand = {exe};
    description = std::string(c.language == "lean" ? "Lean, " : "C++, ") + qv::fileName(file);
  }
  return true;
}

bool kernelActive() { return !gCommand.empty(); }
std::string kernelError() {
  std::lock_guard<std::mutex> l(gMutex);
  return gError;
}

struct KernelClient::Impl {
  std::unique_ptr<qv::Process> proc;
  std::vector<double> buf;
  bool bad = false;
  void watched(bool yes) {
    if (!proc) return;
    std::lock_guard<std::mutex> l(watch().m);
    auto& a = watch().all;
    if (yes) a.push_back(proc.get());
    else a.erase(std::remove(a.begin(), a.end(), proc.get()), a.end());
  }
  ~Impl() { watched(false); }
};

// Starts the formula and tells it the settings of the frame.
std::unique_ptr<KernelClient> KernelClient::connect(const FractalSetup& s, double& degree) {
  auto k = std::unique_ptr<KernelClient>(new KernelClient);
  k->d_ = std::make_unique<Impl>();
  {
    std::lock_guard<std::mutex> l(gMutex);
    if (!gError.empty()) return nullptr;
    if (!gIdle.empty()) {
      k->d_->proc = std::move(gIdle.back());
      gIdle.pop_back();
    }
  }
  if (!k->d_->proc) {
    qv::Process::Options o;
    o.pipeIn = o.pipeOut = o.tied = true;
    o.cwd = qv::parentPath(gCommand.back());
    std::string err;
    k->d_->proc = qv::Process::start(gCommand, o, err);
    if (!k->d_->proc) {
      failKernel(err);
      return nullptr;
    }
  }
  k->d_->watched(true);
  static const char* traps[] = {"origin", "x", "y", "z", "sphere"};
  const int maxIter = std::max(1, std::min(500, int(std::ceil(s.iterations - 1e-9))));
  std::string t = "protocol=1\n";
  auto add = [&](const char* key, double v) { t += sfmt("%s=%.17g\n", key, v); };
  add("power", s.power);
  add("iterations", s.iterations);
  add("max_steps", maxIter);
  add("bailout", s.bailout);
  add("theta_phase", s.thetaPhase);
  add("phi_phase", s.phiPhase);
  add("julia_mix", s.juliaMix);
  add("julia_x", s.jx);
  add("julia_y", s.jy);
  add("julia_z", s.jz);
  t += std::string("formula=") + (s.formula == Formula::Standard ? "standard" : "latitude") + "\n";
  t += std::string("trap=") + traps[int(s.trap)] + "\n";
  add("trap_radius", s.trapRadius);
  for (const KernelInput& in : gInputs) {
    const auto names = in.parts();
    for (size_t i = 0; i < names.size(); i++) {
      const auto set = std::find_if(s.inputs.begin(), s.inputs.end(), [&](const auto& v) { return v.first == names[i]; });
      add(names[i].c_str(), in.given(set == s.inputs.end() ? in.value[i] : set->second));
    }
  }
  std::string msg = "S";
  uint32_t n = uint32_t(t.size());
  msg.append(reinterpret_cast<const char*>(&n), 4);
  msg += t;
  qv::Process& p = *k->d_->proc;
  std::string reply;
  if (!p.write(msg.data(), msg.size()) || !p.readExact(&n, 4) || n > (1u << 20) || (reply.resize(n), !p.readExact(reply.data(), n))) {
    k->d_->bad = true;
    failKernel("The formula " + gName + " stopped before answering. A formula has to end with run(...), like the included ones.");
    return nullptr;
  }
  std::stringstream ss(reply);
  for (std::string line; std::getline(ss, line);) {
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = line.substr(0, eq), val = line.substr(eq + 1);
    double v;
    if (key == "error") {
      failKernel("Kernel: " + val);
      return nullptr;
    }
    if (key == "degree" && parseNumber(val, v) && v >= 1) degree = v;
  }
  return k;
}

KernelClient::~KernelClient() {
  if (!d_ || !d_->proc || d_->bad) return;
  std::lock_guard<std::mutex> l(gMutex);
  d_->watched(false);
  if (gError.empty() && !gCommand.empty()) gIdle.push_back(std::move(d_->proc));
}

// Sends points and reads the results, both as plain binary numbers.
bool KernelClient::eval(const double* x, const double* y, const double* z, int n, double* step, double* radius, double* derivative, double* trap) {
  if (d_->bad) return false;
  const size_t c = size_t(n);
  std::vector<double>& b = d_->buf;
  b.resize(1 + c * 4);
  char* head = reinterpret_cast<char*>(b.data()) + 3;  // so that the numbers stay aligned
  head[0] = 'E';
  const uint32_t u = uint32_t(n);
  std::memcpy(head + 1, &u, 4);
  std::memcpy(&b[1], x, c * 8);
  std::memcpy(&b[1 + c], y, c * 8);
  std::memcpy(&b[1 + 2 * c], z, c * 8);
  if (!d_->proc->write(head, 5 + c * 24) || !d_->proc->readExact(&b[1], c * 32)) {
    d_->bad = true;
    failKernel("The formula " + gName + " stopped while computing.");
    return false;
  }
  std::memcpy(step, &b[1], c * 8);
  std::memcpy(radius, &b[1 + c], c * 8);
  std::memcpy(derivative, &b[1 + 2 * c], c * 8);
  std::memcpy(trap, &b[1 + 3 * c], c * 8);
  return true;
}

}  // namespace mb
