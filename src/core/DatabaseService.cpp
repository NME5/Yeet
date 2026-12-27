#include "DatabaseService.h"
namespace yeet {
bool DatabaseService::initialized(const ServiceConfig& config, std::wstring& message) {
    const auto directory = std::filesystem::path(config.dataDirectory);
    std::error_code error;
    const bool directoryExists = std::filesystem::exists(directory, error);
    if (error) {
        message = L"Could not inspect database data directory: " + config.dataDirectory + L"\n" +
            win32Error(static_cast<DWORD>(error.value()));
        return false;
    }
    bool incompleteExistingData = false;
    if (directoryExists && std::filesystem::is_directory(directory, error)) {
        if (error) {
            message = L"Could not inspect database data directory: " + config.dataDirectory + L"\n" +
                win32Error(static_cast<DWORD>(error.value()));
            return false;
        }
        const std::filesystem::directory_iterator first(directory, error);
        if (error) {
            message = L"Could not inspect database data directory: " + config.dataDirectory + L"\n" +
                win32Error(static_cast<DWORD>(error.value()));
            return false;
        }
        incompleteExistingData = first != std::filesystem::directory_iterator{};
    }
    if (error) {
        message = L"Could not inspect database data directory: " + config.dataDirectory + L"\n" +
            win32Error(static_cast<DWORD>(error.value()));
        return false;
    }
    std::filesystem::create_directories(directory, error);
    if (error) {
        message = L"Could not create database data directory: " + config.dataDirectory + L"\n" +
            win32Error(static_cast<DWORD>(error.value()));
        return false;
    }
    bool initialized = false;
    if (config.name == L"postgresql") initialized = std::filesystem::is_regular_file(directory / L"PG_VERSION", error);
    else initialized = std::filesystem::is_directory(directory / L"mysql", error) &&
        std::filesystem::is_regular_file(directory / L"ibdata1", error);
    if (initialized) return true;
    if (config.name == L"postgresql") message = L"PostgreSQL data is not initialized. Run initdb -D \"" + config.dataDirectory + L"\" -U postgres first.";
    else if (config.name == L"mariadb") message = L"MariaDB data is not initialized. Run mariadb-install-db.exe --datadir=\"" + config.dataDirectory + L"\" from its bin folder first.";
    else message = L"MySQL data is not initialized. Run \"" + config.executable +
        L"\" --basedir=\"" + config.workingDirectory + L"\" --initialize-insecure --datadir=\"" +
        config.dataDirectory + L"\" --console first.";
    if (incompleteExistingData)
        message += L"\nThe existing directory contains data but is incomplete; review it before initializing.";
    return false;
}
bool DatabaseService::stop(const ServiceConfig& config, Process& process, std::wstring& message) {
    if (!std::filesystem::is_regular_file(config.gracefulExecutable)) {
        message = L"Graceful shutdown utility is missing: " + config.gracefulExecutable + L". Database was left running.";
        return false;
    }
    Process command;
    DWORD error = 0;
    if (!command.start(config.gracefulExecutable, config.gracefulArguments, config.workingDirectory, error)) {
        message = L"Could not request database shutdown. Database was left running.\n" + win32Error(error);
        return false;
    }
    DWORD code = 0;
    if (!command.waitForExit(15000, code, error)) {
        message = L"Database shutdown command timed out; database was left running.\n" + win32Error(error);
        return false;
    }
    if (code != 0) {
        message = L"Database shutdown command failed with exit code " + std::to_wstring(code) + L". Database was left running.";
        return false;
    }
    if (!process.waitForExit(10000, code, error)) {
        message = L"Database has not exited gracefully and remains managed. No forced kill was issued.\n" + win32Error(error);
        return false;
    }
    message = config.name + L" stopped gracefully.";
    return true;
}
}
