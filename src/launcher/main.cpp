#include <windows.h>

#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int) {
  if (!arguments || !*arguments)
    return 1;

  std::wstring folder(32768, L'\0');
  DWORD length = GetModuleFileNameW(nullptr, folder.data(),
                                    static_cast<DWORD>(folder.size()));
  if (!length || length >= folder.size())
    return 6;
  folder.resize(length);
  auto separator = folder.find_last_of(L'\\');
  if (separator == std::wstring::npos)
    return 6;
  folder.resize(separator + 1);

  const std::wstring player = folder + L"OntyTask.exe";
  std::wstring command = L"\"" + player + L"\" --play " + arguments;
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESHOWWINDOW;
  startup.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(player.c_str(), command.data(), nullptr, nullptr, FALSE,
                      0, nullptr, folder.c_str(), &startup, &process))
    return 6;

  CloseHandle(process.hThread);
  DWORD result = 6;
  const bool completed = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                         GetExitCodeProcess(process.hProcess, &result);
  CloseHandle(process.hProcess);
  return completed ? static_cast<int>(result) : 6;
}
