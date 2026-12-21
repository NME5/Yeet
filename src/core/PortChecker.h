#pragma once
#include "Win32.h"
#include <string>
namespace yeet {
enum class PortState { Free, InUse, PermissionDenied, Error };
struct PortStatus { PortState state = PortState::Error; unsigned short port = 0; DWORD error = ERROR_SUCCESS; DWORD processId = 0; std::wstring executable; };
class PortChecker {
public:
    static PortStatus check(unsigned short port, bool checkIpv6 = true) noexcept;
};
}
