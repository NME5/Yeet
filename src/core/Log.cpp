#include "Log.h"
#include "Win32.h"

#include <algorithm>
#include <condition_variable>
#include <cwchar>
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
        std::wstring line(message);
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
            constexpr size_t maximumMessage = 1024;
            SYSTEMTIME now{};
            GetLocalTime(&now);
            wchar_t timestamp[16]{};
            swprintf_s(timestamp, std::size(timestamp), L"%02u:%02u:%02u",
                       static_cast<unsigned>(now.wHour), static_cast<unsigned>(now.wMinute),
                       static_cast<unsigned>(now.wSecond));
            std::wstring line = L"[";
            line += timestamp;
            line += L"] ";
            line.append(message.substr(0, maximumMessage));

            std::unique_lock lock(mutex_, std::try_to_lock);
            if (!lock || stopping_ || queue_.size() >= 256) return;
            queue_.push_back(line);
            history_.push_back(std::move(line));
            if (history_.size() > 64) history_.pop_front();
            lock.unlock();
            ready_.notify_one();
        } catch (...) { }
    }
    std::vector<std::wstring> recent(std::size_t maximum) const noexcept {
        try {
            std::vector<std::wstring> result;
            std::lock_guard lock(mutex_);
            const size_t start = history_.size() > maximum ? history_.size() - maximum : 0;
            result.reserve(history_.size() - start);
            for (size_t i = start; i < history_.size(); ++i)
                result.push_back(history_[i]);
            return result;
        } catch (...) {
            return {};
        }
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
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::wstring> queue_;
    std::deque<std::wstring> history_;
    bool stopping_ = false;
    std::thread worker_;
};

Logger& sharedLogger() {
    static Logger logger;
    return logger;
}
}

void logEvent(std::wstring_view message) noexcept {
    try {
        sharedLogger().enqueue(message);
    } catch (...) { }
}

std::vector<std::wstring> recentLogLines(std::size_t maximum) noexcept {
    try {
        return sharedLogger().recent(maximum);
    } catch (...) {
        return {};
    }
}
}