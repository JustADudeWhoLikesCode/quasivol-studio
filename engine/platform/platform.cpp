// macOS, Linux and Windows versions of files, folders, child programs, file windows and finding
// installed programs.
#include "platform.h"

#include "posix.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <sys/sysctl.h>
#endif
#ifdef _WIN32
#include <dbghelp.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#else
#include <dlfcn.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/resource.h>
#include <sys/syscall.h>
#endif
extern char** environ;
#endif

namespace fs = std::filesystem;

namespace qv {

namespace {
fs::path P(const std::string& s) { return fs::path(reinterpret_cast<const char8_t*>(s.c_str())); }
std::string S(const fs::path& p) {
  const auto u = p.generic_u8string();
  return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}
}  // namespace

#ifdef _WIN32
// Windows: says where the program stopped, instead of ending without a word.
static LONG WINAPI crashed(EXCEPTION_POINTERS* e) {
  const EXCEPTION_RECORD& r = *e->ExceptionRecord;
  const HANDLE self = GetCurrentProcess();
  std::fprintf(stderr, "\nQuasiVol Studio stopped because of a mistake in the program (%08lx, address %p).\n", r.ExceptionCode,
               reinterpret_cast<void*>(r.NumberParameters > 1 ? r.ExceptionInformation[1] : 0));
  SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
  SymInitialize(self, nullptr, TRUE);
  CONTEXT c = *e->ContextRecord;
  STACKFRAME64 f{};
  DWORD machine = IMAGE_FILE_MACHINE_AMD64;
#ifdef _M_ARM64
  machine = IMAGE_FILE_MACHINE_ARM64;
  f.AddrPC.Offset = c.Pc, f.AddrFrame.Offset = c.Fp, f.AddrStack.Offset = c.Sp;
#else
  f.AddrPC.Offset = c.Rip, f.AddrFrame.Offset = c.Rbp, f.AddrStack.Offset = c.Rsp;
#endif
  f.AddrPC.Mode = f.AddrFrame.Mode = f.AddrStack.Mode = AddrModeFlat;
  for (int i = 0; i < 24 && StackWalk64(machine, self, GetCurrentThread(), &f, &c, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) && f.AddrPC.Offset; i++) {
    alignas(SYMBOL_INFO) char room[sizeof(SYMBOL_INFO) + 512]{};
    SYMBOL_INFO* s = reinterpret_cast<SYMBOL_INFO*>(room);
    s->SizeOfStruct = sizeof(SYMBOL_INFO), s->MaxNameLen = 511;
    DWORD64 off = 0;
    DWORD column = 0;
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof line;
    const bool named = SymFromAddr(self, f.AddrPC.Offset, &off, s), placed = SymGetLineFromAddr64(self, f.AddrPC.Offset, &column, &line);
    std::fprintf(stderr, "  %2d  +%llx  %.200s  %s:%lu\n", i, static_cast<unsigned long long>(f.AddrPC.Offset - SymGetModuleBase64(self, f.AddrPC.Offset)), named ? s->Name : "", placed ? line.FileName : "", placed ? line.LineNumber : 0);
  }
  std::fflush(stderr);
  return EXCEPTION_EXECUTE_HANDLER;
}
void reportCrashes() {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  SetUnhandledExceptionFilter(crashed);
}
#else
void reportCrashes() {}  // these systems keep a report of their own
#endif

void setEnv(const char* name, const std::string& value) {
#ifdef _WIN32
  _wputenv_s(P(name).c_str(), P(value).c_str());
#else
  setenv(name, value.c_str(), 1);
#endif
}
std::string env(const char* name) {
#ifdef _WIN32
  wchar_t w[256], v[32768];
  if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, w, 256)) return {};
  const DWORD n = GetEnvironmentVariableW(w, v, 32768);
  return n && n < 32768 ? S(fs::path(v)) : std::string();
#else
  const char* v = std::getenv(name);
  return v ? v : "";
#endif
}

// ------------------------------------------------------------------ places

// Where this program is, to find its other files.
std::string executablePath() {
#ifdef __APPLE__
  char buf[4096];
  uint32_t n = sizeof buf;
  if (_NSGetExecutablePath(buf, &n) != 0) return {};
  std::error_code ec;
  const auto p = fs::canonical(buf, ec);
  return ec ? std::string(buf) : S(p);
#elif defined(_WIN32)
  wchar_t buf[32768];
  const DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
  return S(fs::path(std::wstring(buf, n)));
#else
  std::error_code ec;
  return S(fs::read_symlink("/proc/self/exe", ec));
#endif
}

std::string resourceDir() {
  static const std::string dir = [] {
    if (const std::string e = env("QUASIVOL_RESOURCES"); !e.empty()) return e;
    const std::string bin = parentPath(executablePath());
    // Next to the program, inside a Mac app, in an install prefix, or the source folder.
    for (const char* r : {".", "../Resources", "../share/quasivol-studio", "..", "../..", "../../.."}) {
      const std::string d = joinPath(bin, r);
      if (exists(joinPath(d, "ui/index.html"))) return absolutePath(d);
    }
    return bin;
  }();
  return dir;
}
std::string resource(const std::string& r) { return joinPath(resourceDir(), r); }

static std::string homeDir() {
#ifdef _WIN32
  return env("USERPROFILE");
#else
  return env("HOME");
#endif
}

// The folder for settings and rescue copies, where each system wants it.
std::string dataDir() {
  std::string d = env("QUASIVOL_DATA");
  if (d.empty()) {
#ifdef __APPLE__
    d = homeDir() + "/Library/Application Support/QuasiVol Studio";
#elif defined(_WIN32)
    d = joinPath(env("LOCALAPPDATA"), "QuasiVol Studio");
#else
    const std::string x = env("XDG_DATA_HOME");
    d = joinPath(x.empty() ? homeDir() + "/.local/share" : x, "quasivol-studio");
#endif
  }
  makeDirs(d);
  return d;
}

std::string documentsDir() {
#ifdef _WIN32
  PWSTR w = nullptr;
  std::string r;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &w))) r = S(fs::path(w));
  CoTaskMemFree(w);
  if (!r.empty()) return r;
#endif
  const std::string d = homeDir() + "/Documents";
  return isDir(d) ? d : homeDir();
}

std::string tempDir() {
  std::error_code ec;
  const auto p = fs::temp_directory_path(ec);
  return ec ? "/tmp" : S(p);
}

// ------------------------------------------------------------------ paths

std::string joinPath(const std::string& a, const std::string& b) { return a.empty() ? b : S(P(a) / P(b)); }
std::string parentPath(const std::string& p) {
  const std::string r = S(P(p).parent_path());
  return r.empty() ? "." : r;
}
std::string fileName(const std::string& p) { return S(P(p).filename()); }
std::string fileStem(const std::string& p) { return S(P(p).stem()); }
std::string fileExt(const std::string& p) {
  std::string e = S(P(p).extension());
  if (!e.empty()) e.erase(0, 1);
  for (char& c : e) c = char(std::tolower(static_cast<unsigned char>(c)));
  return e;
}
bool isAbsolute(const std::string& p) { return P(p).is_absolute(); }
std::string absolutePath(const std::string& p) {
  std::error_code ec;
  const auto a = fs::absolute(P(p), ec);
  return ec ? p : S(a.lexically_normal());
}
std::string expandHome(const std::string& p) {
  if (p == "~") return homeDir();
  return p.size() > 1 && p[0] == '~' && (p[1] == '/' || p[1] == '\\') ? homeDir() + p.substr(1) : p;
}
std::string relativeTo(const std::string& p, const std::string& base) {
  const auto r = P(p).lexically_normal().lexically_relative(P(base).lexically_normal());
  return r.empty() ? p : S(r);
}
bool exists(const std::string& p) {
  std::error_code ec;
  return fs::exists(P(p), ec);
}
bool isDir(const std::string& p) {
  std::error_code ec;
  return fs::is_directory(P(p), ec);
}
bool isInside(const std::string& p, const std::string& folder) {
  if (p.empty() || folder.empty()) return false;
  std::error_code a, b;
  const fs::path in = fs::weakly_canonical(P(folder), a), at = fs::weakly_canonical(P(p), b);
  if (a || b) return false;
  auto i = at.begin();
  for (const auto& part : in) {
    if (part.empty()) continue;
    if (i == at.end() || *i != part) return false;
    ++i;
  }
  return i != at.end();
}
uint64_t fileSize(const std::string& p) {
  std::error_code ec;
  const auto n = fs::file_size(P(p), ec);
  return ec ? 0 : uint64_t(n);
}
bool makeDirs(const std::string& p) {
  std::error_code ec;
  fs::create_directories(P(p), ec);
  return isDir(p);
}
bool removeFile(const std::string& p) {
  std::error_code ec;
  return fs::remove(P(p), ec);
}
bool replaceFile(const std::string& from, const std::string& to) {
  std::error_code ec;
  fs::rename(P(from), P(to), ec);
  return !ec;
}
std::string readText(const std::string& p, bool* ok) {
  std::ifstream f(P(p), std::ios::binary);
  std::ostringstream s;
  if (f) s << f.rdbuf();
  if (ok) *ok = bool(f);
  return s.str();
}
bool writeText(const std::string& p, const std::string& text) {
  const std::string tmp = p + ".part";
  {
    std::ofstream f(P(tmp), std::ios::binary | std::ios::trunc);
    f << text;
    f.flush();
    if (!f) return false;
  }
  return replaceFile(tmp, p);
}

// ------------------------------------------------------------------ memory

int cpuCount() { return int(std::max(1u, std::thread::hardware_concurrency())); }

#ifdef _WIN32
size_t pageSize() { return 65536; }
void* allocPages(size_t n) { return VirtualAlloc(nullptr, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); }
void trimPages(void* p, size_t total, size_t keep) {
  if (keep < total) VirtualFree(static_cast<char*>(p) + keep, total - keep, MEM_DECOMMIT);
}
void freePages(void* p, size_t) {
  if (p) VirtualFree(p, 0, MEM_RELEASE);
}
uint64_t processMemory() {
  PROCESS_MEMORY_COUNTERS c{};
  return GetProcessMemoryInfo(GetCurrentProcess(), &c, sizeof c) ? c.WorkingSetSize : 0;
}
static MEMORYSTATUSEX memoryStatus() {
  MEMORYSTATUSEX m{};
  m.dwLength = sizeof m;
  GlobalMemoryStatusEx(&m);
  return m;
}
uint64_t availableMemory() { return memoryStatus().ullAvailPhys; }
uint64_t totalMemory() { return memoryStatus().ullTotalPhys; }
void preferFastCores() {}
#else
size_t pageSize() { return size_t(std::max(16384L, sysconf(_SC_PAGESIZE))); }
void* allocPages(size_t n) {
  int flags = MAP_ANON | MAP_PRIVATE;
#ifdef MAP_NORESERVE
  flags |= MAP_NORESERVE;
#endif
  void* p = mmap(nullptr, n, PROT_READ | PROT_WRITE, flags, -1, 0);
  return p == MAP_FAILED ? nullptr : p;
}
void trimPages(void* p, size_t total, size_t keep) {
  if (keep < total) munmap(static_cast<char*>(p) + keep, total - keep);
}
void freePages(void* p, size_t n) {
  if (p) munmap(p, n);
}
#ifdef __APPLE__
uint64_t processMemory() {
  task_vm_info_data_t i;
  mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
  return task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&i), &n) == KERN_SUCCESS ? i.phys_footprint : 0;
}
uint64_t availableMemory() {
  vm_statistics64_data_t s;
  mach_msg_type_number_t n = HOST_VM_INFO64_COUNT;
  if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&s), &n) != KERN_SUCCESS) return 0;
  return (uint64_t(s.free_count) + s.inactive_count + s.purgeable_count) * vm_kernel_page_size;
}
uint64_t totalMemory() {
  uint64_t m = 0;
  size_t n = sizeof m;
  return sysctlbyname("hw.memsize", &m, &n, nullptr, 0) == 0 ? m : 0;
}
void preferFastCores() { pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0); }
#else
static uint64_t procValue(const char* file, const char* key) {
  std::ifstream f(file);
  std::string line;
  while (std::getline(f, line))
    if (line.rfind(key, 0) == 0) return std::strtoull(line.c_str() + std::strlen(key), nullptr, 10) * 1024;
  return 0;
}
uint64_t processMemory() { return procValue("/proc/self/status", "VmRSS:"); }
uint64_t availableMemory() { return procValue("/proc/meminfo", "MemAvailable:"); }
uint64_t totalMemory() { return procValue("/proc/meminfo", "MemTotal:"); }
void preferFastCores() {}
#endif
#endif

static thread_local bool gGivesWay = false;
bool givesWay() { return gGivesWay; }
// macOS needs nothing here: it puts the program in front first by itself.
void giveWay() {
  gGivesWay = true;
#if defined(_WIN32)
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__linux__)
  setpriority(PRIO_PROCESS, id_t(syscall(SYS_gettid)), 5);
#endif
}

// The computer doesn't go to sleep during a long bake or render.
bool keepAwake(const std::string& why) {
#if defined(_WIN32)
  return SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED) != 0;
#elif defined(__APPLE__)
  IOPMAssertionID id = 0;
  CFStringRef s = CFStringCreateWithCString(nullptr, why.c_str(), kCFStringEncodingUTF8);
  const bool ok = IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleSystemSleep, kIOPMAssertionLevelOn, s, &id) == kIOReturnSuccess;
  CFRelease(s);
  return ok;
#else
  // The helper ends by itself when this program does, however that happens.
  static std::unique_ptr<Process> helper;
  if (findProgram("systemd-inhibit").empty()) return false;
  std::string err;
  helper = Process::start({"systemd-inhibit", "--what=idle:sleep", "--who=QuasiVol Studio", "--why=" + why, "tail", "--pid=" + std::to_string(getpid()), "-f", "/dev/null"}, {}, err);
  return helper != nullptr;
#endif
}

// ------------------------------------------------------------------ mapped files

#ifdef _WIN32
std::shared_ptr<MappedFile> MappedFile::open(const std::string& path, std::string& err) {
  auto m = std::shared_ptr<MappedFile>(new MappedFile);
  HANDLE f = CreateFileW(P(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  LARGE_INTEGER n{};
  if (f == INVALID_HANDLE_VALUE || !GetFileSizeEx(f, &n) || n.QuadPart == 0) {
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    err = "Can't open " + fileName(path) + ".";
    return nullptr;
  }
  HANDLE h = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
  CloseHandle(f);
  m->data = h ? static_cast<const uint8_t*>(MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0)) : nullptr;
  if (h) CloseHandle(h);
  if (!m->data) {
    err = "Can't read " + fileName(path) + ".";
    return nullptr;
  }
  m->size = size_t(n.QuadPart);
  return m;
}
MappedFile::~MappedFile() {
  if (data) UnmapViewOfFile(data);
}
void* loadLibrary(const std::string& path) { return LoadLibraryExW(P(path).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH); }
void* librarySymbol(void* lib, const char* name) { return reinterpret_cast<void*>(GetProcAddress(HMODULE(lib), name)); }
#else
std::shared_ptr<MappedFile> MappedFile::open(const std::string& path, std::string& err) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  struct stat st {};
  if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0) {
    err = "Can't open " + fileName(path) + (fd < 0 ? std::string(": ") + std::strerror(errno) : std::string(": it is empty or not a file"));
    if (fd >= 0) close(fd);
    return nullptr;
  }
  void* p = mmap(nullptr, size_t(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (p == MAP_FAILED) {
    err = "Can't read " + fileName(path) + ": " + std::strerror(errno);
    return nullptr;
  }
  auto m = std::shared_ptr<MappedFile>(new MappedFile);
  m->data = static_cast<const uint8_t*>(p);
  m->size = size_t(st.st_size);
  return m;
}
MappedFile::~MappedFile() {
  if (data) munmap(const_cast<uint8_t*>(data), size);
}
void* loadLibrary(const std::string& path) { return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL); }
void* librarySymbol(void* lib, const char* name) { return dlsym(lib, name); }
#endif

// ------------------------------------------------------------------ processes

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string findProgram(const std::string& name) {
  if (name.empty()) return {};
  if (name.find('/') != std::string::npos || isAbsolute(name)) return exists(name) ? name : "";
#ifdef _WIN32
  const char sep = ';';
  const std::vector<std::string> tails = fileExt(name).empty() ? std::vector<std::string>{".exe", ".cmd", ".bat"} : std::vector<std::string>{""};
#else
  const char sep = ':';
  const std::vector<std::string> tails{""};
#endif
  std::string path = env("PATH");
#ifndef _WIN32
  // Apps started from a desktop get a short PATH, so add the usual places.
  path += ":/usr/local/bin:/opt/homebrew/bin:/usr/bin:/bin:" + homeDir() + "/.elan/bin:" + homeDir() + "/.local/bin";
#endif
  std::stringstream ss(path);
  std::string dir;
  while (std::getline(ss, dir, sep)) {
    if (dir.empty()) continue;
    for (const auto& t : tails) {
      const std::string p = joinPath(dir, name + t);
#ifdef _WIN32
      if (exists(p) && !isDir(p)) return p;
#else
      if (access(p.c_str(), X_OK) == 0 && !isDir(p)) return p;
#endif
    }
  }
  return {};
}

#ifdef _WIN32
struct Process::Impl {
  HANDLE proc = nullptr, in = nullptr, out = nullptr;
  DWORD pid = 0;
  std::vector<HANDLE> stops;
};
static std::wstring quoteArg(const std::wstring& a) {
  if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
  std::wstring r = L"\"";
  size_t slashes = 0;
  for (wchar_t c : a) {
    if (c == L'\\') { slashes++; continue; }
    r.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    slashes = 0;
    r += c;
  }
  r.append(slashes * 2, L'\\');
  return r + L"\"";
}
std::unique_ptr<Process> Process::start(const std::vector<std::string>& argv, const Options& o, std::string& err) {
  std::wstring cmd;
  for (const auto& a : argv) cmd += (cmd.empty() ? L"" : L" ") + quoteArg(P(a).wstring());
  // Arguments that aren't paths keep their slashes; only the program needs native ones.
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr;
  if (o.pipeIn && CreatePipe(&inR, &inW, &sa, 1 << 20)) SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
  if (o.pipeOut && CreatePipe(&outR, &outW, &sa, 1 << 20)) SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW si{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = o.pipeIn ? inR : GetStdHandle(STD_INPUT_HANDLE);
  si.hStdOutput = o.pipeOut ? outW : GetStdHandle(STD_OUTPUT_HANDLE);
  si.hStdError = o.mergeErr ? outW : GetStdHandle(STD_ERROR_HANDLE);
  PROCESS_INFORMATION pi{};
  const std::wstring cwd = P(o.cwd).wstring();
  const DWORD flags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | (o.lowPriority ? BELOW_NORMAL_PRIORITY_CLASS : 0);
  const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, flags, nullptr, o.cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
  if (inR) CloseHandle(inR);
  if (outW) CloseHandle(outW);
  if (!ok) {
    if (inW) CloseHandle(inW);
    if (outR) CloseHandle(outR);
    err = "Can't start " + fileName(argv[0]) + ".";
    return nullptr;
  }
  CloseHandle(pi.hThread);
  if (o.tied) {
    // Windows closes the job with this program, and then ends what is in it.
    static const HANDLE job = [] {
      const HANDLE j = CreateJobObjectW(nullptr, nullptr);
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION l{};
      l.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      if (j) SetInformationJobObject(j, JobObjectExtendedLimitInformation, &l, sizeof l);
      return j;
    }();
    if (job) AssignProcessToJobObject(job, pi.hProcess);
  }
  auto p = std::unique_ptr<Process>(new Process);
  p->d_ = std::make_unique<Impl>();
  p->d_->proc = pi.hProcess, p->d_->pid = pi.dwProcessId, p->d_->in = inW, p->d_->out = outR;
  return p;
}
Process::~Process() {
  if (!d_) return;
  if (running()) kill();
  closeInput();
  if (d_->out) CloseHandle(d_->out);
  if (d_->proc) CloseHandle(d_->proc);
  for (HANDLE e : d_->stops) CloseHandle(e);
}
bool Process::write(const void* p, size_t n) {
  const char* c = static_cast<const char*>(p);
  while (n) {
    DWORD w = 0;
    if (!d_->in || !WriteFile(d_->in, c, DWORD(std::min<size_t>(n, 1u << 30)), &w, nullptr)) return false;
    c += w, n -= w;
  }
  return true;
}
long Process::readSome(void* p, size_t n) {
  DWORD r = 0;
  if (!d_->out) return -1;
  if (!ReadFile(d_->out, p, DWORD(std::min<size_t>(n, 1u << 30)), &r, nullptr)) return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;
  return long(r);
}
void Process::closeInput() {
  if (d_->in) CloseHandle(d_->in), d_->in = nullptr;
}
// A process without a window has a console of its own, where Ctrl-Break from here
// doesn't arrive. So it waits for an event with its number in the name.
static HANDLE stopEvent(DWORD pid) { return CreateEventW(nullptr, FALSE, FALSE, (L"Local\\quasivol-stop-" + std::to_wstring(pid)).c_str()); }
void Process::interrupt() {
  if (HANDLE e = stopEvent(d_->pid)) SetEvent(e), d_->stops.push_back(e);  // kept open, or it could vanish before it is seen
}
void onStopRequest(void (*f)(int)) {
  std::signal(SIGINT, f);
  std::signal(SIGTERM, f);
  std::signal(SIGBREAK, f);
  std::thread([f, e = stopEvent(GetCurrentProcessId())] {
    while (e && WaitForSingleObject(e, INFINITE) == WAIT_OBJECT_0) f(SIGBREAK);
  }).detach();
}
void Process::kill() { TerminateProcess(d_->proc, 9); }
bool Process::running() { return WaitForSingleObject(d_->proc, 0) == WAIT_TIMEOUT; }
int Process::wait() {
  WaitForSingleObject(d_->proc, INFINITE);
  DWORD c = 0;
  GetExitCodeProcess(d_->proc, &c);
  return int(c);
}
bool startDetached(const std::vector<std::string>& argv, std::string& err) {
  std::wstring cmd;
  for (const auto& a : argv) cmd += (cmd.empty() ? L"" : L" ") + quoteArg(P(a).wstring());
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  // Out of a job that would end it together with this program, where that is allowed.
  for (const DWORD more : {DWORD(CREATE_BREAKAWAY_FROM_JOB), DWORD(0)}) {
    std::wstring c = cmd;
    if (!CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | more, nullptr, nullptr, &si, &pi)) continue;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
  }
  err = "Can't start " + fileName(argv[0]) + ".";
  return false;
}
bool openTerminal(const std::vector<std::string>& argv, std::string& err) {
  std::wstring cmd;
  for (const auto& a : argv) cmd += (cmd.empty() ? L"" : L" ") + quoteArg(P(a).wstring());
  STARTUPINFOW si{};
  si.cb = sizeof si;
  std::wstring title = L"QuasiVol Studio";
  si.lpTitle = title.data();
  PROCESS_INFORMATION pi{};
  for (const DWORD more : {DWORD(CREATE_BREAKAWAY_FROM_JOB), DWORD(0)}) {
    std::wstring c = cmd;
    if (!CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE | more, nullptr, nullptr, &si, &pi)) continue;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
  }
  err = "Can't open a console window.";
  return false;
}
bool processRuns(long pid) {
  const HANDLE h = pid > 0 ? OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid)) : nullptr;
  if (!h) return false;
  const bool runs = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
  CloseHandle(h);
  return runs;
}
void openInBrowser(const std::string& url) { ShellExecuteW(nullptr, L"open", fs::path(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
void showInFileManager(const std::string& path) {
  std::string out;
  if (isDir(path)) ShellExecuteW(nullptr, L"open", P(path).make_preferred().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  else ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + P(path).make_preferred().wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}
#else
// Between a pipe's making and its mark "not for other programs", another thread could start a program. That one would keep the pipe
// open for as long as it runs, and whoever waits for its end would wait forever. So only one thread at a time makes pipes and starts.
static std::mutex gStarting;
static bool ownPipe(int (&fd)[2]) {
  if (pipe(fd) != 0) return false;
  for (const int f : fd) fcntl(f, F_SETFD, FD_CLOEXEC);
  return true;
}
struct Process::Impl {
  pid_t pid = -1;
  int in = -1, out = -1;
  bool done = false;
  int code = 0;
};
std::unique_ptr<Process> Process::start(const std::vector<std::string>& argv, const Options& o, std::string& err) {
  static std::once_flag once;
  std::call_once(once, [] { signal(SIGPIPE, SIG_IGN); });
  int in[2] = {-1, -1}, out[2] = {-1, -1}, fail[2] = {-1, -1};
  std::vector<char*> args;
  for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);
  std::unique_lock<std::mutex> alone(gStarting);
  if ((o.pipeIn && !ownPipe(in)) || (o.pipeOut && !ownPipe(out)) || !ownPipe(fail)) {
    for (const int fd : {in[0], in[1], out[0], out[1]})
      if (fd >= 0) close(fd);
    err = "Can't create a pipe.";
    return nullptr;
  }
  const pid_t pid = fork();
  if (pid != 0) alone.unlock();
  if (pid == 0) {
    if (o.pipeIn) dup2(in[0], 0), close(in[0]);
    if (o.pipeOut) dup2(out[1], 1);
    if (o.mergeErr) dup2(o.pipeOut ? out[1] : 1, 2);
    if (o.pipeOut) close(out[1]);
    if (!o.cwd.empty() && chdir(o.cwd.c_str()) != 0) _exit(127);
    if (o.lowPriority) (void)!nice(5);
    signal(SIGPIPE, SIG_DFL);
    // In the same group, kill() reaches it too. Ctrl-C is for the program that started it.
    if (o.tied) signal(SIGINT, SIG_IGN);
    else setpgid(0, 0);
    execvp(args[0], args.data());
    const int e = errno;
    (void)!::write(fail[1], &e, sizeof e);
    _exit(127);
  }
  if (in[0] >= 0) close(in[0]);
  if (out[1] >= 0) close(out[1]);
  close(fail[1]);
  int e = 0;
  const bool bad = pid < 0 || ::read(fail[0], &e, sizeof e) > 0;
  close(fail[0]);
  if (bad) {
    if (pid > 0) waitpid(pid, nullptr, 0);
    if (in[1] >= 0) close(in[1]);
    if (out[0] >= 0) close(out[0]);
    err = "Can't start " + fileName(argv[0]) + ": " + std::strerror(e ? e : errno);
    return nullptr;
  }
  auto p = std::unique_ptr<Process>(new Process);
  p->d_ = std::make_unique<Impl>();
  p->d_->pid = pid, p->d_->in = in[1], p->d_->out = out[0];
  return p;
}
Process::~Process() {
  if (!d_) return;
  if (running()) kill();
  wait();
  closeInput();
  if (d_->out >= 0) close(d_->out);
}
bool Process::write(const void* p, size_t n) {
  const char* c = static_cast<const char*>(p);
  while (n) {
    const ssize_t w = d_->in < 0 ? -1 : ::write(d_->in, c, n);
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) return false;
    c += w, n -= size_t(w);
  }
  return true;
}
long Process::readSome(void* p, size_t n) {
  for (;;) {
    const ssize_t r = ::read(d_->out, p, n);
    if (r < 0 && errno == EINTR) continue;
    return long(r);
  }
}
void Process::closeInput() {
  if (d_->in >= 0) close(d_->in), d_->in = -1;
}
void Process::interrupt() {
  if (running()) ::kill(d_->pid, SIGINT);
}
void onStopRequest(void (*f)(int)) {
  std::signal(SIGINT, f);
  std::signal(SIGTERM, f);
}
void Process::kill() {
  if (running()) ::kill(-d_->pid, SIGKILL), ::kill(d_->pid, SIGKILL);
}
bool Process::running() {
  if (d_->done) return false;
  int s = 0;
  const pid_t r = waitpid(d_->pid, &s, WNOHANG);
  if (r == 0) return true;
  d_->done = true;
  d_->code = WIFEXITED(s) ? WEXITSTATUS(s) : 128 + WTERMSIG(s);
  return false;
}
int Process::wait() {
  if (!d_->done) {
    int s = 0;
    while (waitpid(d_->pid, &s, 0) < 0 && errno == EINTR) {}
    d_->done = true;
    d_->code = WIFEXITED(s) ? WEXITSTATUS(s) : 128 + WTERMSIG(s);
  }
  return d_->code;
}
bool startDetached(const std::vector<std::string>& argv, std::string& err) {
  std::vector<char*> args;
  for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);
  int fail[2];
  std::unique_lock<std::mutex> alone(gStarting);
  if (!ownPipe(fail)) return err = std::strerror(errno), false;
  const int most = int(std::min<long>(sysconf(_SC_OPEN_MAX), 4096));
  const pid_t pid = fork();
  if (pid == 0) {
    // A session of its own, and a child in it that belongs to nobody here.
    setsid();
    if (const pid_t child = fork(); child != 0) _exit(child < 0 ? 1 : 0);
    const int none = open("/dev/null", O_RDWR);
    for (int fd = 0; fd < 3; fd++) dup2(none, fd);
    for (int fd = 3; fd < most; fd++)
      if (fd != fail[1]) close(fd);
    signal(SIGPIPE, SIG_DFL), signal(SIGINT, SIG_DFL), signal(SIGTERM, SIG_DFL);
    execvp(args[0], args.data());
    const int e = errno;
    (void)!::write(fail[1], &e, sizeof e);
    _exit(127);
  }
  close(fail[1]);
  int e = 0, status = 0;
  const bool bad = pid < 0 || ::read(fail[0], &e, sizeof e) > 0;
  close(fail[0]);
  if (pid > 0) waitpid(pid, &status, 0);
  if (bad || status != 0) err = "Can't start " + fileName(argv[0]) + ": " + std::strerror(e ? e : errno);
  return !bad && status == 0;
}
bool openTerminal(const std::vector<std::string>& argv, std::string& err) {
#ifdef __APPLE__
  // Terminal, or whichever program opens .command files on this Mac.
  std::string text = "#!/bin/sh\nclear\nexec";
  for (const std::string& a : argv) {
    text += " '";
    for (const char c : a) text += c == '\'' ? std::string("'\\''") : std::string(1, c);
    text += "'";
  }
  const std::string file = joinPath(dataDir(), "work/QuasiVol Studio.command");
  makeDirs(parentPath(file));
  if (!writeText(file, text + "\n") || chmod(file.c_str(), 0700) != 0) return err = "Can't write to " + dataDir(), false;
  std::string said;
  if (runCommand({"/usr/bin/open", file}, said) != 0) return err = said, false;
  return true;
#else
  if (env("DISPLAY").empty() && env("WAYLAND_DISPLAY").empty()) return err = "there is no desktop", false;
  // Each has its own way to be told what to run.
  static const std::vector<std::vector<std::string>> all = {{"x-terminal-emulator", "-e"}, {"gnome-terminal", "--"}, {"mate-terminal", "-x"}, {"xfce4-terminal", "-x"}, {"konsole", "-e"}, {"kgx", "--"}, {"ptyxis", "--"}, {"tilix", "-e"},
    {"kitty"}, {"alacritty", "-e"}, {"foot"}, {"wezterm", "start", "--"}, {"lxterminal", "-e"}, {"xterm", "-e"}};
  for (const auto& t : all) {
    const std::string program = findProgram(t[0]);
    if (program.empty()) continue;
    std::vector<std::string> a{program};
    a.insert(a.end(), t.begin() + 1, t.end());
    a.insert(a.end(), argv.begin(), argv.end());
    if (startDetached(a, err)) return true;
  }
  if (err.empty()) err = "no terminal program was found";
  return false;
#endif
}
bool processRuns(long pid) { return pid > 0 && (::kill(pid_t(pid), 0) == 0 || errno == EPERM); }
static void launch(const std::vector<std::string>& argv) {
  std::string out;
  std::thread([argv] { std::string o; runCommand(argv, o); }).detach();
}
#ifdef __APPLE__
void openInBrowser(const std::string& url) { launch({"/usr/bin/open", url}); }
void showInFileManager(const std::string& p) {
  if (isDir(p)) launch({"/usr/bin/open", p});
  else launch({"/usr/bin/open", "-R", p});
}
#else
void openInBrowser(const std::string& url) { launch({"xdg-open", url}); }
void showInFileManager(const std::string& p) { launch({"xdg-open", isDir(p) ? p : parentPath(p)}); }
#endif
#endif

std::unique_ptr<Process> openWindow(const std::string& url, const std::string& profile) {
  std::string program = env("QUASIVOL_WINDOW");  // another browser of this family
#ifdef _WIN32
  for (const char* place : {"ProgramFiles(x86)", "ProgramFiles", "LOCALAPPDATA"})
    for (const char* name : {"Microsoft/Edge/Application/msedge.exe", "Google/Chrome/Application/chrome.exe"})
      if (const std::string p = env(place).empty() ? "" : joinPath(env(place), name); program.empty() && !p.empty() && exists(p)) program = p;
#elif !defined(__APPLE__)
  for (const char* name : {"google-chrome-stable", "google-chrome", "chromium", "chromium-browser", "microsoft-edge-stable", "microsoft-edge", "brave-browser"})
    if (program.empty()) program = findProgram(name);
#endif
  if (program.empty()) return nullptr;
  std::string err;
  // It shows only this page, so nothing of the browser's own needs the internet.
  return Process::start({program, "--app=" + url, "--user-data-dir=" + profile, "--window-size=1440,900", "--class=quasivol-studio", "--no-first-run", "--no-default-browser-check", "--disable-sync",
                         "--disable-extensions", "--disable-default-apps", "--disable-background-networking", "--disable-component-update", "--disable-features=Translate"},
                        {}, err);
}

bool Process::readExact(void* p, size_t n) {
  char* c = static_cast<char*>(p);
  while (n) {
    const long r = readSome(c, n);
    if (r <= 0) return false;
    c += r, n -= size_t(r);
  }
  return true;
}

// Waits for a program and collects what it says.
int runCommand(const std::vector<std::string>& argv, std::string& output, const std::string& cwd) {
  Process::Options o;
  o.pipeOut = o.mergeErr = true;
  o.cwd = cwd;
  std::string err;
  auto p = Process::start(argv, o, err);
  if (!p) {
    output = err;
    return 127;
  }
  char buf[65536];
  for (long r; (r = p->readSome(buf, sizeof buf)) > 0;) output.append(buf, size_t(r));
  return p->wait();
}

// ------------------------------------------------------------------ file windows

// The system's own window to choose a file. On Linux through zenity or kdialog.
bool pickPath(const PickRequest& r, std::string& path, bool& cancelled) {
  cancelled = false;
  if (std::getenv("QUASIVOL_NO_FILE_WINDOWS")) return false;  // the page shows its own; for tests
  std::string start = expandHome(r.start);
  while (!start.empty() && !isDir(start) && parentPath(start) != start) start = parentPath(start);
  if (start.empty() || start == ".") start = documentsDir();
  std::string out;
  int code = 1;
#ifdef __APPLE__
  // The Mac app has its own window; this serves the page opened in a browser.
  auto quote = [](const std::string& s) {
    std::string q = "\"";
    for (char c : s) q += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
    return q + "\"";
  };
  std::string types;
  for (const auto& t : r.types) types += (types.empty() ? "" : ", ") + quote(t);
  std::string s = "tell application \"System Events\"\nactivate\nset f to ";
  if (r.mode == "folder") s += "choose folder with prompt " + quote(r.title);
  else if (r.mode == "save") s += "choose file name with prompt " + quote(r.title) + " default name " + quote(r.name);
  else s += "choose file with prompt " + quote(r.title) + (types.empty() ? "" : " of type {" + types + "}");
  s += " default location POSIX file " + quote(start) + "\nend tell\nPOSIX path of f";
  if (r.mode == "save") {
    // "choose file name" opens as a small window with only the recent folders. This one shows them all.
    s = "ObjC.import('Cocoa'); const d = $.NSUserDefaults.standardUserDefaults; for (const k of ['', '2']) d.setBoolForKey(true, 'NSNavPanelExpandedStateForSaveMode' + k);"
        "const a = $.NSApplication.sharedApplication; a.setActivationPolicy($.NSApplicationActivationPolicyAccessory); a.activateIgnoringOtherApps(true);"
        "const p = $.NSSavePanel.savePanel; p.message = " + quote(r.title) + "; p.nameFieldStringValue = " + quote(r.name) + "; p.directoryURL = $.NSURL.fileURLWithPath(" + quote(start) + ");"
        "p.level = $.NSFloatingWindowLevel; if (p.runModal != $.NSModalResponseOK) throw new Error('-128'); p.URL.path.js";
    code = runCommand({"/usr/bin/osascript", "-l", "JavaScript", "-e", s}, out);
  } else {
    code = runCommand({"/usr/bin/osascript", "-e", s}, out);
  }
#elif defined(_WIN32)
  auto quote = [](const std::string& s) {
    std::string q = "'";
    for (char c : s) q += c == '\'' ? std::string("''") : std::string(1, c);
    return q + "'";
  };
  std::string pattern;
  for (const auto& t : r.types) pattern += (pattern.empty() ? "*." : ";*.") + t;
  std::string s = "[Console]::OutputEncoding=[Text.Encoding]::UTF8;Add-Type -AssemblyName System.Windows.Forms;"
                  "$o=New-Object Windows.Forms.Form -Property @{TopMost=$true};";
  if (r.mode == "folder")
    s += "$d=New-Object Windows.Forms.FolderBrowserDialog;$d.Description=" + quote(r.title) + ";$d.SelectedPath=" + quote(start) +
         ";if($d.ShowDialog($o) -eq 'OK'){$d.SelectedPath}else{exit 1}";
  else
    s += std::string("$d=New-Object Windows.Forms.") + (r.mode == "save" ? "SaveFileDialog" : "OpenFileDialog") + ";$d.Title=" + quote(r.title) +
         ";$d.InitialDirectory=" + quote(start) + ";$d.FileName=" + quote(r.name) +
         (pattern.empty() ? "" : ";$d.Filter=" + quote(pattern + "|" + pattern + "|All files|*.*")) +
         ";if($d.ShowDialog($o) -eq 'OK'){$d.FileName}else{exit 1}";
  code = runCommand({"powershell.exe", "-NoProfile", "-STA", "-Command", s}, out);
#else
  std::string pattern;
  for (const auto& t : r.types) pattern += (pattern.empty() ? "*." : " *.") + t;
  const std::string at = joinPath(start, r.name.empty() ? "" : r.name);
  if (env("DISPLAY").empty() && env("WAYLAND_DISPLAY").empty()) return false;
  if (const std::string z = findProgram("zenity"); !z.empty()) {
    std::vector<std::string> a{z, "--file-selection", "--title=" + r.title, "--filename=" + (r.name.empty() ? start + "/" : at)};
    if (r.mode == "folder") a.push_back("--directory");
    if (r.mode == "save") a.push_back("--save"), a.push_back("--confirm-overwrite");
    if (!pattern.empty() && r.mode != "folder") a.push_back("--file-filter=" + pattern), a.push_back("--file-filter=*");
    code = runCommand(a, out);
  } else if (const std::string k = findProgram("kdialog"); !k.empty()) {
    std::vector<std::string> a{k, "--title", r.title, r.mode == "folder" ? "--getexistingdirectory" : r.mode == "save" ? "--getsavefilename" : "--getopenfilename", at};
    if (!pattern.empty() && r.mode != "folder") a.push_back(pattern);
    code = runCommand(a, out);
  } else {
    return false;  // the page shows its own file list instead
  }
#endif
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
  // zenity can print warnings first; the path is the last line.
  if (const size_t nl = out.find_last_of('\n'); nl != std::string::npos) out = out.substr(nl + 1);
  if (code != 0 || out.empty()) {
    cancelled = true;
    return true;
  }
  path = S(P(out));
  if (path.size() > 1 && path.back() == '/') path.pop_back();
  return true;
}

}  // namespace qv

// ------------------------------------------------------------------ file calls (posix.h)
namespace px {
#ifdef _WIN32
static int64_t unixTime(const FILETIME& t) {
  return (int64_t((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) - 116444736000000000LL) / 10000000;
}
int open(const char* path, int flags, int mode) {
  return _wopen(fs::path(reinterpret_cast<const char8_t*>(path)).c_str(), flags | _O_BINARY | _O_NOINHERIT, mode ? _S_IREAD | _S_IWRITE : 0);
}
int fstat(int fd, Stat* s) {
  BY_HANDLE_FILE_INFORMATION i;
  if (!GetFileInformationByHandle(HANDLE(_get_osfhandle(fd)), &i)) return -1;
  s->size = (uint64_t(i.nFileSizeHigh) << 32) | i.nFileSizeLow;
  s->mode = i.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? _S_IFDIR : _S_IFREG;
  s->dev = i.dwVolumeSerialNumber;
  s->ino = (uint64_t(i.nFileIndexHigh) << 32) | i.nFileIndexLow;
  s->mtime = unixTime(i.ftLastWriteTime);
  return 0;
}
int stat(const char* path, Stat* s) {
  HANDLE h = CreateFileW(fs::path(reinterpret_cast<const char8_t*>(path)).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    errno = ENOENT;
    return -1;
  }
  const int fd = _open_osfhandle(intptr_t(h), _O_RDONLY);
  const int r = fstat(fd, s);
  _close(fd);
  return r;
}
static OVERLAPPED at(int64_t o) {
  OVERLAPPED v{};
  v.Offset = DWORD(o), v.OffsetHigh = DWORD(uint64_t(o) >> 32);
  return v;
}
ssize_t pread(int fd, void* p, size_t n, int64_t o) {
  OVERLAPPED v = at(o);
  DWORD r = 0;
  if (!ReadFile(HANDLE(_get_osfhandle(fd)), p, DWORD(n < (1u << 30) ? n : (1u << 30)), &r, &v)) return GetLastError() == ERROR_HANDLE_EOF ? 0 : -1;
  return r;
}
ssize_t pwrite(int fd, const void* p, size_t n, int64_t o) {
  OVERLAPPED v = at(o);
  DWORD r = 0;
  if (!WriteFile(HANDLE(_get_osfhandle(fd)), p, DWORD(n < (1u << 30) ? n : (1u << 30)), &r, &v)) {
    errno = GetLastError() == ERROR_DISK_FULL ? ENOSPC : EIO;
    return -1;
  }
  return r;
}
int truncate(int fd, int64_t n) { return _chsize_s(fd, n) == 0 ? 0 : -1; }
// Windows: replaces a file that exists, as other systems do.
int rename(const char* from, const char* to) {
  const fs::path a(reinterpret_cast<const char8_t*>(from)), b(reinterpret_cast<const char8_t*>(to));
  if (MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING)) return 0;
  // A file that is open as a volume can't be replaced, but it can be moved aside.
  fs::path aside = b;
  aside += L".old";
  if (MoveFileExW(b.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    if (MoveFileExW(a.c_str(), b.c_str(), 0)) {
      DeleteFileW(aside.c_str());
      return 0;
    }
    MoveFileExW(aside.c_str(), b.c_str(), 0);
  }
  errno = EACCES;
  return -1;
}
int unlink(const char* path) {
  if (DeleteFileW(fs::path(reinterpret_cast<const char8_t*>(path)).c_str())) return 0;
  errno = GetLastError() == ERROR_FILE_NOT_FOUND ? ENOENT : EACCES;
  return -1;
}
int link(const char* from, const char* to) {
  return CreateHardLinkW(fs::path(reinterpret_cast<const char8_t*>(to)).c_str(), fs::path(reinterpret_cast<const char8_t*>(from)).c_str(), nullptr) ? 0 : -1;
}
int mkstemp(char* pattern) {
  char* x = pattern + strlen(pattern) - 6;
  static std::atomic<unsigned> counter{unsigned(GetTickCount64()) * 31u + GetCurrentProcessId()};
  for (int i = 0; i < 100; i++) {
    unsigned v = counter.fetch_add(7919);
    for (int k = 0; k < 6; k++, v /= 36) x[k] = "0123456789abcdefghijklmnopqrstuvwxyz"[v % 36];
    const int fd = open(pattern, _O_RDWR | _O_CREAT | _O_EXCL, 1);
    if (fd >= 0) return fd;
  }
  return -1;
}
int close(int fd) { return _close(fd); }
FILE* openFile(const char* path, const char* mode) { return _wfopen(pathOf(path).c_str(), pathOf(mode).c_str()); }
int seekFile(FILE* f, int64_t at, int from) { return _fseeki64(f, at, from); }
ssize_t read(int fd, void* p, size_t n) { return _read(fd, p, unsigned(n < (1u << 30) ? n : (1u << 30))); }
ssize_t write(int fd, const void* p, size_t n) { return _write(fd, p, unsigned(n < (1u << 30) ? n : (1u << 30))); }
int64_t seek(int fd, int64_t at) { return _lseeki64(fd, at, SEEK_SET); }
int sync(int fd) { return _commit(fd); }
struct tm localTime(time_t t) {
  struct tm m {};
  localtime_s(&m, &t);
  return m;
}
#else
static void copyStat(const struct ::stat& a, Stat* s) {
  s->size = uint64_t(a.st_size), s->mode = int(a.st_mode);
  s->dev = uint64_t(a.st_dev), s->ino = uint64_t(a.st_ino), s->mtime = int64_t(a.st_mtime);
}
int open(const char* path, int flags, int mode) { return ::open(path, flags | O_CLOEXEC, mode); }
int close(int fd) { return ::close(fd); }
FILE* openFile(const char* path, const char* mode) { return std::fopen(path, mode); }
int seekFile(FILE* f, int64_t at, int from) { return ::fseeko(f, off_t(at), from); }
ssize_t read(int fd, void* p, size_t n) { return ::read(fd, p, n); }
ssize_t write(int fd, const void* p, size_t n) { return ::write(fd, p, n); }
int64_t seek(int fd, int64_t at) { return ::lseek(fd, at, SEEK_SET); }
int fstat(int fd, Stat* s) {
  struct ::stat a;
  const int r = ::fstat(fd, &a);
  if (r == 0) copyStat(a, s);
  return r;
}
int stat(const char* path, Stat* s) {
  struct ::stat a;
  const int r = ::stat(path, &a);
  if (r == 0) copyStat(a, s);
  return r;
}
ssize_t pread(int fd, void* p, size_t n, int64_t at) { return ::pread(fd, p, n, at); }
ssize_t pwrite(int fd, const void* p, size_t n, int64_t at) { return ::pwrite(fd, p, n, at); }
int truncate(int fd, int64_t n) { return ::ftruncate(fd, n); }
int sync(int fd) { return ::fsync(fd); }
int rename(const char* from, const char* to) { return ::rename(from, to); }
int unlink(const char* path) { return ::unlink(path); }
int link(const char* from, const char* to) { return ::link(from, to); }
int mkstemp(char* pattern) { return ::mkstemp(pattern); }
struct tm localTime(time_t t) {
  struct tm m {};
  localtime_r(&t, &m);
  return m;
}
#endif
}  // namespace px
