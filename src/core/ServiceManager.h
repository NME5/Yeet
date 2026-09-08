#pragma once

#include "Process.h"

#include <string>

namespace yeet {

struct ServiceResult {
    int exitCode;
    std::wstring message;
};

// Both frontends use this backend. A small, exclusively opened state file lets
// independent commands safely reopen the test child without a resident broker.
class ServiceManager {
public:
    ServiceManager();
    ServiceResult startAll();
    ServiceResult stopAll();
    ServiceResult restartAll();
    ServiceResult status();

private:
    enum class Operation { Start, Stop, Restart, Status };
    ServiceResult execute(Operation operation);
    UniqueHandle acquireState(DWORD& error) const;
    bool loadTestService(HANDLE state, DWORD& error);
    bool saveTestService(HANDLE state, DWORD& error) const;
    bool clearTestService(HANDLE state, DWORD& error) const noexcept;
    std::wstring stateFilePath_;
    std::wstring executablePath_;
    Process testService_;
    unsigned long long expectedCreationTime_ = 0;
};

} // namespace yeet
