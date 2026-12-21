#pragma once

#include "Win32.h"

#include <string>
#include <vector>

namespace yeet {

// Owns a handle, not the child's lifetime. Destruction/reset closes the handle
// without killing the child. Call stop explicitly when termination is intended.
class Process {
public:
    Process() = default;
    ~Process() = default;
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    Process(Process&& other) noexcept;
    Process& operator=(Process&& other) noexcept;

    bool start(const std::wstring& executable, const std::wstring& arguments,
        const std::wstring& workingDirectory, DWORD& error, HANDLE job = nullptr,
        const std::wstring& stdoutLog = {}, const std::wstring& stderrLog = {},
        const std::vector<std::wstring>& environment = {});
    bool open(DWORD processId, DWORD& error) noexcept;
    bool stop(DWORD timeoutMilliseconds, DWORD& error) noexcept;
    bool isRunning(DWORD* error = nullptr) const noexcept;
    // Waits on demand without releasing identity; timeout is ERROR_TIMEOUT.
    bool waitForExit(DWORD timeoutMilliseconds, DWORD& exitCode, DWORD& error) const noexcept;
    DWORD pid() const noexcept { return processId_; }
    HANDLE nativeHandle() const noexcept { return handle_.get(); }
    unsigned long long creationTime(DWORD& error) const noexcept;
    std::wstring executablePath(DWORD& error) const;
    void reset() noexcept;

private:
    UniqueHandle handle_;
    DWORD processId_ = 0;
};

} // namespace yeet
