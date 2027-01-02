#pragma once

#include "Process.h"
#include "Config.h"

namespace yeet {

// Service-specific policy stays here; Process only knows about Windows processes.
class NginxService {
public:
    explicit NginxService(const ServiceConfig& config);
    const std::wstring& directory() const noexcept { return directory_; }
    const std::wstring& executable() const noexcept { return executable_; }
    std::wstring statePath() const { return directory_ + L"\\logs\\yeet-nginx.state"; }
    std::wstring arguments() const;
    bool prepareStart(std::wstring& message) const;
    bool verifyStarted(Process& master, std::wstring& message) const;
    bool stop(Process& master, std::wstring& message) const;
    bool reload(std::wstring& message) const;
    void prepareConfig(const std::filesystem::path& root, const AppSettings& settings, bool running) const;
    bool accessLogNeedsRotation() const noexcept;
    void rotateAccessLog(Process* master) const;
    bool removePid(DWORD expectedPid, std::wstring& message) const;
    bool pidFileAbsent(DWORD& error) const noexcept;
    std::wstring diagnostic(const std::wstring& message) const;

private:
    bool runCommand(const std::wstring& extra, std::wstring& message) const;
    UniqueHandle readPid(DWORD& pid, DWORD& error, bool forRemoval = false) const;
    std::wstring directory_;
    std::wstring executable_;
    std::wstring pidPath_;
    std::wstring extraArguments_;
    std::filesystem::path accessLog_;
};

} // namespace yeet
