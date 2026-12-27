#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>
namespace yeet {
void logEvent(std::wstring_view message) noexcept;
std::vector<std::wstring> recentLogLines(std::size_t maximum) noexcept;
}
