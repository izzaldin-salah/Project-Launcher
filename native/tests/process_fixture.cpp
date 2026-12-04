#include "process_manager.hpp"
#include "ide_launcher.hpp"
#include "win32_utils.hpp"
#include <windows.h>
#include <shellapi.h>
#include <fstream>
#include <iostream>

namespace {
wchar_t graceful_marker[32768]{};
bool ignore_break = false;
BOOL WINAPI controlled_signal(DWORD signal) {
    if (signal != CTRL_BREAK_EVENT && signal != CTRL_C_EVENT) return FALSE;
    if (ignore_break) return TRUE;
    Sleep(150); // Make root-only waiting visibly too short for descendant cleanup.
    const auto file = CreateFileW(graceful_marker, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file != INVALID_HANDLE_VALUE) { DWORD written = 0; WriteFile(file, "graceful", 8, &written, nullptr); CloseHandle(file); }
    ExitProcess(0);
    return TRUE;
}
}

int main() {
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::wstring> argv(args, args + count); LocalFree(args);
    if (count == 3 && argv[1] == L"--signal-group") return ProcessRunner::signal_group(std::wcstoul(argv[2].c_str(), nullptr, 10));
    if (count > 1 && argv[1] == L"--no-optional-locks") {
        const auto started_name = _wgetenv(L"LAUNCHER_GIT_STARTED"), release_name = _wgetenv(L"LAUNCHER_GIT_RELEASE");
        if (!started_name || !release_name) return 3;
        const auto started = OpenEventW(EVENT_MODIFY_STATE, FALSE, started_name);
        const auto release = OpenEventW(SYNCHRONIZE, FALSE, release_name);
        if (!started || !release) return 3;
        SetEvent(started);
        const auto waited = WaitForSingleObject(release, 10000);
        CloseHandle(started); CloseHandle(release);
        if (waited != WAIT_OBJECT_0) return 4;
        constexpr char status[] = "## main\0";
        std::cout.write(status, sizeof(status) - 1); return 0;
    }
    if (count == 3 && argv[1] == L"--environment") {
        const auto value = _wgetenv(argv[2].c_str());
        std::cout << (value ? Win32Utils::to_utf8(value) : "<absent>"); return 0;
    }
    if ((count == 3 && argv[1] == L"--ignore-break") || (count == 4 && argv[1] == L"--graceful")) {
        ignore_break = argv[1] == L"--ignore-break";
        if (!ignore_break) wcsncpy_s(graceful_marker, argv[2].c_str(), _TRUNCATE);
        SetConsoleCtrlHandler(controlled_signal, TRUE);
        { std::ofstream ready{std::filesystem::path(argv.back())}; ready << "ready"; }
        Sleep(INFINITE); return 0;
    }
    if (count >= 2 && argv[1] == L"--hang") { Sleep(INFINITE); return 0; }
    if (count == 3 && argv[1] == L"--stream") {
        const auto wake = OpenEventW(SYNCHRONIZE, FALSE, argv[2].c_str());
        if (!wake) return 3;
        std::cout << "\x1b[32mLocal: http://localhost:54321\x1b[0m\nServer ready\n" << std::flush;
        unsigned sequence = 0;
        while (WaitForSingleObject(wake, INFINITE) == WAIT_OBJECT_0)
            std::cout << "Controlled output " << ++sequence << '\n' << std::flush;
        CloseHandle(wake); return 0;
    }
    if (count >= 2 && argv[1] == L"--output") {
        std::cout << "\x1b[32mLocal: http://localhost:54321\x1b[0m\n" << std::flush;
        if (count >= 3) for (int i = 0; i < 10000; ++i) std::cout << "Some recent output from the managed action 0123456789\n";
        Sleep(INFINITE); return 0;
    }
    if ((count == 3 && argv[1] == L"--tree") || (count == 4 && argv[1] == L"--tree-ignore") ||
        (count == 5 && argv[1] == L"--tree-graceful")) {
        auto command = IDELauncher::quote_argument(argv[0]) + L" --hang";
        if (argv[1] == L"--tree-ignore") command = IDELauncher::quote_argument(argv[0]) + L" --ignore-break " + IDELauncher::quote_argument(argv[3]);
        if (argv[1] == L"--tree-graceful") command = IDELauncher::quote_argument(argv[0]) + L" --graceful " +
            IDELauncher::quote_argument(argv[3]) + L" " + IDELauncher::quote_argument(argv[4]);
        auto mutable_command = command;
        STARTUPINFOW startup{}; startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(argv[0].c_str(), mutable_command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child)) return 3;
        std::ofstream file{std::filesystem::path(argv[2])}; file << child.dwProcessId; file.close();
        CloseHandle(child.hThread); CloseHandle(child.hProcess);
        Sleep(INFINITE); return 0;
    }
    if (count >= 3 && argv[1] == L"--echo") {
        wchar_t directory[32768]{}; GetCurrentDirectoryW(32768, directory);
        std::ofstream file{std::filesystem::path(argv[2])};
        file << Win32Utils::to_utf8(directory) << '\n';
        for (int i = 3; i < count; ++i) file << Win32Utils::to_utf8(argv[i]) << '\n';
        return 0;
    }
    if (count >= 2 && argv[1] == L"--fail") { std::cerr << "controlled failure\n"; return 17; }
    std::cout << "helper completed\n";
}
