// howdy_app.exe - enrollment & settings. GUI when started without arguments (Start Menu),
// CLI otherwise. Nothing stays resident: closing the window ends the process.
#include <windows.h>
#include <shellapi.h>

#include <iterator>

#include "../common/log.h"
#include "../common/win_util.h"
#include "app.h"

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
  howdy::log::init("app");
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argc > 1) {
    int rc = RunCli(argc, argv);
    LocalFree(argv);
    return rc;
  }
  LocalFree(argv);
  if (!howdy::win::IsElevated()) {
    // Enrollment talks to the SYSTEM service and stores secrets, so it needs administrator rights.
    wchar_t self[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, self, DWORD(std::size(self)));
    SHELLEXECUTEINFOW sei{sizeof sei};
    sei.lpVerb = L"runas";
    sei.lpFile = self;
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);  // if the user cancels UAC we simply exit
    return 0;
  }
  return RunGui(inst, show);
}
