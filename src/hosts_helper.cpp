#include "core/Win32.h"
#include <shellapi.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <stdexcept>
#include <vector>

namespace {
enum class HostsEncoding { Utf8, Utf8Bom, Ansi, Utf16LittleEndian, Utf16BigEndian };
struct HostsContent { std::wstring text; HostsEncoding encoding; };

bool validDomain(std::wstring_view domain) {
    if (domain.size() < 3 || domain.size() > 253 || domain.front() == L'.' || domain.back() == L'.') return false;
    size_t start = 0;
    while (start < domain.size()) {
        const size_t end = domain.find(L'.', start);
        const auto label = domain.substr(start, end == std::wstring_view::npos ? std::wstring_view::npos : end - start);
        if (label.empty() || label.size() > 63 || label.front() == L'-' || label.back() == L'-') return false;
        for (wchar_t c : label)
            if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-')) return false;
        if (end == std::wstring_view::npos) return true;
        start = end + 1;
    }
    return false;
}
HostsContent decode(const std::string& bytes) {
    HostsEncoding encoding = HostsEncoding::Utf8;
    size_t offset = 0;
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE) {
        encoding = HostsEncoding::Utf16LittleEndian;
        offset = 2;
    } else if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE && static_cast<unsigned char>(bytes[1]) == 0xFF) {
        encoding = HostsEncoding::Utf16BigEndian;
        offset = 2;
    } else if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        encoding = HostsEncoding::Utf8Bom;
        offset = 3;
    }
    std::wstring result;
    if (encoding == HostsEncoding::Utf16LittleEndian || encoding == HostsEncoding::Utf16BigEndian) {
        if ((bytes.size() - offset) % sizeof(wchar_t)) throw std::runtime_error("odd UTF-16 byte count");
        result.reserve((bytes.size() - offset) / sizeof(wchar_t));
        for (size_t index = offset; index < bytes.size(); index += sizeof(wchar_t)) {
            const auto first = static_cast<unsigned char>(bytes[index]);
            const auto second = static_cast<unsigned char>(bytes[index + 1]);
            result.push_back(static_cast<wchar_t>(encoding == HostsEncoding::Utf16LittleEndian
                ? first | (second << 8) : (first << 8) | second));
        }
    } else {
        const UINT page = encoding == HostsEncoding::Ansi ? CP_ACP : CP_UTF8;
        const DWORD flags = encoding == HostsEncoding::Ansi ? 0 : MB_ERR_INVALID_CHARS;
        const auto* source = bytes.data() + offset;
        const auto length = bytes.size() - offset;
        int count = MultiByteToWideChar(page, flags, source, static_cast<int>(length), nullptr, 0);
        if (!count && encoding == HostsEncoding::Utf8) {
            encoding = HostsEncoding::Ansi;
            count = MultiByteToWideChar(CP_ACP, 0, source, static_cast<int>(length), nullptr, 0);
        }
        if (!count && length) throw std::runtime_error("decode");
        result.resize(static_cast<size_t>(count));
        if (count && !MultiByteToWideChar(encoding == HostsEncoding::Ansi ? CP_ACP : CP_UTF8,
            encoding == HostsEncoding::Ansi ? 0 : MB_ERR_INVALID_CHARS, source, static_cast<int>(length), result.data(), count))
            throw std::runtime_error("decode");
    }
    if (result.find(L'\0') != std::wstring::npos) throw std::runtime_error("NUL in hosts file");
    return {std::move(result), encoding};
}
std::string encode(std::wstring_view text, HostsEncoding encoding) {
    if (encoding == HostsEncoding::Utf16LittleEndian || encoding == HostsEncoding::Utf16BigEndian) {
        std::string result;
        result.reserve(2 + text.size() * 2);
        result.push_back(encoding == HostsEncoding::Utf16LittleEndian ? static_cast<char>(0xFF) : static_cast<char>(0xFE));
        result.push_back(encoding == HostsEncoding::Utf16LittleEndian ? static_cast<char>(0xFE) : static_cast<char>(0xFF));
        for (wchar_t character : text) {
            const auto value = static_cast<unsigned short>(character);
            const char low = static_cast<char>(value & 0xFF), high = static_cast<char>(value >> 8);
            result.push_back(encoding == HostsEncoding::Utf16LittleEndian ? low : high);
            result.push_back(encoding == HostsEncoding::Utf16LittleEndian ? high : low);
        }
        return result;
    }
    const UINT page = encoding == HostsEncoding::Ansi ? CP_ACP : CP_UTF8;
    const int count = WideCharToMultiByte(page, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (!count && !text.empty()) throw std::runtime_error("encode");
    std::string result;
    if (encoding == HostsEncoding::Utf8Bom) result.assign("\xEF\xBB\xBF", 3);
    const size_t offset = result.size();
    result.resize(offset + static_cast<size_t>(count));
    if (count && !WideCharToMultiByte(page, 0, text.data(), static_cast<int>(text.size()), result.data() + offset, count, nullptr, nullptr)) throw std::runtime_error("encode");
    return result;
}
HostsContent readHosts(const std::filesystem::path& path) {
    yeet::UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) throw std::runtime_error("open");
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.get(), &size) || size.QuadPart > 2 * 1024 * 1024) throw std::runtime_error("size");
    std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    if (!bytes.empty() && !ReadFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr)) throw std::runtime_error("read");
    if (read != bytes.size()) throw std::runtime_error("short read");
    return decode(bytes);
}
bool writeAtomic(const std::filesystem::path& path, const std::wstring& content, HostsEncoding encoding) {
    const auto temp = path.wstring() + L".yeet-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64()) + L".tmp";
    const std::string bytes = encode(content, encoding);
    yeet::UniqueHandle file(CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
        written == static_cast<DWORD>(bytes.size()) && FlushFileBuffers(file.get());
    file.reset();
    if (!ok || !ReplaceFileW(path.c_str(), temp.c_str(), nullptr, REPLACEFILE_WRITE_THROUGH, nullptr, nullptr)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}
int syncHosts(const std::vector<std::wstring>& domains) {
    wchar_t windows[32768]{};
    const UINT length = GetWindowsDirectoryW(windows, static_cast<UINT>(std::size(windows)));
    if (!length || length >= std::size(windows)) return 1;
    const auto path = std::filesystem::path(windows) / L"System32/drivers/etc/hosts";
    HostsContent hosts;
    try { hosts = readHosts(path); }
    catch (...) { MessageBoxW(nullptr, L"Could not read the Windows hosts file.", L"Yeet hosts helper", MB_OK | MB_ICONERROR); return 1; }
    auto& contents = hosts.text;
    constexpr std::wstring_view begin = L"# >>> YEET START";
    constexpr std::wstring_view end = L"# <<< YEET END";
    const size_t start = contents.find(begin), finish = contents.find(end);
    const auto wholeLine = [&contents](size_t position, std::wstring_view marker) {
        if (position == std::wstring::npos) return true;
        const bool beginsLine = position == 0 || contents[position - 1] == L'\n';
        const size_t after = position + marker.size();
        const bool endsLine = after == contents.size() || contents[after] == L'\r' || contents[after] == L'\n';
        return beginsLine && endsLine;
    };
    if ((start == std::wstring::npos) != (finish == std::wstring::npos) ||
        (start != std::wstring::npos && (finish < start || contents.find(begin, start + begin.size()) != std::wstring::npos ||
            contents.find(end, finish + end.size()) != std::wstring::npos ||
            !wholeLine(start, begin) || !wholeLine(finish, end)))) {
        MessageBoxW(nullptr, L"The Yeet marker block in hosts is incomplete or duplicated. No changes were made.", L"Yeet hosts helper", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (start != std::wstring::npos) {
        const size_t lineStart = contents.rfind(L'\n', start);
        const size_t blockStart = lineStart == std::wstring::npos ? 0 : lineStart + 1;
        const size_t lineEnd = contents.find(L'\n', finish);
        contents.erase(blockStart, lineEnd == std::wstring::npos ? std::wstring::npos : lineEnd + 1 - blockStart);
    }
    if (!contents.empty() && contents.back() != L'\n') contents += L"\r\n";
    contents += begin;
    contents += L"\r\n";
    for (const auto& domain : domains) if (validDomain(domain)) contents += L"127.0.0.1 " + domain + L"\r\n";
    contents += end;
    contents += L"\r\n";
    if (!writeAtomic(path, contents, hosts.encoding)) {
        MessageBoxW(nullptr, L"Could not atomically update hosts. The existing file was preserved.", L"Yeet hosts helper", MB_OK | MB_ICONERROR);
        return 1;
    }
    HMODULE dns = LoadLibraryW(L"dnsapi.dll");
    if (dns) {
        using FlushResolverCache = BOOL(WINAPI*)();
        const auto flush = reinterpret_cast<FlushResolverCache>(GetProcAddress(dns, "DnsFlushResolverCache"));
        if (flush) flush();
        FreeLibrary(dns);
    }
    return 0;
}
}
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    yeet::UniqueLocal args(argv);
    if (!argv || argc < 2 || std::wstring_view(argv[1]) != L"sync") return 2;
    std::vector<std::wstring> domains;
    for (int i = 2; i < argc; ++i) {
        if (!validDomain(argv[i])) return 2;
        domains.emplace_back(argv[i]);
    }
    return syncHosts(domains);
}
