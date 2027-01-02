#include "FileWatcher.h"
#include "Win32.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace yeet {
namespace {
bool ignoredDirectory(std::wstring_view name) {
    if (name.empty() || name.front() == L'.') return true;
    std::wstring folded(name);
    for (auto& character : folded)
        if (character >= L'A' && character <= L'Z') character += L'a' - L'A';
    return folded == L"node_modules" || folded == L"temp" || folded == L"tmp" ||
        folded.ends_with(L".tmp") || folded.ends_with(L".temp");
}
}

bool FileWatcher::start(const std::filesystem::path& directory, std::function<void()> changed, DWORD& error) {
    stop();
    UniqueHandle folder(CreateFileW(directory.c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr));
    if (!folder) { error = GetLastError(); return false; }
    UniqueHandle shutdown(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!shutdown) { error = GetLastError(); return false; }
    UniqueHandle change(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!change) { error = GetLastError(); return false; }
    const HANDLE shutdownHandle = shutdown.get();
    const HANDLE changeHandle = change.get();
    const HANDLE folderHandle = folder.release();
    try {
        thread_ = std::thread([folderHandle, shutdownHandle, changeHandle, changed = std::move(changed)] {
            UniqueHandle watchedDirectory(folderHandle);
            UniqueHandle changeEvent(changeHandle);
            alignas(FILE_NOTIFY_INFORMATION) std::array<unsigned char, 32768> buffer{};
            ULONGLONG deadline = 0;
            bool pendingNotification = false;
            for (;;) {
                OVERLAPPED operation{};
                operation.hEvent = changeEvent.get();
                ResetEvent(changeEvent.get());
                if (!ReadDirectoryChangesW(watchedDirectory.get(), buffer.data(), static_cast<DWORD>(buffer.size()),
                    TRUE, FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE,
                    nullptr, &operation, nullptr) &&
                    GetLastError() != ERROR_IO_PENDING) return;

                for (;;) {
                    DWORD timeout = INFINITE;
                    if (pendingNotification) {
                        const ULONGLONG now = GetTickCount64();
                        timeout = now >= deadline ? 0 : static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, MAXDWORD - 1));
                    }
                    HANDLE waits[]{shutdownHandle, changeEvent.get()};
                    const DWORD result = WaitForMultipleObjects(2, waits, FALSE, timeout);
                    if (result == WAIT_OBJECT_0) {
                        CancelIoEx(watchedDirectory.get(), &operation);
                        WaitForSingleObject(changeEvent.get(), INFINITE);
                        DWORD ignored = 0;
                        GetOverlappedResult(watchedDirectory.get(), &operation, &ignored, FALSE);
                        return;
                    }
                    if (result == WAIT_TIMEOUT) {
                        if (pendingNotification) {
                            try { changed(); } catch (...) { }
                            pendingNotification = false;
                        }
                        continue;
                    }
                    if (result != WAIT_OBJECT_0 + 1) return;

                    DWORD bytes = 0;
                    bool candidate = false;
                    if (!GetOverlappedResult(watchedDirectory.get(), &operation, &bytes, FALSE)) {
                        const DWORD readError = GetLastError();
                        if (readError == ERROR_NOTIFY_ENUM_DIR) candidate = true;
                        else if (readError == ERROR_OPERATION_ABORTED) return;
                        else break;
                    } else {
                        auto* item = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buffer.data());
                        DWORD remaining = bytes;
                        while (remaining >= FIELD_OFFSET(FILE_NOTIFY_INFORMATION, FileName)) {
                            const DWORD itemBytes = FIELD_OFFSET(FILE_NOTIFY_INFORMATION, FileName) + item->FileNameLength;
                            if (itemBytes > remaining || item->FileNameLength % sizeof(wchar_t)) break;
                            const std::wstring name(item->FileName, item->FileNameLength / sizeof(wchar_t));
                            const bool directoryAction = item->Action == FILE_ACTION_ADDED ||
                                item->Action == FILE_ACTION_REMOVED || item->Action == FILE_ACTION_RENAMED_NEW_NAME ||
                                item->Action == FILE_ACTION_RENAMED_OLD_NAME;
                            bool ignored = false;
                            size_t begin = 0;
                            while (begin < name.size()) {
                                const size_t end = name.find_first_of(L"\\/", begin);
                                const auto segment = std::wstring_view(name).substr(begin,
                                    end == std::wstring::npos ? std::wstring::npos : end - begin);
                                if (ignoredDirectory(segment)) { ignored = true; break; }
                                if (end == std::wstring::npos) break;
                                begin = end + 1;
                            }
                            // Only top-level directory names, document roots and tool/config files change site routes.
                            if (!ignored) {
                                const auto separator = name.find(L'\\');
                                const auto leaf = separator == std::wstring::npos ? std::wstring_view{} :
                                    std::wstring_view(name).substr(separator + 1);
                                if ((directoryAction && (separator == std::wstring::npos || leaf == L"public")) ||
                                    leaf == L"yeet-site.ini" || name == L"phpmyadmin\\index.php")
                                    candidate = true;
                            }
                            if (!item->NextEntryOffset) break;
                            if (item->NextEntryOffset > remaining) break;
                            remaining -= item->NextEntryOffset;
                            item = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(
                                reinterpret_cast<const unsigned char*>(item) + item->NextEntryOffset);
                        }
                    }
                    if (candidate) {
                        deadline = GetTickCount64() + 350;
                        pendingNotification = true;
                    }
                    break; // Reissue the overlapped read while the debounce timer is pending.
                }
            }
        });
    } catch (...) {
        CloseHandle(folderHandle);
        error = ERROR_NOT_ENOUGH_MEMORY;
        return false;
    }
    shutdown_ = shutdown.release();
    change.release(); // The worker owns both event handles after thread creation.
    error = ERROR_SUCCESS;
    return true;
}

void FileWatcher::stop() noexcept {
    if (shutdown_) SetEvent(shutdown_);
    if (thread_.joinable()) thread_.join();
    if (shutdown_) CloseHandle(shutdown_);
    shutdown_ = nullptr;
}
}
