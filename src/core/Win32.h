#pragma once

#include <windows.h>
#include <string>
#include <utility>

namespace yeet {

// Only owned resources go here. Shared system icons must not be destroyed.
template<typename T, auto Close, bool RejectInvalidHandle = false>
class UniqueResource {
public:
    explicit UniqueResource(T value = nullptr) noexcept : value_(normalize(value)) {}
    ~UniqueResource() { reset(); }
    UniqueResource(const UniqueResource&) = delete;
    UniqueResource& operator=(const UniqueResource&) = delete;
    UniqueResource(UniqueResource&& other) noexcept
        : value_(std::exchange(other.value_, nullptr)) {}
    UniqueResource& operator=(UniqueResource&& other) noexcept {
        if (this != &other) reset(std::exchange(other.value_, nullptr));
        return *this;
    }
    T get() const noexcept { return value_; }
    explicit operator bool() const noexcept { return value_ != nullptr; }
    void reset(T value = nullptr) noexcept {
        value = normalize(value);
        if (value_ == value) return;
        if (value_) Close(value_);
        value_ = value;
    }
private:
    static T normalize(T value) noexcept {
        if constexpr (RejectInvalidHandle) {
            if (value == INVALID_HANDLE_VALUE) return nullptr;
        }
        return value;
    }
    T value_;
};

// Kernel APIs use either NULL or INVALID_HANDLE_VALUE to report failure.
using UniqueHandle = UniqueResource<HANDLE, CloseHandle, true>;
using UniqueMenu = UniqueResource<HMENU, DestroyMenu>;
using UniqueLocal = UniqueResource<HLOCAL, LocalFree>;

inline std::wstring win32Error(DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
        FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
        reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    UniqueLocal memory(buffer);
    std::wstring result = L"Win32 error: " + std::to_wstring(code);
    if (length != 0) {
        result += L"\n";
        result.append(buffer, length);
        while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n'))
            result.pop_back();
    }
    return result;
}

} // namespace yeet
