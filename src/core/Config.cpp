#include "Config.h"
#include "PhpService.h"
#include "Win32.h"
#include <fstream>
#include <set>
#include <string_view>

namespace yeet {
namespace {
// Schema-directed JSON: no recursion, implicit conversions, comments, or unknown
// fields. File size is bounded before allocation. Strings follow JSON escaping.
class Parser {
public:
    explicit Parser(std::wstring text) : text_(std::move(text)) {}
    AppConfig parse() {
        AppConfig result;
        take(L'{');
        if (string() != L"services") fail(L"Expected the services field");
        take(L':'); take(L'[');
        std::set<std::wstring> names;
        if (!accept(L']')) {
            do {
                ServiceConfig service;
                std::set<std::wstring> fields;
                take(L'{');
                if (!accept(L'}')) {
                    do {
                        auto key = string();
                        if (!fields.insert(key).second) fail(L"Duplicate field: " + key);
                        take(L':');
                        auto value = string();
                        if (key == L"name") service.name = value;
                        else if (key == L"executable") service.executable = value;
                        else if (key == L"workingDirectory") service.workingDirectory = value;
                        else if (key == L"arguments") service.arguments = value;
                        else fail(L"Unknown service field: " + key);
                    } while (accept(L','));
                    take(L'}');
                }
                for (const auto* field : {L"name", L"executable", L"workingDirectory"})
                    if (!fields.contains(field)) fail(L"Service is missing required field: " + std::wstring(field));
                if (service.name.empty() || service.executable.empty() || service.workingDirectory.empty())
                    fail(L"Service name, executable and workingDirectory must not be empty");
                if (!names.insert(service.name).second) fail(L"Duplicate service name: " + service.name);
                result.services.push_back(std::move(service));
            } while (accept(L','));
            take(L']');
        }
        take(L'}'); space();
        if (position_ != text_.size()) fail(L"Unexpected trailing content or root field");
        if (result.services.empty()) fail(L"services must contain at least one service");
        return result;
    }
private:
    [[noreturn]] void fail(const std::wstring& reason) const {
        size_t line = 1, column = 1;
        for (size_t i = 0; i < position_; ++i) {
            if (text_[i] == L'\n') { ++line; column = 1; } else ++column;
        }
        throw ConfigError{reason + L" (line " + std::to_wstring(line) + L", column " + std::to_wstring(column) + L")"};
    }
    void space() { while (position_ < text_.size() && (text_[position_] == L' ' || text_[position_] == L'\t' || text_[position_] == L'\r' || text_[position_] == L'\n')) ++position_; }
    bool accept(wchar_t c) { space(); if (position_ < text_.size() && text_[position_] == c) { ++position_; return true; } return false; }
    void take(wchar_t c) { if (!accept(c)) fail(L"Expected '" + std::wstring(1, c) + L"'"); }
    wchar_t hex() {
        unsigned value = 0;
        for (int i = 0; i < 4; ++i) {
            if (position_ == text_.size()) fail(L"Incomplete Unicode escape");
            const auto c = text_[position_++];
            value *= 16;
            if (c >= L'0' && c <= L'9') value += c - L'0';
            else if (c >= L'a' && c <= L'f') value += c - L'a' + 10;
            else if (c >= L'A' && c <= L'F') value += c - L'A' + 10;
            else fail(L"Invalid Unicode escape");
        }
        return static_cast<wchar_t>(value);
    }
    std::wstring string() {
        take(L'"'); std::wstring out;
        while (position_ < text_.size()) {
            auto c = text_[position_++];
            if (c == L'"') {
                for (size_t i = 0; i < out.size(); ++i) {
                    if (out[i] == 0) fail(L"NUL is not allowed in configuration values");
                    if (out[i] >= 0xD800 && out[i] <= 0xDBFF) {
                        if (++i == out.size() || out[i] < 0xDC00 || out[i] > 0xDFFF) fail(L"Unpaired Unicode surrogate");
                    } else if (out[i] >= 0xDC00 && out[i] <= 0xDFFF) fail(L"Unpaired Unicode surrogate");
                }
                return out;
            }
            if (c < 0x20) fail(L"Unescaped control character");
            if (c == L'\\') {
                if (position_ == text_.size()) fail(L"Incomplete string escape");
                c = text_[position_++];
                switch (c) {
                case L'"': case L'\\': case L'/': break;
                case L'b': c = L'\b'; break;
                case L'f': c = L'\f'; break;
                case L'n': c = L'\n'; break;
                case L'r': c = L'\r'; break;
                case L't': c = L'\t'; break;
                case L'u': c = hex(); break;
                default: fail(L"Invalid string escape");
                }
            }
            out.push_back(c);
        }
        fail(L"Unterminated string");
    }
    std::wstring text_;
    size_t position_ = 0;
};

std::wstring resolve(const std::filesystem::path& base, const std::wstring& value) {
    if (value.find_first_of(L"\"<>|?*\r\n\t") != std::wstring::npos)
        throw ConfigError{L"Invalid path: " + value};
    const std::filesystem::path path(value);
    if (!path.is_absolute() && path.has_root_path())
        throw ConfigError{L"Drive-relative and root-relative paths are not supported: " + value};
    return (path.is_absolute() ? path : base / path).lexically_normal().wstring();
}
}

std::filesystem::path ConfigLoader::defaultPath() {
    std::wstring module(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!size || size >= module.size()) throw ConfigError{L"Could not resolve Yeet's executable directory."};
    module.resize(size);
    return std::filesystem::path(module).parent_path() / L"yeet.json";
}

AppConfig ConfigLoader::load(const std::filesystem::path& file) {
    try {
        std::ifstream stream(file, std::ios::binary | std::ios::ate);
        if (!stream) throw ConfigError{L"Configuration file not found or unreadable"};
        const auto size = stream.tellg();
        if (size < 0 || size > 1024 * 1024) throw ConfigError{L"Configuration exceeds the 1 MiB limit or cannot be read"};
        std::string bytes(static_cast<size_t>(size), '\0');
        stream.seekg(0);
        if (!stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) throw ConfigError{L"Could not read configuration"};
        if (bytes.starts_with("\xEF\xBB\xBF")) bytes.erase(0, 3);
        const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
        if (!count) throw ConfigError{L"Configuration is empty or is not valid UTF-8"};
        std::wstring text(static_cast<size_t>(count), L'\0');
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), text.data(), count))
            throw ConfigError{L"Could not decode UTF-8 configuration"};
        auto config = Parser(std::move(text)).parse();
        for (auto& service : config.services) {
            if (service.name != L"nginx" && service.name != L"php") throw ConfigError{L"Unsupported service: " + service.name + L". Supported services: nginx, php."};
            service.executable = resolve(file.parent_path(), service.executable);
            service.workingDirectory = resolve(file.parent_path(), service.workingDirectory);
            // Lifecycle/path/PID options belong to the Nginx backend. Allow the
            // benign quiet switch, but never a configured -s, -t, or PID override.
            if (service.name == L"nginx" && !service.arguments.empty() && service.arguments != L"-q")
                throw ConfigError{L"nginx arguments must be empty or -q; lifecycle and path options are managed by Yeet."};
            if (service.name == L"php") static_cast<void>(PhpService::port(service.arguments));
        }
        return config;
    } catch (const ConfigError& error) {
        throw ConfigError{L"Failed to load Yeet configuration.\n" + file.wstring() + L"\n" + error.message};
    } catch (const std::filesystem::filesystem_error&) {
        throw ConfigError{L"Invalid filesystem path in configuration: " + file.wstring()};
    }
}
}
