#pragma once
#include "Config.h"
#include "Process.h"
namespace yeet {
class DatabaseService {
public:
    static bool initialized(const ServiceConfig& config, std::wstring& message);
    static bool stop(const ServiceConfig& config, Process& process, std::wstring& message);
};
}
