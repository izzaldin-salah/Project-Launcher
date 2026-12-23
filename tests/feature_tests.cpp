#include "config.hpp"
#include "local_url.hpp"
#include "win32_utils.hpp"
#include <filesystem>
#include <iostream>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)
int main() {
    const auto root = std::filesystem::current_path() / ".test-fixtures" / ("features-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(root);
    auto config = LauncherConfig::load(root / "settings.json");
    CHECK(config.terminal_shell == "powershell" && config.animations_enabled);
    const auto project = Win32Utils::normalize_path((root / L"Project space \u0645\u0634\u0631\u0648\u0639").wstring());
    config.animations_enabled = false;
    config.terminal_shell = "cmd";
    config.terminal_executable = L"C:\\Terminal space\\terminal.exe";
    config.terminal_arguments = L"--directory {path}";
    config.project_icons[project] = L"icons/test.png";
    config.project_actions[project] = {{"action-1", "Start dev", L"npm run dev", L"", true, true, "http://localhost:5173"}};
    config.nicknames[project] = L"My nickname";
    CHECK(config.save());
    const auto loaded = LauncherConfig::load(root / "settings.json");
    CHECK(!loaded.animations_enabled && loaded.terminal_shell == "cmd");
    CHECK(loaded.terminal_executable == config.terminal_executable);
    CHECK(loaded.terminal_arguments == config.terminal_arguments);
    CHECK(loaded.project_icons.at(project) == L"icons/test.png");
    CHECK(loaded.project_actions.at(project).front().command == L"npm run dev");
    CHECK(loaded.project_actions.at(project).front().managed && loaded.project_actions.at(project).front().server);
    CHECK(loaded.project_actions.at(project).front().manual_url == "http://localhost:5173");
    CHECK(loaded.get_nickname(project) == L"My nickname");
    auto unicode_action = loaded.project_actions.at(project).front();
    unicode_action.name = Win32Utils::to_utf8(std::wstring(200, L'\u0645'));
    CHECK(unicode_action.valid());
    unicode_action.name += "x"; CHECK(!unicode_action.valid());
    unicode_action.name = std::string("bad\0name", 8); CHECK(!unicode_action.valid());
    LocalUrlDetector detector;
    detector.append("\x1b[3"); detector.append("2mLocal: http://local"); detector.append("host:51");
    CHECK(detector.urls().empty());
    detector.append("73/\x1b[0m\nNetwork: http://192.168.1.8:5173\n");
    CHECK(detector.urls().size() == 2);
    CHECK(detector.preferred() && detector.preferred()->url == "http://localhost:5173/");
    CHECK(detector.output().find('\x1b') == std::string::npos);
    detector.append("http://localhost:5173/\nhttp://localhost.evil.example:5173\njavascript:alert(1)\n");
    CHECK(detector.urls().size() == 2);
    CHECK(!LocalUrlDetector::validate("file:///C:/secret") && !LocalUrlDetector::validate("http://user:pass@localhost:80"));
    CHECK(!LocalUrlDetector::validate("http://localhost:99999"));
    CHECK(LocalUrlDetector::validate("http://[::1]:3000")->local);
    CHECK(LocalUrlDetector::validate("http://0.0.0.0:4351")->url == "http://localhost:4351");
    CHECK(!LocalUrlDetector::validate("http://[fdnot-an-address]:8080"));
    CHECK(!LocalUrlDetector::validate("http://[fe80:xyz]:8080"));
    CHECK(LocalUrlDetector::validate("HTTP://[FD00::2]:8080", false));
    CHECK(LocalUrlDetector::validate("http://[::ffff:127.0.0.1]:8080", false)->local);
    CHECK(!LocalUrlDetector::validate("http://[2001:db8::1]:8080", false));
    CHECK(LocalUrlDetector::validate("http://[2001:db8::1]:8080", true));
    LocalUrlDetector uppercase;
    uppercase.append("Local: (HTTP://LOCALHOST:4567/path(test))\n");
    CHECK(uppercase.preferred() && uppercase.preferred()->url == "http://localhost:4567/path(test)");
    detector.append(std::string(100000, 'x'));
    CHECK(detector.output().size() <= LocalUrlDetector::output_limit);
    std::filesystem::remove_all(root);
    std::cout << "PASS: expansion profile round-trip and streamed ANSI/local URL detection\n";
}
