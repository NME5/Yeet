#include "DatabaseService.h"
#include "Log.h"

#include <system_error>

namespace yeet {
namespace {
bool isDirectoryIfPresent(const std::filesystem::path& path, std::error_code& error) {
    const bool result = std::filesystem::is_directory(path, error);
    if (error == std::errc::no_such_file_or_directory) {
        error.clear();
        return false;
    }
    return result;
}

bool isRegularFileIfPresent(const std::filesystem::path& path, std::error_code& error) {
    const bool result = std::filesystem::is_regular_file(path, error);
    if (error == std::errc::no_such_file_or_directory) {
        error.clear();
        return false;
    }
    return result;
}

bool hasInitializedData(const ServiceConfig& config, const std::filesystem::path& directory,
                        std::error_code& error) {
    if (config.name == L"postgresql")
        return isRegularFileIfPresent(directory / L"PG_VERSION", error);
    const bool systemDirectory = isDirectoryIfPresent(directory / L"mysql", error);
    return systemDirectory && !error && isRegularFileIfPresent(directory / L"ibdata1", error);
}

bool initializeMySql(const ServiceConfig& config, const std::filesystem::path& directory, HANDLE job,
                     std::wstring& message) {
    const auto logDirectory = std::filesystem::path(config.workingDirectory) / L"logs";
    std::error_code error;
    std::filesystem::create_directories(logDirectory, error);
    if (error) {
        message = L"Could not create MySQL initialization logs: " + logDirectory.wstring() + L"\n" +
            win32Error(static_cast<DWORD>(error.value()));
        return false;
    }
    const auto stdoutLog = (logDirectory / L"yeet-mysql-init-stdout.log").wstring();
    const auto stderrLog = (logDirectory / L"yeet-mysql-init-stderr.log").wstring();
    const std::wstring arguments = L"--basedir=\"" + config.workingDirectory +
        L"\" --initialize-insecure --datadir=\"" + directory.wstring() + L"\" --console";
    logEvent(L"[INFO] Initializing MySQL data for version " + config.version + L".");

    Process initializer;
    DWORD processError = ERROR_SUCCESS;
    if (!initializer.start(config.executable, arguments, config.workingDirectory, processError,
                           job, stdoutLog, stderrLog)) {
        message = L"Could not start MySQL's first-run initialization.\n" + win32Error(processError) +
            L"\nSee " + stderrLog + L".";
        return false;
    }

    DWORD exitCode = 0;
    if (!initializer.waitForExit(180000, exitCode, processError)) {
        const DWORD waitError = processError;
        DWORD stopError = ERROR_SUCCESS;
        const bool stopped = initializer.stop(5000, stopError);
        message = L"MySQL first-run initialization timed out.\n" + win32Error(waitError) +
            L"\nSee " + stderrLog + L".";
        if (!stopped)
            message += L"\nYeet could not stop the initialization process: " + win32Error(stopError);
        return false;
    }
    if (exitCode != 0) {
        message = L"MySQL first-run initialization failed with exit code " + std::to_wstring(exitCode) +
            L". See " + stderrLog + L".";
        return false;
    }

    error.clear();
    if (!hasInitializedData(config, directory, error)) {
        message = L"MySQL initialization finished, but its data files could not be verified.\nSee " +
            stderrLog + L".";
        if (error)
            message += L"\n" + win32Error(static_cast<DWORD>(error.value()));
        return false;
    }
    logEvent(L"[INFO] MySQL data initialized. The local root account has no password yet.");
    return true;
}
}

bool DatabaseService::ensureInitialized(const ServiceConfig& config, std::wstring& message, HANDLE job) {
    message.clear();
    const auto directory = std::filesystem::path(config.dataDirectory);
    std::error_code error;
    const bool directoryExists = std::filesystem::exists(directory, error);
    if (error) {
        message = L"Could not inspect database data directory: " + config.dataDirectory + L"\n" +
            win32Error(static_cast<DWORD>(error.value()));
        return false;
    }
    bool incompleteExistingData = false;
    if (directoryExists) {
        error.clear();
        if (!std::filesystem::is_directory(directory, error)) {
            message = L"Database data path is not a directory: " + config.dataDirectory;
            if (error)
                message += L"\n" + win32Error(static_cast<DWORD>(error.value()));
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

    error.clear();
    std::filesystem::create_directories(directory, error);
    if (error) {
        message = L"Could not create database data directory: " + config.dataDirectory + L"\n" +
            win32Error(static_cast<DWORD>(error.value()));
        return false;
    }

    error.clear();
    if (hasInitializedData(config, directory, error))
        return true;
    if (error) {
        message = L"Could not inspect database data directory: " + config.dataDirectory + L"\n" +
            win32Error(static_cast<DWORD>(error.value()));
        return false;
    }
    if (config.name == L"mysql" && !incompleteExistingData)
        return initializeMySql(config, directory, job, message);

    if (config.name == L"postgresql")
        message = L"PostgreSQL data is not initialized. Run initdb -D \"" + config.dataDirectory + L"\" -U postgres first.";
    else if (config.name == L"mariadb")
        message = L"MariaDB data is not initialized. Run mariadb-install-db.exe --datadir=\"" +
            config.dataDirectory + L"\" from its bin folder first.";
    else
        message = L"MySQL data is not initialized. Yeet only initializes a new or empty data directory automatically.";
    if (incompleteExistingData)
        message += L"\nThe existing directory contains data but is incomplete; review or back it up before initializing.";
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
