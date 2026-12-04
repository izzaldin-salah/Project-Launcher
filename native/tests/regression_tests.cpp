#include "config.hpp"
#include "project_manager.hpp"
#include "win32_utils.hpp"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)

int main() {
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        ("regression-" + std::to_string(GetCurrentProcessId()));
    if (std::filesystem::exists(root)) return 2;
    std::filesystem::create_directories(root / L"projects" / L"Alpha");
    std::filesystem::create_directories(root / L"projects" / L"Beta");
    std::filesystem::create_directories(root / L"projects" / L"Alpha" / L"nested");
    const auto file = root / "settings.json";
    LauncherConfig cfg = LauncherConfig::load(file);
    cfg.projects_root = (root / L"projects").wstring();
    ProjectManager manager(cfg);
    CHECK(manager.get_total_count() == 2);
    const auto alpha = Win32Utils::to_utf8((root / L"projects" / L"Alpha").wstring());
    const auto beta = Win32Utils::to_utf8((root / L"projects" / L"Beta").wstring());
    const auto nickname = Win32Utils::to_utf8(L"\u041f\u0440\u043e\u0435\u043a\u0442");
    manager.set_nickname(alpha, nickname);
    CHECK(manager.filter(Win32Utils::to_utf8(L"\u041f\u0420\u041e\u0415\u041a\u0422"), "all").size() == 1);
    const auto initial = manager.filter(nickname, "all").front().initial;
    CHECK(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, initial.data(), static_cast<int>(initial.size()), nullptr, 0) > 0);
    manager.toggle_pin(alpha);
    CHECK(manager.filter("", "recent").empty());
    manager.record_launch(alpha);
    manager.record_launch(beta);
    const auto recent = manager.filter("", "recent");
    CHECK(recent.size() == 2 && recent.front().folder == "Beta");
    if (!cfg.save()) {
        std::cerr << "FAIL: settings save, Windows error " << GetLastError() << "\n";
        return 1;
    }
    const auto restored = LauncherConfig::load(file);
    CHECK(restored.get_nickname((root / L"projects" / L"Alpha" / L".").wstring()) == Win32Utils::to_wstring(nickname));
    CHECK(restored.is_working_now((root / L"projects" / L"Alpha").wstring()));
    CHECK(restored.recent_projects.size() == 2);
    // Antivirus/sync readers can temporarily deny replacement of the destination.
    HANDLE reader = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(reader != INVALID_HANDLE_VALUE);
    std::thread unlock([reader] { Sleep(60); CloseHandle(reader); });
    const bool after_sharing_conflict = cfg.save();
    unlock.join();
    CHECK(after_sharing_conflict);
    // First launch, malformed files and invalid field values recover in isolation.
    { std::ofstream out(file); out << "{broken"; }
    CHECK(LauncherConfig::load(file).view_mode == "grid");
    { std::ofstream out(file); out << R"({"view_mode":"bad","projects_root":""})"; }
    const auto recovered = LauncherConfig::load(file);
    CHECK(recovered.view_mode == "grid" && !recovered.projects_root.empty());
    std::filesystem::remove_all(root);
    std::cout << "PASS: Unicode names/search, recent order, normalized associations, isolated persistence and invalid settings\n";
}
