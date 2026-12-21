#include "Log.h"
#include "Win32.h"

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

namespace yeet {
namespace {
void writeLog(std::wstring_view message) noexcept {
    try {
        wchar_t module[32768]{};
        const DWORD length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
        if (!length || length >= std::size(module)) return;
        const auto directory = std::filesystem::path(std::wstring_view(module, length)).parent_path() / L"logs";
        if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return;
        const auto file = directory / L"yeet.log";
        std::wstring line = std::to_wstring(GetTickCount64()) + L" ";
        line.append(message);
        line += L"\r\n";
        const int count = WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()), nullptr, 0, nullptr, nullptr);
        if (count <= 0) return;
        std::string bytes(static_cast<size_t>(count), '\0');
        if (!WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()), bytes.data(), count, nullptr, nullptr)) return;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data)) {
            const unsigned long long size = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            if (size + bytes.size() > 512 * 1024) {
                const auto backup = directory / L"yeet.log.1";
                DeleteFileW(backup.c_str());
                MoveFileExW(file.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            }
        }
        UniqueHandle output(CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!output) return;
        DWORD written = 0;
        WriteFile(output.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    } catch (...) { }
}

class Logger {
public:
    Logger() : worker_([this] { run(); }) {}
    ~Logger() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_one();
        if (worker_.joinable()) worker_.join();
    }
    void enqueue(std::wstring_view message) noexcept {
        try {
            std::unique_lock lock(mutex_, std::try_to_lock);
            if (!lock || stopping_ || queue_.size() >= 256) return;
            constexpr size_t maximumMessage = 1024;
            queue_.emplace_back(message.substr(0, maximumMessage));
            lock.unlock();
            ready_.notify_one();
        } catch (...) { }
    }
private:
    void run() noexcept {
        for (;;) {
            std::wstring message;
            {
                std::unique_lock lock(mutex_);
                ready_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (queue_.empty() && stopping_) return;
                message = std::move(queue_.front());
                queue_.pop_front();
            }
            writeLog(message);
        }
    }
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::wstring> queue_;
    bool stopping_ = false;
    std::thread worker_;
};
}

void logEvent(std::wstring_view message) noexcept {
    try {
        static Logger logger;
        logger.enqueue(message);
    } catch (...) { }
}
}
