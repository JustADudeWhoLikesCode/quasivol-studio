// Everything that differs between macOS, Linux and Windows, in one place.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace qv {

#ifdef _WIN32
constexpr const char* kSystem = "windows";
#elif defined(__APPLE__)
constexpr const char* kSystem = "macos";
#else
constexpr const char* kSystem = "linux";
#endif

// ---- places
// Says where the program was when it stops because of a mistake in it. Windows itself says nothing.
void reportCrashes();
std::string executablePath();
std::string resourceDir();                // holds ui/, kernels/, shaders/, examples/
std::string resource(const std::string& relative);
std::string dataDir();                    // per-user folder for settings and logs; created on demand
std::string documentsDir();               // where new projects are suggested
std::string tempDir();
std::string env(const char* name);
void setEnv(const char* name, const std::string& value);  // for programs started from now on
#ifdef _WIN32
constexpr char kPathListSeparator = ';';
#else
constexpr char kPathListSeparator = ':';
#endif

// ---- paths. Paths are UTF-8 and use '/' inside the engine on every system.
std::string joinPath(const std::string& a, const std::string& b);
std::string parentPath(const std::string& p);
std::string fileName(const std::string& p);
std::string fileStem(const std::string& p);
std::string fileExt(const std::string& p);  // lower case, without the dot
bool isAbsolute(const std::string& p);
std::string absolutePath(const std::string& p);
// Calls `f` when the person presses Ctrl-C or the app asks this process to stop.
void onStopRequest(void (*f)(int));
std::string expandHome(const std::string& p);  // "~" at the start is the home folder
std::string relativeTo(const std::string& p, const std::string& base);  // unchanged when it can't be expressed
bool exists(const std::string& p);
bool isDir(const std::string& p);
bool isInside(const std::string& p, const std::string& folder);  // really, also with ".." and links on the way
uint64_t fileSize(const std::string& p);
bool makeDirs(const std::string& p);
bool removeFile(const std::string& p);
bool replaceFile(const std::string& from, const std::string& to);  // atomic rename
std::string readText(const std::string& p, bool* ok = nullptr);
bool writeText(const std::string& p, const std::string& text);     // via a temporary file

// ---- memory
size_t pageSize();
void* allocPages(size_t n);                           // zeroed, committed on first use where possible
void trimPages(void* p, size_t total, size_t keep);   // gives back everything after `keep`
void freePages(void* p, size_t n);
uint64_t processMemory();
uint64_t availableMemory();
uint64_t totalMemory();
int cpuCount();
void preferFastCores();  // for the calling thread
// The calling thread, and pools it makes from now on, let the window and other programs go first.
void giveWay();
bool givesWay();  // whether the calling thread does
bool keepAwake(const std::string& why);  // no sleep until this program ends

// A read-only view of a whole file.
class MappedFile {
 public:
  static std::shared_ptr<MappedFile> open(const std::string& path, std::string& err);
  ~MappedFile();
  const uint8_t* data = nullptr;
  size_t size = 0;

 private:
};

// ---- shared libraries
void* loadLibrary(const std::string& path);
void* librarySymbol(void* lib, const char* name);

// ---- child processes
class Process {
 public:
  struct Options {
    std::string cwd;
    bool pipeIn = false, pipeOut = false;
    bool mergeErr = false;  // stderr goes to the stdout pipe
    bool lowPriority = false;
    bool tied = false;      // ends together with this program, however that ends
  };
  static std::unique_ptr<Process> start(const std::vector<std::string>& argv, const Options& o, std::string& err);
  ~Process();
  bool write(const void* p, size_t n);
  bool readExact(void* p, size_t n);
  long readSome(void* p, size_t n);  // 0 at the end, <0 on error
  void closeInput();
  void interrupt();  // asks it to stop
  void kill();
  bool running();
  int wait();        // exit code

 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};
// Starts a program that lives on when this one ends, without a window or a terminal.
bool startDetached(const std::vector<std::string>& argv, std::string& err);
bool processRuns(long pid);
// Runs a command in a terminal window of its own, which also lives on. False if there is no terminal.
bool openTerminal(const std::vector<std::string>& argv, std::string& err);
double now();  // seconds, from a clock that never jumps
// Full path of a program, looked up like a shell does; empty when missing.
std::string findProgram(const std::string& name);
// Runs a command to the end and returns its output.
int runCommand(const std::vector<std::string>& argv, std::string& output, const std::string& cwd = "");
void openInBrowser(const std::string& url);
// The page in a window of its own, without tabs and buttons of a browser: with Edge, Chrome or a relative
// of them, and a profile of its own in `profile`. The process ends when the window is closed.
// Null if there is none of them, and always on a Mac, where the app has its own window.
std::unique_ptr<Process> openWindow(const std::string& url, const std::string& profile);
void showInFileManager(const std::string& path);

// ---- the system's own file window. Returns false if there is none to use.
struct PickRequest {
  std::string mode = "open";  // open, folder, save
  std::string title, start, name;
  std::vector<std::string> types;  // extensions without a dot
};
bool pickPath(const PickRequest& r, std::string& path, bool& cancelled);

}  // namespace qv
