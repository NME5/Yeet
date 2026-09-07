#pragma once

#include <string_view>

namespace yeet {
class ServiceManager;
int runCli(int argc, wchar_t* const* argv, const ServiceManager& services);
bool writeCli(std::wstring_view message, bool error = false);
} // namespace yeet
