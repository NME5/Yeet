#pragma once
#include "Config.h"
#include "Process.h"
namespace yeet {
class PhpService {
public:
    static unsigned short port(const std::wstring& arguments);
    static std::wstring arguments(const ServiceConfig& config);
    static bool verifyStarted(Process& process, const ServiceConfig& config, std::wstring& message);
};
}
