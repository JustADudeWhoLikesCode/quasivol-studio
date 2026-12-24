#include "kernel.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <mutex>
#include <sstream>
#include <utility>
#include <vector>

#include "../platform/platform.h"
#include "common.h"
#include "fractal.h"

namespace mb {

namespace {
std::mutex gMutex;
std::vector<std::string> gCommand;                  // how to start the kernel; empty: built in
std::vector<std::unique_ptr<qv::Process>> gIdle;    // started and waiting
std::string gError;

void failKernel(const std::string& what) {
  std::lock_guard<std::mutex> l(gMutex);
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
std::string firstMistake(const std::string& said, const std::string& source) {
  const size_t at = said.find(": error: ");
  if (at == std::string::npos) return " didn't compile:";
  const std::string what = said.substr(at + 9, said.find_first_of("\r\n", at) - at - 9);
  // before it: FILE:LINE:COLUMN
  const size_t c = said.rfind(':', at - 1), l = c == std::string::npos || c == 0 ? c : said.rfind(':', c - 1);
  const int line = l == std::string::npos ? 0 : std::atoi(said.c_str() + l + 1);
  if (line < 1) return " didn't compile: " + what;
  size_t from = 0;
  for (int i = 1; i < line && from != std::string::npos; i++) from = source.find('\n', from) == std::string::npos ? std::string::npos : source.find('\n', from) + 1;
  std::string text = from == std::string::npos ? "" : source.substr(from, source.find_first_of("\r\n", from) - from);
  text.erase(0, std::min(text.find_first_not_of(" \t"), text.size()));
  return " has a mistake in line " + std::to_string(line) + ": " + what + (text.empty() ? "" : "\n" + text);
}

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
    err = lean ? "Lean isn't installed, or can't be found. Install it from https://lean-lang.org/install, or set its path under Fractal > Advanced."
               : "No C++ compiler was found for the custom kernel. Install clang or g++, or set its path under Fractal > Advanced.";
    return false;
  }
  const std::string header = lean ? "" : qv::readText(qv::resource("kernels/cpp/quasivol_kernel.h"));
  const std::string dir = qv::joinPath(qv::dataDir(), "kernels/" + hashOf(text + header + tool));
  exe = qv::joinPath(dir, std::string("kernel") + (std::string(qv::kSystem) == "windows" ? ".exe" : ""));
  if (qv::exists(exe)) return true;
  qv::makeDirs(dir);
  std::string out;
  int code;
  const std::string built = exe + ".new";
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
    err = "The formula " + qv::fileName(source) + firstMistake(out, text) + "\n\n" + (out.size() > 4000 ? out.substr(0, 4000) + "\n..." : out);
    return false;
  }
  return true;
}
}  // namespace

bool prepareKernel(const KernelChoice& c, std::string& description, std::string& err) {
  std::lock_guard<std::mutex> l(gMutex);
  gCommand.clear();
  gIdle.clear();
  gError.clear();
  description = "C++ (built in)";
  if (c.builtIn()) return true;
  const char* shipped = c.language == "python" ? "kernels/python/mandelbulb.py" : c.language == "lean" ? "kernels/lean/Mandelbulb.lean" : "kernels/cpp/mandelbulb.cpp";
  const std::string file = c.file.empty() ? qv::resource(shipped) : qv::absolutePath(qv::expandHome(c.file));
  if (!qv::exists(file)) {
    err = "The formula " + file + " doesn't exist.";
    return false;
  }
  if (c.language == "python") {
    const std::string py = firstOf(c.tool, "QUASIVOL_PYTHON", {"python3", "python", "py"});
    if (py.empty()) {
      err = "Python isn't installed, or can't be found. Install it from https://www.python.org, or set its path under Fractal > Advanced.";
      return false;
    }
    // The helper module is found from any folder, and nothing is written next to it.
    const std::string old = qv::env("PYTHONPATH");
    qv::setEnv("PYTHONPATH", qv::resource("kernels/python") + (old.empty() ? "" : std::string(1, qv::kPathListSeparator) + old));
    qv::setEnv("PYTHONDONTWRITEBYTECODE", "1");
    gCommand = {py, "-u", file};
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
};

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
    o.pipeIn = o.pipeOut = true;
    o.cwd = qv::parentPath(gCommand.back());
    std::string err;
    k->d_->proc = qv::Process::start(gCommand, o, err);
    if (!k->d_->proc) {
      failKernel(err);
      return nullptr;
    }
  }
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
  std::string msg = "S";
  uint32_t n = uint32_t(t.size());
  msg.append(reinterpret_cast<const char*>(&n), 4);
  msg += t;
  qv::Process& p = *k->d_->proc;
  std::string reply;
  if (!p.write(msg.data(), msg.size()) || !p.readExact(&n, 4) || n > (1u << 20) || (reply.resize(n), !p.readExact(reply.data(), n))) {
    k->d_->bad = true;
    failKernel("The formula " + qv::fileName(gCommand.back()) + " stopped before answering.");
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
  if (gError.empty() && !gCommand.empty()) gIdle.push_back(std::move(d_->proc));
}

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
    failKernel("The formula " + qv::fileName(gCommand.back()) + " stopped while computing.");
    return false;
  }
  std::memcpy(step, &b[1], c * 8);
  std::memcpy(radius, &b[1 + c], c * 8);
  std::memcpy(derivative, &b[1 + 2 * c], c * 8);
  std::memcpy(trap, &b[1 + 3 * c], c * 8);
  return true;
}

}  // namespace mb
