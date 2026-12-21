#pragma once
#include <windows.h>
#include <filesystem>
#include <functional>
#include <thread>
namespace yeet {
class FileWatcher {
public:
    FileWatcher() = default;
    ~FileWatcher() { stop(); }
    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;
    bool start(const std::filesystem::path& directory, std::function<void()> changed, DWORD& error);
    void stop() noexcept;
private:
    HANDLE shutdown_ = nullptr;
    std::thread thread_;
};
}
