#include "Cli.h"
#include "../core/ServiceManager.h"
#include "../core/Win32.h"

#include <string>

namespace yeet {
namespace {

bool usable(HANDLE handle) {
    if (!handle || handle == INVALID_HANDLE_VALUE) return false;
    SetLastError(ERROR_SUCCESS);
    return GetFileType(handle) != FILE_TYPE_UNKNOWN || GetLastError() == ERROR_SUCCESS;
}

class Console {
public:
    Console() : out_(GetStdHandle(STD_OUTPUT_HANDLE)), err_(GetStdHandle(STD_ERROR_HANDLE)) {
        // Cache inherited pipe/file handles: AttachConsole can replace the standard handles.
        if (!usable(out_) || !usable(err_))
            attached_ = AttachConsole(ATTACH_PARENT_PROCESS) != FALSE;
        if (!usable(out_)) out_ = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!usable(err_)) err_ = GetStdHandle(STD_ERROR_HANDLE);
    }
    ~Console() { if (attached_) FreeConsole(); }
    Console(const Console&) = delete;
    Console& operator=(const Console&) = delete;
    HANDLE stream(bool error) const { return error ? err_ : out_; }
private:
    HANDLE out_;
    HANDLE err_;
    bool attached_ = false;
};

} // namespace

bool writeCli(std::wstring_view message, bool error) {
    Console console;
    const HANDLE stream = console.stream(error);
    if (!usable(stream)) return false;
    const std::wstring line = std::wstring(message) + L"\r\n";
    DWORD mode = 0;
    if (GetConsoleMode(stream, &mode)) {
        std::size_t offset = 0;
        while (offset < line.size()) {
            DWORD written = 0;
            if (!WriteConsoleW(stream, line.data() + offset,
                static_cast<DWORD>(line.size() - offset), &written, nullptr) || !written)
                return false;
            offset += written;
        }
        return true;
    }
    // Redirected output is UTF-8; console output uses Unicode directly.
    const int size = WideCharToMultiByte(CP_UTF8, 0, line.data(),
        static_cast<int>(line.size()), nullptr, 0, nullptr, nullptr);
    if (!size) return false;
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()),
        bytes.data(), size, nullptr, nullptr)) return false;
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        DWORD written = 0;
        if (!WriteFile(stream, bytes.data() + offset,
            static_cast<DWORD>(bytes.size() - offset), &written, nullptr) || !written)
            return false;
        offset += written;
    }
    return true;
}

int runCli(int argc, wchar_t* const* argv, ServiceManager* services) {
    ServiceResult result{2, L"Expected a command and optional service name. Use yeet --help for usage."};
    if (argc == 2 || argc == 3) {
        std::wstring_view command(argv[1]);
        std::wstring_view service;
        const auto isServiceCommand = [](std::wstring_view value) {
            return value == L"start" || value == L"stop" ||
                value == L"restart" || value == L"status";
        };
        bool valid = true;
        if (argc == 3) {
            const std::wstring_view second(argv[2]);
            if (command == L"--help" || command == L"-h" || command == L"--version") {
                valid = false;
                result = {2, L"Invalid option arguments. The --help option does not accept a service name, and --version takes no arguments."};
            } else if (isServiceCommand(command)) {
                service = second;
            } else if (!command.empty() && command.front() != L'-' && isServiceCommand(second)) {
                service = command;
                command = second;
            } else {
                valid = false;
                result = {2, L"Expected '<command> <service>' or '<service> <command>'. Use yeet --help for usage."};
            }
            if (valid && service.empty()) {
                valid = false;
                result = {2, L"A service name is required. Use yeet --help for usage."};
            }
        }
        if (valid && (command == L"--help" || command == L"-h") && argc == 2) {
            result = {0,
                L"Usage: yeet [command [service] | service command]\n\n"
                L"  (no command)  Launch the notification-area application\n"
                L"  start         Start configured services\n"
                L"  stop          Stop configured services\n"
                L"  restart       Restart configured services\n"
                L"  status        Show each configured service and PID\n"
                L"  <command> <service>  Control one service (e.g. yeet start mysql)\n"
                L"  <service> <command>  Control one service (e.g. yeet mysql start)\n"
                L"  --help, -h    Show this help\n"
                L"  --version     Show version\n\n"
                L"Exit codes: 0 success, 1 runtime/output failure, 2 invalid arguments."};
        } else if (valid && argc == 2 && command == L"--version") {
            result = {0, L"Yeet " YEET_VERSION};
        } else if (valid && services && isServiceCommand(command)) {
            const auto operation = command == L"start" ? Operation::Start : command == L"stop" ? Operation::Stop :
                command == L"restart" ? Operation::Restart : Operation::Status;
            result = services->command(operation, service);
        } else if (valid) {
            result = {2, L"Unknown command. Use yeet --help for usage."};
        }
    }
    if (!writeCli(result.message, result.exitCode != 0)) return 1;
    return result.exitCode;
}
} // namespace yeet
