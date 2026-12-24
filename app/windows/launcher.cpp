// QuasiVol Studio.exe: starts quasivol.exe next to it without a console window.
#include <windows.h>

#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int) {
  wchar_t self[32768];
  const DWORD n = GetModuleFileNameW(nullptr, self, 32768);
  std::wstring folder(self, n);
  folder.resize(folder.find_last_of(L'\\') + 1);
  std::wstring command = L"\"" + folder + L"quasivol.exe\" open " + arguments;
  STARTUPINFOW s{};
  s.cb = sizeof s;
  PROCESS_INFORMATION p{};
  if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &s, &p)) {
    MessageBoxW(nullptr, L"quasivol.exe is missing. Keep all files of the QuasiVol Studio folder together.", L"QuasiVol Studio", MB_ICONERROR);
    return 1;
  }
  CloseHandle(p.hThread);
  CloseHandle(p.hProcess);
  return 0;
}
