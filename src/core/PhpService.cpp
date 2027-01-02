#include <winsock2.h>
#include <iphlpapi.h>
#include "PhpService.h"
#include <vector>
namespace yeet {
namespace {
bool listenerAccepts(unsigned short port) {
    WinsockSession winsock;
    if (!winsock.ok()) return false;
    UniqueSocket socketHandle(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (!socketHandle) return false;
    sockaddr_in endpoint{};
    endpoint.sin_family = AF_INET;
    endpoint.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    endpoint.sin_port = htons(port);
    return connect(socketHandle.get(), reinterpret_cast<sockaddr*>(&endpoint), sizeof(endpoint)) == 0;
}
}
unsigned short PhpService::port(const std::wstring& arguments) {
    constexpr std::wstring_view prefix = L"-b 127.0.0.1:";
    if (!arguments.starts_with(prefix))
        throw ConfigError{L"php arguments must be -b 127.0.0.1:<port> (1-65535)."};
    unsigned value = 0;
    const auto digits = std::wstring_view(arguments).substr(prefix.size());
    if (digits.empty() || digits.size() > 5) throw ConfigError{L"Invalid PHP FastCGI port."};
    for (const auto c : digits) {
        if (c < L'0' || c > L'9') throw ConfigError{L"Invalid PHP arguments: expected a numeric FastCGI port."};
        value = value * 10 + c - L'0';
    }
    if (!value || value > 65535) throw ConfigError{L"Invalid PHP FastCGI port (1-65535)."};
    return static_cast<unsigned short>(value);
}
std::wstring PhpService::arguments(const ServiceConfig& config) {
    const auto ini = std::filesystem::path(config.workingDirectory) / L"php.ini";
    const DWORD attributes = GetFileAttributesW(ini.c_str());
    std::wstring options;
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            throw ConfigError{L"Cannot access local php.ini: " + win32Error(error)};
        options = L"-n"; // Predictable defaults; do not discover a global ini.
    } else {
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) throw ConfigError{L"php.ini is a directory: " + ini.wstring()};
        options = L"-c \"" + ini.wstring() + L"\"";
    }
    const auto log = (std::filesystem::path(config.workingDirectory) / L"logs/yeet-php-error.log").wstring();
    const auto body = std::to_wstring(config.maxBodyMb) + L"M";
    return options + L" -d log_errors=1 -d \"error_log=" + log + L"\" -d cgi.fix_pathinfo=0" +
        L" -d upload_max_filesize=" + body + L" -d post_max_size=" + body + L" " + config.arguments;
}
bool PhpService::verifyStarted(Process& process, const ServiceConfig& config, std::wstring& message) {
    DWORD code = 0, error = 0;
    // Startup-only bounded retries allow a cold PHP/DLL load to finish. The
    // process wait sleeps between checks; nothing runs after this command exits.
    for (unsigned attempt = 0; attempt < 5; ++attempt) {
        if (process.waitForExit(1000, code, error)) {
            message = L"php exited during startup (exit code " + std::to_wstring(code) +
                L"). Check php.ini, runtime DLLs, and whether " + config.arguments.substr(3) + L" is already in use.";
            return false;
        }
        if (error != ERROR_TIMEOUT) { message = L"Could not observe php: " + win32Error(error); return false; }
        // Each on-demand snapshot checks that this exact child owns the listener;
        // an unrelated process already using the port must never count as readiness.
        ULONG size = 0;
        GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
        std::vector<unsigned char> buffer(size);
        error = GetExtendedTcpTable(buffer.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
        if (error == ERROR_INSUFFICIENT_BUFFER) continue;
        if (error == ERROR_ACCESS_DENIED) {
            // Some restricted Windows sessions block owner-PID table queries.
            // The port was checked free immediately before launch, so a successful
            // loopback connection plus the still-live child is the available fallback.
            if (listenerAccepts(port(config.arguments)) && process.isRunning()) return true;
            continue;
        }
        if (error != NO_ERROR) { message = L"Could not verify PHP listener: " + win32Error(error); return false; }
        const auto* table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buffer.data());
        const auto expected = port(config.arguments);
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const auto& row = table->table[i];
            if (row.dwOwningPid == process.pid() && row.dwLocalAddr == htonl(INADDR_LOOPBACK) &&
                ntohs(static_cast<u_short>(row.dwLocalPort)) == expected && process.isRunning()) return true;
        }
    }
    message = L"php did not establish its FastCGI listener at " + config.arguments.substr(3) + L". Check arguments, php.ini and port conflicts.";
    return false;
}
}
