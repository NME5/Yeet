#include "cli/Cli.h"
#include "core/ServiceManager.h"
#include "core/TestService.h"
#include "core/Win32.h"
#include "ui/Tray.h"

#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    bool cliMode = false;
    try {
        int argc = 0;
        wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        yeet::UniqueLocal arguments(argv);
        if (!argv) {
            const auto error = yeet::win32Error(GetLastError());
            MessageBoxW(nullptr, error.c_str(), L"Yeet: could not read arguments", MB_OK | MB_ICONERROR);
            return 1;
        }
        if (argc == 2 && wcscmp(argv[1], L"--yeet-test-service") == 0) {
            return yeet::runTestService();
        }
        cliMode = argc > 1;
        yeet::ServiceManager services;
        if (cliMode) return yeet::runCli(argc, argv, services);
        yeet::Tray tray(instance, services);
        return tray.run();
    } catch (...) {
        constexpr auto message = L"Yeet encountered an unexpected error and could not continue.";
        if (cliMode) {
            try { yeet::writeCli(message, true); }
            catch (...) { /* Output allocation can also fail; preserve the failure exit code. */ }
        } else MessageBoxW(nullptr, message, L"Yeet", MB_OK | MB_ICONERROR);
        return 1;
    }
}
