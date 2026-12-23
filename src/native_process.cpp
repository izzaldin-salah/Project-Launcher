#include "native_process.hpp"
#include "ide_launcher.hpp"
#include <algorithm>
#include <filesystem>
#include <thread>

namespace NativeProcess {
std::wstring command_line(const ProcessCommand& command) {
    auto line = IDELauncher::quote_argument(command.executable);
    if (!command.shell_command.empty()) {
        return line + (command.shell_keep_open ? L" /D /S /K \"" : L" /D /S /C \"") + command.shell_command + L"\"";
    }
    for (const auto& arg : command.arguments) line += L" " + IDELauncher::quote_argument(arg);
    return line;
}
static std::vector<wchar_t> environment_block(const ProcessCommand& command) {
    struct Less { bool operator()(const std::wstring& a, const std::wstring& b) const {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }};
    std::map<std::wstring, std::wstring, Less> values;
    auto inherited = GetEnvironmentStringsW();
    if (inherited) {
        for (auto entry = inherited; *entry; entry += wcslen(entry) + 1) {
            std::wstring value(entry);
            const auto equals = value.find('=', value.front() == '=' ? 1 : 0);
            if (equals != std::wstring::npos) values[value.substr(0, equals)] = value.substr(equals + 1);
        }
        FreeEnvironmentStringsW(inherited);
    }
    for (const auto& [key, value] : command.environment) {
        if (value.empty()) values.erase(key); else values[key] = value;
    }
    std::vector<wchar_t> result;
    for (const auto& [key, value] : values) {
        const auto entry = key + L"=" + value;
        result.insert(result.end(), entry.begin(), entry.end()); result.push_back(0);
    }
    result.push_back(0);
    return result;
}
bool spawn(const ProcessCommand& command, bool console, Child& child, std::string& error) {
    auto fail = [&](const char* operation) {
        error = std::string(operation) + " (Windows error " + std::to_string(GetLastError()) + ")."; return false;
    };
    std::error_code ec;
    if (command.directory.empty() || !std::filesystem::is_directory(command.directory, ec)) {
        error = "Working directory is missing or inaccessible."; return false;
    }
    if (command.executable.empty() || !std::filesystem::is_regular_file(command.executable, ec)) {
        error = "Executable is missing or inaccessible."; return false;
    }
    child.job.reset(CreateJobObjectW(nullptr, nullptr));
    if (!child.job) return fail("Could not create process job");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(child.job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return fail("Could not configure process-tree cleanup");
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE raw_read = nullptr, raw_write = nullptr;
    if (!CreatePipe(&raw_read, &raw_write, &security, 0)) return fail("Could not create output pipe");
    child.output.reset(raw_read);
    Handle writer(raw_write);
    if (!SetHandleInformation(raw_read, HANDLE_FLAG_INHERIT, 0)) return fail("Could not protect output pipe");
    Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr));
    if (!input) return fail("Could not create process input");
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<unsigned char> storage(bytes);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &bytes)) return fail("Could not initialize child handles");
    struct AttributeGuard {
        LPPROC_THREAD_ATTRIBUTE_LIST value;
        ~AttributeGuard() { DeleteProcThreadAttributeList(value); }
    } attribute_guard{attributes};
    HANDLE inherited[] = {writer.get(), input.get()};
    const bool handles_ready = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        inherited, sizeof(inherited), nullptr, nullptr);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.StartupInfo.wShowWindow = SW_HIDE;
    startup.StartupInfo.hStdInput = input.get();
    startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = writer.get();
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION process{};
    auto line = command_line(command);
    auto environment = environment_block(command);
    const DWORD flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED |
        (console ? CREATE_NEW_CONSOLE | CREATE_NEW_PROCESS_GROUP : CREATE_NO_WINDOW);
    const bool created = handles_ready && CreateProcessW(command.executable.c_str(), line.data(), nullptr, nullptr,
        TRUE, flags, environment.data(), command.directory.c_str(), &startup.StartupInfo, &process);
    const auto create_error = GetLastError();
    if (!created) { SetLastError(create_error); return fail("Could not start command"); }
    child.process.reset(process.hProcess); child.pid = process.dwProcessId;
    Handle thread(process.hThread);
    // Assign while suspended: no descendant can escape before we own the tree.
    if (!AssignProcessToJobObject(child.job.get(), child.process.get())) {
        const auto saved = GetLastError(); TerminateProcess(child.process.get(), 1);
        SetLastError(saved); return fail("Could not own the process tree");
    }
    writer.reset(); input.reset();
    if (ResumeThread(thread.get()) == DWORD(-1)) return fail("Could not resume command");
    return true;
}
bool graceful_stop(const std::wstring& helper, DWORD pid) {
    auto line = IDELauncher::quote_argument(helper) + L" --signal-group " + std::to_wstring(pid);
    STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.dwFlags = STARTF_USESHOWWINDOW; startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION signal{};
    if (!CreateProcessW(helper.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
        nullptr, nullptr, &startup, &signal)) return false;
    Handle process(signal.hProcess), thread(signal.hThread);
    if (WaitForSingleObject(process.get(), 750) != WAIT_OBJECT_0) { TerminateProcess(process.get(), 1); return false; }
    DWORD code = 1; GetExitCodeProcess(process.get(), &code); return code == 0;
}
bool has_processes(HANDLE job) {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
    return !QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &accounting, sizeof(accounting), nullptr)
        || accounting.ActiveProcesses != 0;
}
static bool wait_tree(HANDLE job, DWORD milliseconds) {
    const auto deadline = GetTickCount64() + milliseconds;
    size_t capacity = 64;
    std::vector<ULONG_PTR> storage(capacity + 2);
    auto list = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(storage.data());
    bool complete = QueryInformationJobObject(job, JobObjectBasicProcessIdList, list,
        static_cast<DWORD>(storage.size() * sizeof(ULONG_PTR)), nullptr);
    if (!complete && GetLastError() == ERROR_MORE_DATA && list->NumberOfAssignedProcesses <= 4096) {
        capacity = list->NumberOfAssignedProcesses;
        storage.resize(capacity + 2); list = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(storage.data());
        complete = QueryInformationJobObject(job, JobObjectBasicProcessIdList, list,
            static_cast<DWORD>(storage.size() * sizeof(ULONG_PTR)), nullptr);
    }
    if (!complete) return false;
    std::vector<Handle> processes;
    for (DWORD i = 0; i < list->NumberOfProcessIdsInList; ++i) {
        Handle process(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(list->ProcessIdList[i])));
        BOOL owned = FALSE;
        // Recheck ownership after opening the handle; a recycled/unrelated PID
        // is never signaled or terminated. Only the owning job is force-stopped.
        if (process && IsProcessInJob(process.get(), job, &owned) && owned) processes.push_back(std::move(process));
    }
    for (size_t offset = 0; offset < processes.size(); offset += MAXIMUM_WAIT_OBJECTS) {
        HANDLE handles[MAXIMUM_WAIT_OBJECTS]{};
        const auto count = std::min<size_t>(MAXIMUM_WAIT_OBJECTS, processes.size() - offset);
        for (size_t i = 0; i < count; ++i) handles[i] = processes[offset + i].get();
        const auto now = GetTickCount64();
        const auto remaining = now >= deadline ? 0 : static_cast<DWORD>(deadline - now);
        if (WaitForMultipleObjects(static_cast<DWORD>(count), handles, TRUE, remaining) != WAIT_OBJECT_0) return false;
    }
    return !has_processes(job);
}
bool stop_tree(Child& child, const std::wstring& helper) noexcept {
    try {
        if (graceful_stop(helper, child.pid) && wait_tree(child.job.get(), 1500)) return false;
    } catch (...) {
        // Even resource exhaustion must fall back to stopping this owned job.
    }
    TerminateJobObject(child.job.get(), 1);
    WaitForSingleObject(child.process.get(), 5000);
    return true;
}
}
std::wstring ProcessRunner::find_executable(const wchar_t* name) {
    const auto paths = _wgetenv(L"PATH");
    if (!paths) return {};
    const auto count = SearchPathW(paths, name, nullptr, 0, nullptr, nullptr);
    if (!count) return {};
    std::wstring result(count, 0);
    const auto size = SearchPathW(paths, name, nullptr, count, result.data(), nullptr);
    if (!size || size >= count) return {};
    result.resize(size); return result;
}
std::wstring ProcessRunner::shell_executable() {
    wchar_t path[MAX_PATH]{};
    if (!GetSystemDirectoryW(path, MAX_PATH)) return {};
    return std::wstring(path) + L"\\cmd.exe";
}
ProcessResult ProcessRunner::capture(const ProcessCommand& command, std::chrono::milliseconds timeout, HANDLE cancel) {
    ProcessResult result;
    NativeProcess::Child child;
    if (!NativeProcess::spawn(command, false, child, result.error)) return result;
    std::thread reader([&] {
        char buffer[4096]; DWORD count = 0;
        while (ReadFile(child.output.get(), buffer, sizeof(buffer), &count, nullptr) && count) {
            const auto retained = std::min<size_t>(count, 1024 * 1024 - result.output.size());
            result.output.append(buffer, retained);
            if (retained != count) result.truncated = true;
        }
    });
    HANDLE events[] = {child.process.get(), cancel};
    const auto wait = WaitForMultipleObjects(cancel ? 2 : 1, events, FALSE,
        static_cast<DWORD>(std::clamp<int64_t>(timeout.count(), 1, MAXDWORD - 1)));
    if (wait != WAIT_OBJECT_0) {
        result.timed_out = wait == WAIT_TIMEOUT;
        TerminateJobObject(child.job.get(), 1); WaitForSingleObject(child.process.get(), 5000);
        result.error = result.timed_out ? "Command timed out." : "Command cancelled.";
    }
    DWORD code = 1; GetExitCodeProcess(child.process.get(), &code); result.exit_code = code;
    child.job.reset(); // Kill descendants holding pipes after the root has exited.
    reader.join();
    return result;
}
static BOOL WINAPI ignore_signal(DWORD) { return TRUE; }
int ProcessRunner::signal_group(DWORD pid) {
    if (!pid) return 2;
    FreeConsole();
    if (!AttachConsole(pid)) return 2;
    SetConsoleCtrlHandler(ignore_signal, TRUE);
    const bool sent = GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, pid);
    if (sent) Sleep(30);
    FreeConsole(); return sent ? 0 : 3;
}
