#include "PortChecker.h"
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <vector>
namespace yeet {
namespace {
PortStatus owner(unsigned short port) noexcept {
    ULONG bytes = 0;
    auto status = GetExtendedTcpTable(nullptr, &bytes, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
    try {
        if (status == ERROR_INSUFFICIENT_BUFFER && bytes) {
            std::vector<unsigned char> memory(bytes);
            status = GetExtendedTcpTable(memory.data(), &bytes, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
            if (status == NO_ERROR) {
                const auto* table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(memory.data());
                for (DWORD index = 0; index < table->dwNumEntries; ++index) {
                    const auto& row = table->table[index];
                    if (ntohs(static_cast<u_short>(row.dwLocalPort)) != port) continue;
                    PortStatus result{PortState::InUse, port, ERROR_SUCCESS, row.dwOwningPid};
                    UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, row.dwOwningPid));
                    if (process) {
                        wchar_t path[32768]{};
                        DWORD length = static_cast<DWORD>(std::size(path));
                        if (QueryFullProcessImageNameW(process.get(), 0, path, &length)) result.executable.assign(path, length);
                    }
                    return result;
                }
            }
        }
        bytes = 0;
        status = GetExtendedTcpTable(nullptr, &bytes, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_LISTENER, 0);
        if (status == ERROR_INSUFFICIENT_BUFFER && bytes) {
            std::vector<unsigned char> memory(bytes);
            status = GetExtendedTcpTable(memory.data(), &bytes, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_LISTENER, 0);
            if (status == NO_ERROR) {
                const auto* table = reinterpret_cast<const MIB_TCP6TABLE_OWNER_PID*>(memory.data());
                for (DWORD index = 0; index < table->dwNumEntries; ++index) {
                    const auto& row = table->table[index];
                    if (ntohs(static_cast<u_short>(row.dwLocalPort)) != port) continue;
                    PortStatus result{PortState::InUse, port, ERROR_SUCCESS, row.dwOwningPid};
                    UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, row.dwOwningPid));
                    if (process) {
                        wchar_t path[32768]{};
                        DWORD length = static_cast<DWORD>(std::size(path));
                        if (QueryFullProcessImageNameW(process.get(), 0, path, &length)) result.executable.assign(path, length);
                    }
                    return result;
                }
            }
        }
    } catch (...) { }
    return {PortState::InUse, port};
}
PortStatus probe(unsigned short port, int family, DWORD address) noexcept {
    UniqueSocket socketHandle(socket(family, SOCK_STREAM, IPPROTO_TCP));
    if (!socketHandle) return {PortState::Error, port, static_cast<DWORD>(WSAGetLastError())};
    const BOOL exclusive = TRUE;
    if (setsockopt(socketHandle.get(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
        reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == SOCKET_ERROR)
        return {PortState::Error, port, static_cast<DWORD>(WSAGetLastError())};
    int result = SOCKET_ERROR;
    int error = 0;
    if (family == AF_INET) {
        sockaddr_in endpoint{};
        endpoint.sin_family = AF_INET;
        endpoint.sin_addr.s_addr = address;
        endpoint.sin_port = htons(port);
        result = bind(socketHandle.get(), reinterpret_cast<sockaddr*>(&endpoint), sizeof(endpoint));
    } else {
        sockaddr_in6 endpoint{};
        endpoint.sin6_family = AF_INET6;
        endpoint.sin6_addr = in6addr_loopback;
        endpoint.sin6_port = htons(port);
        result = bind(socketHandle.get(), reinterpret_cast<sockaddr*>(&endpoint), sizeof(endpoint));
    }
    if (result == 0) return {PortState::Free, port};
    error = WSAGetLastError();
    if (error == WSAEADDRINUSE) return owner(port);
    if (error == WSAEACCES) return {PortState::PermissionDenied, port, static_cast<DWORD>(error)};
    return {PortState::Error, port, static_cast<DWORD>(error)};
}
}
PortStatus PortChecker::check(unsigned short port, bool checkIpv6) noexcept {
    WinsockSession winsock;
    if (!winsock.ok()) return {PortState::Error, port, static_cast<DWORD>(winsock.error())};
    const auto v4 = probe(port, AF_INET, htonl(INADDR_LOOPBACK));
    if (v4.state != PortState::Free || !checkIpv6) return v4;
    const auto v6 = probe(port, AF_INET6, 0);
    if (v6.state == PortState::Error && (v6.error == WSAEAFNOSUPPORT || v6.error == WSAEPROTONOSUPPORT || v6.error == WSAENETUNREACH)) return v4;
    return v6;
}
}
