#include "terminal_launcher.hpp"
#include "ide_launcher.hpp"
#include "win32_utils.hpp"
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
    const auto terminal = TerminalLauncher::prepare(root.wstring(), L"", L"", L"npm run dev", helper, error);
    CHECK(terminal && terminal->executable == helper && terminal->arguments[0] == L"-d" && terminal->arguments[1] == root.wstring());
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
    std::filesystem::remove_all(root);
    std::cout << "PASS: custom terminal argv/CWD with Unicode, spaces and quotes; Windows Terminal and PowerShell plans\n";
}
