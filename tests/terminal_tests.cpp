#include "terminal_launcher.hpp"
#include "ide_launcher.hpp"
#include "win32_utils.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)
int main() {
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        (L"Terminal ' space \u0645\u0634\u0631\u0648\u0639 " + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(root);
    wchar_t self[32768]{}; GetModuleFileNameW(nullptr, self, 32768);
    const auto helper = (std::filesystem::path(self).parent_path() / "process_fixture.exe").wstring();
    const auto report = root / "result.txt";
    const auto args = L"--echo " + IDELauncher::quote_argument(report.wstring()) + L" \"{path}\" \"{command}\"";
    std::string error;
    const auto plan = TerminalLauncher::prepare(root.wstring(), helper, args, L"npm run dev & echo quoted", L"", error);
    CHECK(plan && plan->directory == root.wstring());
    CHECK(plan->arguments.size() == 4 && plan->arguments[2] == root.wstring() && plan->arguments[3] == L"npm run dev & echo quoted");
    const auto run = ProcessRunner::capture(*plan, std::chrono::seconds(2));
    CHECK(run.exit_code == 0);
    std::ifstream file(report); std::string directory, passed_path, command;
    std::getline(file, directory); std::getline(file, passed_path); std::getline(file, command); file.close();
    CHECK(directory == Win32Utils::to_utf8(root.wstring()) && passed_path == directory && command == "npm run dev & echo quoted");
    const auto fallback = TerminalLauncher::prepare(root.wstring(), L"", L"", L"", L"", error);
    CHECK(fallback && fallback->executable.find(L"powershell.exe") != std::wstring::npos);
    const auto wt_powershell = TerminalLauncher::prepare(root.wstring(), L"", L"", L"", helper, error, "powershell");
    CHECK(wt_powershell && wt_powershell->executable == helper && wt_powershell->arguments.size() >= 3
        && wt_powershell->arguments[0] == L"-d" && wt_powershell->arguments[1] == root.wstring()
        && wt_powershell->arguments[2].find(L"powershell.exe") != std::wstring::npos);
    const auto terminal = TerminalLauncher::prepare(root.wstring(), L"", L"", L"npm run dev", helper, error);
    CHECK(terminal && terminal->executable == helper && terminal->arguments[0] == L"-d" && terminal->arguments[1] == root.wstring());
    const auto cmd_direct = TerminalLauncher::prepare(root.wstring(), L"", L"", L"", L"", error, "cmd");
    CHECK(cmd_direct && cmd_direct->executable.find(L"cmd.exe") != std::wstring::npos && cmd_direct->arguments.empty()
        && cmd_direct->shell_command.empty() && cmd_direct->directory == root.wstring());
    const auto wt_cmd = TerminalLauncher::prepare(root.wstring(), L"", L"", L"", helper, error, "cmd");
    CHECK(wt_cmd && wt_cmd->executable == helper && wt_cmd->arguments.size() == 3
        && wt_cmd->arguments[0] == L"-d" && wt_cmd->arguments[1] == root.wstring()
        && wt_cmd->arguments[2].find(L"cmd.exe") != std::wstring::npos);
    const auto wt_cmd_run = TerminalLauncher::prepare(root.wstring(), L"", L"", L"npm run dev", helper, error, "cmd");
    CHECK(wt_cmd_run && wt_cmd_run->executable == helper && wt_cmd_run->arguments[0] == L"-d" && wt_cmd_run->arguments[1] == root.wstring()
        && std::find(wt_cmd_run->arguments.begin(), wt_cmd_run->arguments.end(), L"-NoExit") == wt_cmd_run->arguments.end());
    const auto custom_overrides_cmd = TerminalLauncher::prepare(root.wstring(), helper, args, L"npm run dev", L"", error, "cmd");
    CHECK(custom_overrides_cmd && custom_overrides_cmd->executable == helper);
    CHECK(!TerminalLauncher::prepare(root.wstring(), helper, L"{path}", L"npm run dev", L"", error));
    CHECK(!error.empty());
    SetEnvironmentVariableW(L"LAUNCHER_REMOVE_ENV", L"inherited");
    const auto environment = ProcessRunner::capture({helper, {L"--environment", L"LAUNCHER_REMOVE_ENV"}, root.wstring(),
        {{L"LAUNCHER_REMOVE_ENV", L""}}, {}}, std::chrono::seconds(2));
    SetEnvironmentVariableW(L"LAUNCHER_REMOVE_ENV", nullptr);
    CHECK(environment.exit_code == 0 && environment.output == "<absent>");
    const auto encoded_report = root / "encoded.txt";
    const auto encoded_command = IDELauncher::quote_argument(helper) + L" --echo " + IDELauncher::quote_argument(encoded_report.wstring())
        + L" \"quoted & value\" \"O'Brien\" \"\u0645\u0634\u0631\u0648\u0639\"";
    auto encoded_plan = TerminalLauncher::prepare(root.wstring(), L"", L"", encoded_command, L"", error);
    CHECK(encoded_plan);
    auto& encoded_args = encoded_plan->arguments;
    std::erase(encoded_args, L"-NoExit");
    encoded_args.insert(encoded_args.begin(), {L"-NoProfile", L"-NonInteractive"});
    const auto encoded_result = ProcessRunner::capture(*encoded_plan, std::chrono::seconds(8));
    if (encoded_result.exit_code || !encoded_result.error.empty()) std::cerr << encoded_result.error << '\n' << encoded_result.output << '\n';
    CHECK(encoded_result.exit_code == 0 && encoded_result.error.empty());
    std::ifstream encoded_file(encoded_report);
    std::string actual_cwd, actual_quoted, actual_apostrophe, actual_unicode;
    std::getline(encoded_file, actual_cwd); std::getline(encoded_file, actual_quoted);
    std::getline(encoded_file, actual_apostrophe); std::getline(encoded_file, actual_unicode); encoded_file.close();
    CHECK(actual_cwd == Win32Utils::to_utf8(root.wstring()) && actual_quoted == "quoted & value"
        && actual_apostrophe == "O'Brien" && actual_unicode == Win32Utils::to_utf8(L"\u0645\u0634\u0631\u0648\u0639"));

    // Verify CMD plan with command (/D /S /K) executes Unicode, quotes, spaces, and apostrophes accurately.
    const auto cmd_report = root / "cmd.txt";
    const auto cmd_command = IDELauncher::quote_argument(helper) + L" --echo " + IDELauncher::quote_argument(cmd_report.wstring())
        + L" \"quoted & value\" \"O'Brien\" \"\u0645\u0634\u0631\u0648\u0639\"";
    auto cmd_plan = TerminalLauncher::prepare(root.wstring(), L"", L"", cmd_command, L"", error, "cmd");
    CHECK(cmd_plan && cmd_plan->executable.find(L"cmd.exe") != std::wstring::npos
        && cmd_plan->shell_command == cmd_command && cmd_plan->shell_keep_open);
    cmd_plan->shell_keep_open = false; // Use /C for non-interactive capture test.
    const auto cmd_result = ProcessRunner::capture(*cmd_plan, std::chrono::seconds(8));
    if (cmd_result.exit_code || !cmd_result.error.empty()) std::cerr << cmd_result.error << '\n' << cmd_result.output << '\n';
    CHECK(cmd_result.exit_code == 0 && cmd_result.error.empty());
    std::ifstream cmd_file(cmd_report);
    std::string cmd_cwd, cmd_quoted, cmd_apostrophe, cmd_unicode;
    std::getline(cmd_file, cmd_cwd); std::getline(cmd_file, cmd_quoted);
    std::getline(cmd_file, cmd_apostrophe); std::getline(cmd_file, cmd_unicode); cmd_file.close();
    CHECK(cmd_cwd == Win32Utils::to_utf8(root.wstring()) && cmd_quoted == "quoted & value"
        && cmd_apostrophe == "O'Brien" && cmd_unicode == Win32Utils::to_utf8(L"\u0645\u0634\u0631\u0648\u0639"));
    std::filesystem::remove_all(root);
    std::cout << "PASS: custom terminal argv/CWD with Unicode, spaces and quotes; Windows Terminal, PowerShell and CMD plans\n";
}
