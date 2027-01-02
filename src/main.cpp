#include "cli/Cli.h"
#include "core/ServiceManager.h"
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
        cliMode = argc > 1;
        if (cliMode) {
            const std::wstring_view command(argv[1]);
            const auto isServiceCommand = [](std::wstring_view value) {
                return value == L"start" || value == L"stop" || value == L"restart" || value == L"status";
            };
            if (!isServiceCommand(command) && (argc != 3 || !isServiceCommand(argv[2])))
                return yeet::runCli(argc, argv, nullptr);
        }
        const auto config = yeet::ConfigLoader::load(yeet::ConfigLoader::defaultPath());
        yeet::ServiceManager services(config, !cliMode);
        if (cliMode) return yeet::runCli(argc, argv, &services);
        yeet::Tray tray(instance, services);
        return tray.run();
    } catch (const yeet::ConfigError& error) {
        if (cliMode) yeet::writeCli(error.message, true);
        else MessageBoxW(nullptr, error.message.c_str(), L"Yeet: configuration error", MB_OK | MB_ICONERROR);
        return 1;
    } catch (...) {
        constexpr auto message = L"Yeet encountered an unexpected error and could not continue.";
        if (cliMode) {
            try { yeet::writeCli(message, true); }
            catch (...) { /* Output allocation can also fail; preserve the failure exit code. */ }
        } else MessageBoxW(nullptr, message, L"Yeet", MB_OK | MB_ICONERROR);
        return 1;
    }
}
