#pragma once
#include <string>
namespace yeet {
inline constexpr wchar_t serviceCommandMutex[] = L"Local\\Yeet.ServiceCommands";
enum class Operation { Start, Stop, Restart, Status, Reload };
struct ServiceResult { int exitCode; std::wstring message; };
}
