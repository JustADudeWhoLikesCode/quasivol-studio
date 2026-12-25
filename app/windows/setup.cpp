// QuasiVol-Studio-VERSION-windows.exe: installs the app for this user, without administrator rights.
// build.ps1 adds a ZIP of the app to the end of this program, followed by its size and "QVSETUP1".
// With /quiet it asks nothing.
#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace {
namespace fs = std::filesystem;
bool quiet = false;

int say(const std::wstring& text, UINT kind) { return quiet ? IDOK : MessageBoxW(nullptr, text.c_str(), L"QuasiVol Studio", kind | MB_SETFOREGROUND); }

struct Handle {
  HANDLE h;
  ~Handle() {
    if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
  }
  bool ok() const { return h && h != INVALID_HANDLE_VALUE; }
};

// Copies the ZIP out of this program.
bool unpackZip(const fs::path& to) {
  wchar_t self[32768];
  GetModuleFileNameW(nullptr, self, 32768);
  Handle in{CreateFileW(self, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
  LARGE_INTEGER size{}, at{};
  if (!in.ok() || !GetFileSizeEx(in.h, &size) || size.QuadPart < 16) return false;
  char end[16];
  DWORD n = 0;
  at.QuadPart = size.QuadPart - 16;
  if (!SetFilePointerEx(in.h, at, nullptr, FILE_BEGIN) || !ReadFile(in.h, end, 16, &n, nullptr) || n != 16 || std::memcmp(end + 8, "QVSETUP1", 8) != 0) return false;
  uint64_t left = 0;
  std::memcpy(&left, end, 8);
  if (left > uint64_t(size.QuadPart) - 16) return false;
  at.QuadPart = size.QuadPart - 16 - LONGLONG(left);
  if (!SetFilePointerEx(in.h, at, nullptr, FILE_BEGIN)) return false;
  Handle out{CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
  if (!out.ok()) return false;
  std::vector<char> piece(1 << 20);
  while (left) {
    DWORD wrote = 0;
    if (!ReadFile(in.h, piece.data(), DWORD(left < piece.size() ? left : piece.size()), &n, nullptr) || !n) return false;
    if (!WriteFile(out.h, piece.data(), n, &wrote, nullptr) || wrote != n) return false;
    left -= n;
  }
  return true;
}

// Runs a program of Windows itself, without a window. Its exit code, or -1.
int run(const std::wstring& program, const std::wstring& arguments, const fs::path& folder) {
  wchar_t system[MAX_PATH];
  GetSystemDirectoryW(system, MAX_PATH);
  const std::wstring path = std::wstring(system) + L"\\" + program;
  std::wstring command = L"\"" + path + L"\" " + arguments;
  STARTUPINFOW s{};
  s.cb = sizeof s;
  PROCESS_INFORMATION p{};
  if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, folder.c_str(), &s, &p)) return -1;
  const Handle process{p.hProcess}, thread{p.hThread};
  WaitForSingleObject(p.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(p.hProcess, &code);
  return int(code);
}
}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);  // sharp text on every screen
  quiet = std::wstring(arguments).find(L"/quiet") != std::wstring::npos;
  if (say(L"Install QuasiVol Studio " QV_VERSION L" for your account?\n\nIt is added to the Start menu, and projects (.quasi) open with it. An older version is replaced; your projects and settings stay.", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return 2;
  std::error_code ec;
  const fs::path room = fs::temp_directory_path(ec) / (L"quasivol-setup-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  int code = 1;
  if (!ec && fs::create_directory(room, ec)) {
    if (!unpackZip(room / L"app.zip")) say(L"This file is damaged or incomplete. Download it again.", MB_ICONERROR);
    else if (run(L"tar.exe", L"-xf app.zip", room) != 0) say(L"The files can't be unpacked. The disk may be full.", MB_ICONERROR);
    else {
      code = run(L"WindowsPowerShell\\v1.0\\powershell.exe", L"-NoProfile -NonInteractive -ExecutionPolicy Bypass -File quasivol-studio\\install.ps1", room);
      if (code == 3) say(L"QuasiVol Studio is running. Close it, and start this again.", MB_ICONWARNING);
      else if (code != 0) say(L"QuasiVol Studio couldn't be installed. An antivirus program may have stopped it.", MB_ICONERROR);
    }
    fs::remove_all(room, ec);
  } else say(L"There is no room for temporary files.", MB_ICONERROR);
  if (code != 0) return code;
  wchar_t apps[32768];
  const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", apps, 32768);
  if (!quiet && n && n < 32768 && say(L"QuasiVol Studio is installed. You find it in the Start menu.\n\nOpen it now?", MB_YESNO | MB_ICONINFORMATION) == IDYES)
    ShellExecuteW(nullptr, L"open", (std::wstring(apps) + L"\\Programs\\QuasiVol Studio\\QuasiVol Studio.exe").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  return 0;
}
