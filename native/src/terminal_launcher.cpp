#include "terminal_launcher.hpp"
#include "native_process.hpp"
#include <shellapi.h>
#include <filesystem>

namespace {
std::wstring literal(const std::wstring& value) {
    std::wstring result = L"'";
    for (const auto character : value) { result += character; if (character == '\'') result += character; }
    return result + L"'";
}
std::wstring encoded(const std::wstring& value) {
    constexpr wchar_t alphabet[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto bytes = reinterpret_cast<const unsigned char*>(value.data());
    const auto size = value.size() * sizeof(wchar_t);
    std::wstring result;
    for (size_t i = 0; i < size; i += 3) {
        const unsigned number = (unsigned(bytes[i]) << 16) | (i + 1 < size ? unsigned(bytes[i + 1]) << 8 : 0)
            | (i + 2 < size ? bytes[i + 2] : 0);
        result += alphabet[(number >> 18) & 63]; result += alphabet[(number >> 12) & 63];
        result += i + 1 < size ? alphabet[(number >> 6) & 63] : L'=';
        result += i + 2 < size ? alphabet[number & 63] : L'=';
    }
    return result;
}
}
TerminalLauncher::TerminalLauncher() : worker([this] { run(); }) {}
TerminalLauncher::~TerminalLauncher() {
    { std::lock_guard lock(mutex); stopping = true; requests.clear(); }
    changed.notify_one(); worker.join();
}
bool TerminalLauncher::launch(std::wstring directory, std::wstring executable, std::wstring arguments,
    std::wstring command, Completion completion, std::string shell) {
    { std::lock_guard lock(mutex);
      if (stopping || requests.size() >= 16) return false;
      requests.push_back({std::move(directory), std::move(executable), std::move(arguments), std::move(command),
          shell == "cmd" ? "cmd" : "powershell", std::move(completion)}); }
    changed.notify_one(); return true;
}
std::optional<ProcessCommand> TerminalLauncher::prepare(const std::wstring& directory, const std::wstring& executable,
    const std::wstring& arguments, const std::wstring& command, const std::wstring& windows_terminal, std::string& error,
    const std::string& shell) {
    error.clear();
    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec)) { error = "Project directory is missing or inaccessible."; return {}; }
    ProcessCommand result;
    result.directory = directory;
    if (!executable.empty()) {
        if (!std::filesystem::is_regular_file(executable, ec) || _wcsicmp(std::filesystem::path(executable).extension().c_str(), L".exe")) {
            error = "Choose an existing terminal .exe application in Settings."; return {};
        }
        result.executable = executable;
        if (!command.empty() && arguments.find(L"{command}") == std::wstring::npos) {
            error = "Custom terminal arguments need {command} to run a quick action."; return {};
        }
        int count = 0;
        auto tokens = CommandLineToArgvW((L"terminal " + arguments).c_str(), &count);
        if (!tokens) { error = "Terminal arguments could not be parsed."; return {}; }
        for (int index = 1; index < count; ++index) {
            const std::wstring token(tokens[index]);
            std::wstring expanded;
            for (size_t i = 0; i < token.size();) {
                if (token.compare(i, 6, L"{path}") == 0) { expanded += directory; i += 6; }
                else if (token.compare(i, 9, L"{command}") == 0) { expanded += command; i += 9; }
                else expanded += token[i++];
            }
            result.arguments.push_back(std::move(expanded));
        }
        LocalFree(tokens); return result;
    }
    const auto cmd = ProcessRunner::shell_executable();
    const auto powershell = (std::filesystem::path(cmd).parent_path() /
        L"WindowsPowerShell/v1.0/powershell.exe").wstring();
    const bool use_cmd = shell == "cmd";

    if (use_cmd) {
        if (command.empty()) {
            if (!windows_terminal.empty()) {
                result.executable = windows_terminal;
                result.arguments = {L"-d", directory, cmd};
            } else {
                result.executable = cmd;
            }
            return result;
        }
        if (windows_terminal.empty()) {
            result.executable = cmd;
            result.shell_command = command;
            result.shell_keep_open = true;
            return result;
        }
        auto script = L"Set-Location -LiteralPath " + literal(directory) + L";"
            + L"$p=New-Object System.Diagnostics.ProcessStartInfo; $p.FileName=" + literal(cmd)
            + L"; $p.Arguments=" + literal(L"/D /S /K \"" + command + L"\"")
            + L"; $p.WorkingDirectory=" + literal(directory)
            + L"; $p.UseShellExecute=$false; $child=[System.Diagnostics.Process]::Start($p); $child.WaitForExit();";
        result.executable = windows_terminal;
        result.arguments = {L"-d", directory, powershell, L"-NoLogo", L"-NoProfile", L"-NonInteractive",
            L"-EncodedCommand", encoded(script)};
        return result;
    }

    auto script = L"Set-Location -LiteralPath " + literal(directory) + L";";
    if (!command.empty()) {
        script += L"$p=New-Object System.Diagnostics.ProcessStartInfo; $p.FileName=" + literal(cmd)
            + L"; $p.Arguments=" + literal(L"/D /S /K \"" + command + L"\"")
            + L"; $p.WorkingDirectory=" + literal(directory)
            + L"; $p.UseShellExecute=$false; $child=[System.Diagnostics.Process]::Start($p); $child.WaitForExit();";
    }
    if (!windows_terminal.empty()) {
        result.executable = windows_terminal;
        result.arguments = {L"-d", directory, powershell, L"-NoLogo", L"-NoExit", L"-EncodedCommand", encoded(script)};
    } else {
        result.executable = powershell;
        result.arguments = {L"-NoLogo", L"-NoExit", L"-EncodedCommand", encoded(script)};
    }
    return result;
}
void TerminalLauncher::run() {
    for (;;) {
        Request request;
        { std::unique_lock lock(mutex); changed.wait(lock, [&] { return stopping || !requests.empty(); });
          if (stopping) return;
          request = std::move(requests.front()); requests.pop_front(); }
        std::string error;
        const auto plan = prepare(request.directory, request.executable, request.arguments,
            request.command, ProcessRunner::find_executable(L"wt.exe"), error, request.shell);
        bool success = false;
        if (plan) {
            auto line = NativeProcess::command_line(*plan);
            STARTUPINFOW startup{}; startup.cb = sizeof(startup);
            startup.dwFlags = STARTF_USESHOWWINDOW; startup.wShowWindow = SW_SHOWNORMAL;
            PROCESS_INFORMATION process{};
            success = CreateProcessW(plan->executable.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE,
                nullptr, plan->directory.c_str(), &startup, &process);
            if (success) { CloseHandle(process.hThread); CloseHandle(process.hProcess); }
            else error = "Windows could not open the terminal (error " + std::to_string(GetLastError()) + ").";
        }
        if (request.completion) request.completion(success, error);
    }
}
