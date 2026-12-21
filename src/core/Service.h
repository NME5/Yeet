#pragma once
#include <string>
namespace yeet {
enum class Operation { Start, Stop, Restart, Status, Reload };
struct ServiceResult { int exitCode; std::wstring message; };
}
