#pragma once
#include "Config.h"
#include "Process.h"
namespace yeet {
class DatabaseService {
public:
    static bool ensureInitialized(const ServiceConfig& config, std::wstring& message, HANDLE job);
    static bool stop(const ServiceConfig& config, Process& process, std::wstring& message);
};
}
