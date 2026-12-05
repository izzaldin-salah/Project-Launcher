#include "ide_launcher.hpp"
#include "win32_utils.hpp"
#include <windows.h>
#include <shellapi.h>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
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

    // Verify deterministic detection for Antigravity IDE and Zed across isolated LOCALAPPDATA / PATH fixtures.
    {
        auto read_env = [](const wchar_t* name) -> std::wstring {
            const wchar_t* v = _wgetenv(name);
            return v ? std::wstring(v) : std::wstring{};
        };
        const auto saved_local = read_env(L"LOCALAPPDATA");
        const auto saved_pf = read_env(L"ProgramFiles");
        const auto saved_pf86 = read_env(L"ProgramFiles(x86)");
        const auto saved_profile = read_env(L"USERPROFILE");
        const auto saved_path = read_env(L"PATH");
        struct EnvGuard {
            std::wstring local, pf, pf86, profile, path;
            ~EnvGuard() {
                _wputenv_s(L"LOCALAPPDATA", local.c_str());
                _wputenv_s(L"ProgramFiles", pf.c_str());
                _wputenv_s(L"ProgramFiles(x86)", pf86.c_str());
                _wputenv_s(L"USERPROFILE", profile.c_str());
                _wputenv_s(L"PATH", path.c_str());
            }
        } env_guard{saved_local, saved_pf, saved_pf86, saved_profile, saved_path};

        const auto env_root = root / "env-detectors";
        const auto fake_local = env_root / "local";
        const auto fake_pf = env_root / "pf";
        const auto fake_bin = env_root / "path-ag" / "bin";
        const auto fake_zed_bin = fake_local / "Programs" / "Zed" / "bin";
        const auto fake_ag_exe = env_root / "path-ag" / L"Antigravity IDE.exe";
        const auto fake_zed_exe = fake_local / "Programs" / "Zed" / L"Zed.exe";
        std::filesystem::create_directories(fake_bin);
        std::filesystem::create_directories(fake_zed_bin);
        std::filesystem::create_directories(fake_pf);
        { std::ofstream cli(fake_bin / "antigravity-ide.cmd"); cli << "@exit /b 0"; }
        std::filesystem::copy_file(self, fake_ag_exe);
        std::filesystem::copy_file(self, fake_zed_exe);
        std::filesystem::copy_file(self, fake_zed_bin / L"zed.exe");

        _wputenv_s(L"LOCALAPPDATA", fake_local.wstring().c_str());
        _wputenv_s(L"ProgramFiles", fake_pf.wstring().c_str());
        _wputenv_s(L"ProgramFiles(x86)", fake_pf.wstring().c_str());
        _wputenv_s(L"USERPROFILE", env_root.wstring().c_str());
        _wputenv_s(L"PATH", (fake_bin.wstring() + L";" + fake_zed_bin.wstring()).c_str());

        const auto ides = IDELauncher::get_available_ides();
        auto find_ide = [&](const std::string& name) -> std::optional<DetectedIDE> {
            for (const auto& item : ides) if (item.name == name) return item;
            return std::nullopt;
        };
        const auto ag_ide = find_ide("Antigravity IDE");
        const auto zed = find_ide("Zed");
        CHECK(ag_ide && ag_ide->is_available && Win32Utils::same_path(ag_ide->exe_path, fake_ag_exe.wstring()));
        CHECK(zed && zed->is_available && Win32Utils::same_path(zed->exe_path, fake_zed_exe.wstring()));
    }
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
