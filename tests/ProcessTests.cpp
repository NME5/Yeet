#include "Process.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Test-only lifetime guard: failures must not strand the children the test made.
struct Child {
    yeet::Process process;
    ~Child() {
        DWORD error = 0;
        process.stop(5000, error);
    }
};

struct TestDirectory {
    std::wstring path;
    std::wstring executable;
    explicit TestDirectory(const std::wstring& source) {
        path = source.substr(0, source.find_last_of(L'\\')) +
            L"\\Process test \u03A9 " + std::to_wstring(GetCurrentProcessId());
        require(CreateDirectoryW(path.c_str(), nullptr) != FALSE, "create test directory");
        executable = path + L"\\child with spaces.exe";
    }
    ~TestDirectory() {
        DeleteFileW(executable.c_str());
        DeleteFileW((path + L"\\stdout.log").c_str());
        DeleteFileW((path + L"\\stderr.log").c_str());
        DeleteFileW((path + L"\\job-stdout.log").c_str());
        DeleteFileW((path + L"\\job-stderr.log").c_str());
        RemoveDirectoryW(path.c_str());
    }
};

DWORD awaitExit(yeet::Process& process) {
    DWORD code = 0;
    DWORD error = 0;
    require(process.waitForExit(5000, code, error), "child exited within deadline");
    require(!process.isRunning(&error) && error == ERROR_SUCCESS, "completed child is stopped");
    return code;
}

} // namespace

int wmain(int argc, wchar_t** argv) {

    if (argc == 2 && std::wstring_view(argv[1]) == L"--wait") {
        Sleep(INFINITE);
        return 0;
    }
    if (argc == 2 && std::wstring_view(argv[1]) == L"--exit259") return 259;
    if (argc == 2 && std::wstring_view(argv[1]) == L"--probeenv") {
        wchar_t value[128]{};
        const DWORD length = GetEnvironmentVariableW(L"YEET_TEST_VALUE", value, static_cast<DWORD>(std::size(value)));
        wchar_t systemRoot[32768]{};
        const DWORD rootLength = GetEnvironmentVariableW(L"SystemRoot", systemRoot, static_cast<DWORD>(std::size(systemRoot)));
        constexpr char output[] = "stdout captured";
        constexpr char errors[] = "stderr captured";
        DWORD written = 0;
        const bool outOk = WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), output, sizeof(output) - 1, &written, nullptr) && written == sizeof(output) - 1;
        const bool errOk = WriteFile(GetStdHandle(STD_ERROR_HANDLE), errors, sizeof(errors) - 1, &written, nullptr) && written == sizeof(errors) - 1;
        return length == 9 && std::wstring_view(value) == L"from Yeet" && rootLength > 0 && outOk && errOk ? 0 : 12;
    }
    if (argc > 1 && std::wstring_view(argv[1]) == L"--probe") {
        wchar_t directory[32768]{};
        if (!GetCurrentDirectoryW(32768, directory)) return 10;
        return argc == 7 && std::wstring_view(argv[2]) == L"value with spaces" &&
            std::wstring_view(argv[3]).empty() && std::wstring_view(argv[4]) == L"quote\"end" &&
            std::wstring_view(argv[5]) == L"&|><" && std::wstring_view(argv[6]) == directory &&
            GetConsoleWindow() == nullptr ? 0 : 11;
    }

    static_assert(!std::is_copy_constructible_v<yeet::Process>);
    static_assert(std::is_nothrow_move_constructible_v<yeet::Process>);
    try {
        wchar_t module[32768]{};
        require(GetModuleFileNameW(nullptr, module, 32768) != 0, "locate test executable");
        TestDirectory directory(module);
        require(CopyFileW(module, directory.executable.c_str(), TRUE) != FALSE, "copy test child");

        yeet::UniqueHandle invalid(INVALID_HANDLE_VALUE);
        require(!invalid, "INVALID_HANDLE_VALUE must be rejected");
        invalid.reset(INVALID_HANDLE_VALUE);
        require(!invalid, "reset must reject INVALID_HANDLE_VALUE");
        DWORD error = 0;
        Child child;
        require(!child.process.isRunning(&error) && error == 0, "default process is stopped");
        require(child.process.stop(5000, error) && error == 0, "stop an empty process");
        require(!child.process.open(0, error) && error != 0, "invalid PID fails");
        require(!child.process.start(directory.path + L"\\missing.exe", L"", L"", error) &&
            error == ERROR_FILE_NOT_FOUND, "missing executable returns Win32 error 2");
        require(!child.process.start(L"", L"", L"", error) && error == ERROR_INVALID_PARAMETER,
            "empty executable rejected");
        require(!child.process.start(directory.executable, L"", directory.path + L"\\missing", error),
            "missing working directory fails");
        require(child.process.pid() == 0, "failed start leaves no PID");

        require(child.process.start(directory.executable, L"--wait", directory.path, error), "start");
        DWORD exitCode = 0;
        require(!child.process.waitForExit(0, exitCode, error) && error == ERROR_TIMEOUT,
            "bounded wait retains a running process");
        const DWORD originalPid = child.process.pid();
        const auto creation = child.process.creationTime(error);
        require(creation != 0 && error == 0 && child.process.isRunning(), "running identity");
        require(!child.process.start(directory.executable, L"--wait", L"", error) &&
            error == ERROR_ALREADY_EXISTS && child.process.pid() == originalPid, "double start preserves child");
        require(!child.process.open(originalPid, error) && error == ERROR_ALREADY_EXISTS,
            "open must not replace a live child");

        Child moved;
        moved.process = std::move(child.process);
        require(child.process.pid() == 0 && !child.process.isRunning() &&
            moved.process.pid() == originalPid, "move assignment transfers PID and handle");
        Child constructed{std::move(moved.process)};
        require(moved.process.pid() == 0 && !moved.process.isRunning(), "move constructor clears source");
        Child observer;
        require(observer.process.open(originalPid, error), "reopen explicitly owned child");
        require(observer.process.creationTime(error) == creation, "reopened identity matches");
        constructed.process.reset();
        require(observer.process.isRunning(), "reset releases handle without terminating child");
        require(observer.process.stop(5000, error), "stop reopened child");
        require(observer.process.pid() == 0 && observer.process.stop(5000, error), "idempotent stop");

        require(child.process.start(directory.executable, L"--wait", L"", error), "start for external exit");
        require(observer.process.open(child.process.pid(), error), "open external exit observer");
        require(observer.process.stop(5000, error), "external termination");
        require(!child.process.isRunning() && child.process.stop(5000, error), "observe external exit");

        require(child.process.start(directory.executable, L"--exit259", L"", error), "start immediate exit");
        require(awaitExit(child.process) == 259, "exit code 259 is not mistaken for STILL_ACTIVE");
        require(child.process.start(directory.executable, L"--exit259", L"", error), "restart exited process");
        require(awaitExit(child.process) == 259 && child.process.stop(5000, error), "reap early exit");

        const std::wstring arguments = L"--probe \"value with spaces\" \"\" \"quote\\\"end\" \"&|><\" \"" +
            directory.path + L"\"";
        require(child.process.start(directory.executable, arguments, directory.path, error), "argument probe");
        require(awaitExit(child.process) == 0, "Unicode/spaces path, argv, working directory and no console");
        child.process.reset();

        const auto stdoutPath = directory.path + L"\\stdout.log";
        const auto stderrPath = directory.path + L"\\stderr.log";
        require(child.process.start(directory.executable, L"--probeenv", directory.path, error, nullptr,
            stdoutPath, stderrPath, {L"YEET_TEST_VALUE=from Yeet"}), "start with explicit environment and output logs");
        require(awaitExit(child.process) == 0, "environment override and Windows environment inheritance");
        std::ifstream stdoutFile(stdoutPath, std::ios::binary);
        std::ifstream stderrFile(stderrPath, std::ios::binary);
        const std::string stdoutText((std::istreambuf_iterator<char>(stdoutFile)), {});
        const std::string stderrText((std::istreambuf_iterator<char>(stderrFile)), {});
        require(stdoutText == "stdout captured" && stderrText == "stderr captured", "restricted stdout/stderr handle inheritance");
        const auto jobStdoutPath = directory.path + L"\\job-stdout.log";
        const auto jobStderrPath = directory.path + L"\\job-stderr.log";
        yeet::UniqueHandle redirectedJob(CreateJobObjectW(nullptr, nullptr));
        require(static_cast<bool>(redirectedJob), "create redirected-process job");
        Child redirectedChild;
        require(redirectedChild.process.start(directory.executable, L"--probeenv", directory.path, error,
            redirectedJob.get(), jobStdoutPath, jobStderrPath, {L"YEET_TEST_VALUE=from Yeet"}),
            "start child with Job Object and redirected output together");
        require(awaitExit(redirectedChild.process) == 0, "job-assigned redirected child exits");
        std::ifstream jobStdoutFile(jobStdoutPath, std::ios::binary);
        std::ifstream jobStderrFile(jobStderrPath, std::ios::binary);
        const std::string jobStdoutText((std::istreambuf_iterator<char>(jobStdoutFile)), {});
        const std::string jobStderrText((std::istreambuf_iterator<char>(jobStderrFile)), {});
        require(jobStdoutText == "stdout captured" && jobStderrText == "stderr captured",
            "Job Object and restricted log handle inheritance work together");
        child.process.reset();

        yeet::UniqueHandle job(CreateJobObjectW(nullptr, nullptr));
        require(static_cast<bool>(job), "create crash-cleanup job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        require(SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)) != FALSE,
            "enable kill-on-close job limit");
        Child crashGuard;
        require(crashGuard.process.start(directory.executable, L"--wait", directory.path, error, job.get()),
            "assign suspended child to crash-cleanup job");
        job.reset();
        DWORD killedCode = 0;
        require(crashGuard.process.waitForExit(5000, killedCode, error), "closing the last job handle terminates its child");
        crashGuard.process.reset();

        const auto sharedJobName = L"Local\\Yeet.ProcessTest." + std::to_wstring(GetCurrentProcessId());
        yeet::UniqueHandle firstJob(CreateJobObjectW(nullptr, sharedJobName.c_str()));
        require(static_cast<bool>(firstJob), "create named shared job");
        Child sharedChild;
        require(sharedChild.process.start(directory.executable, L"--wait", directory.path, error, firstJob.get()),
            "assign child to named shared job");
        firstJob.reset();
        yeet::UniqueHandle reopenedJob(CreateJobObjectW(nullptr, sharedJobName.c_str()));
        require(static_cast<bool>(reopenedJob), "reopen named job while its child remains active");
        BOOL stillAssigned = FALSE;
        require(IsProcessInJob(sharedChild.process.nativeHandle(), reopenedJob.get(), &stillAssigned) != FALSE && !stillAssigned,
            "a later CLI command does not mistake a new empty job for the prior command's job");
        require(sharedChild.process.isRunning(), "closing a non-kill-on-close command job preserves its service child");
        require(sharedChild.process.stop(5000, error), "exact process identity can stop a child after its command job closes");
        sharedChild.process.reset();

        DWORD before = 0;
        require(GetProcessHandleCount(GetCurrentProcess(), &before) != FALSE, "initial handle count");
        for (int iteration = 0; iteration < 40; ++iteration) {
            require(child.process.start(directory.executable, L"--wait", L"", error), "repeated start");
            require(child.process.stop(5000, error), "repeated stop");
            require(child.process.stop(5000, error), "repeated empty stop");
        }
        DWORD after = 0;
        require(GetProcessHandleCount(GetCurrentProcess(), &after) != FALSE, "final handle count");
        require(after == before, "process/thread handles leaked across 40 cycles");
        std::cout << "PASS process lifecycle, identity, moves, environment, logs, Job Object and CLI persistence\n"
                  << "PASS 40 start/stop cycles: handle count " << before << " -> " << after << "\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << "\n";
        return 1;
    }
}
