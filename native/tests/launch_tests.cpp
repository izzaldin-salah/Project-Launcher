#include "ide_launcher.hpp"
#include "win32_utils.hpp"
#include <windows.h>
#include <shellapi.h>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)
int main() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc >= 3 && std::wstring(argv[1]) == L"--capture") {
        nlohmann::json args = nlohmann::json::array();
        for (int i = 3; i < argc; ++i) args.push_back(Win32Utils::to_utf8(argv[i]));
        std::ofstream output{std::filesystem::path(argv[2])};
        output << args.dump();
        LocalFree(argv);
        return 0;
    }
    LocalFree(argv);
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        ("launch-" + std::to_string(GetCurrentProcessId()));
    CHECK(!std::filesystem::exists(root));
    const auto project = root / L"Project \u0645\u0634\u0631\u0648\u0639";
    std::filesystem::create_directories(project);
    const auto output = root / "arguments.json";
    wchar_t self[32768] = {};
    CHECK(GetModuleFileNameW(nullptr, self, 32768));
    const auto editor = root / L"Editor with spaces.exe";
    std::filesystem::copy_file(self, editor);
    std::string error;
    const auto args = L"--capture " + IDELauncher::quote_argument(output.wstring()) + L" --new-window \"{path}\" {path}";
    CHECK(IDELauncher::launch("Fixture editor", project.wstring(), editor.wstring(), args, error));
    nlohmann::json captured;
    for (int i = 0; i < 100; ++i) {
        try { std::ifstream input(output); if (input) { input >> captured; break; } } catch (...) {}
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    CHECK(captured.is_array() && captured.size() == 3);
    CHECK(captured[0] == "--new-window");
    CHECK(captured[1] == Win32Utils::to_utf8(project.wstring()));
    CHECK(captured[2] == Win32Utils::to_utf8(project.wstring()));
    // Pure quoting round trips include a drive root and embedded argument quotes.
    for (const auto argument : {L"C:\\", L"a b\\", L"a\"b", L""}) {
        const auto command = L"probe " + IDELauncher::quote_argument(argument);
        auto parsed = CommandLineToArgvW(command.c_str(), &argc);
        CHECK(parsed && argc == 2 && std::wstring(parsed[1]) == argument);
        LocalFree(parsed);
    }
    CHECK(!IDELauncher::launch("Fixture editor", project.wstring(), L"missing.exe", L"", error));
    CHECK(!error.empty());
    { std::ofstream script(root / "editor.cmd"); script << "@exit /b 0"; }
    CHECK(!IDELauncher::launch("Fixture editor", project.wstring(), (root / "editor.cmd").wstring(), L"", error));
    std::filesystem::remove(output);
    // Child has closed its output before exit; allow Windows to release the image.
    std::error_code ec;
    for (int i = 0; i < 100; ++i) {
        if (std::filesystem::remove(editor, ec)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    std::filesystem::remove_all(root);
    std::cout << "PASS: asynchronous editor launch, Unicode/spaces, repeated path arguments, quoting and invalid editors\n";
}
