#include "../src/config.hpp"
#include "../src/project_manager.hpp"
#include "../src/ide_launcher.hpp"
#include "../src/win32_utils.hpp"
#include "../src/fs_watcher.hpp"

#include <iostream>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <thread>
#include <chrono>

#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "FAIL: " << msg << " (" << #cond << ") at line " << __LINE__ << std::endl; \
            return 1; \
        } else { \
            std::cout << "  PASS: " << msg << std::endl; \
        } \
    } while (0)

int main() {
    std::cout << "========================================" << std::endl;
    std::cout << "Running Project Launcher Unit Test Suite" << std::endl;
    std::cout << "========================================" << std::endl;

    auto test_root = std::filesystem::current_path() / ".test-fixtures" /
        ("unit-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    TEST_ASSERT(!std::filesystem::exists(test_root), "Test fixture is isolated");
    std::filesystem::create_directories(test_root, ec);
    const auto config_file = test_root / "settings.json";

    // ----------------------------------------------------
    // Test 1: Configuration Save & Load
    // ----------------------------------------------------
    std::cout << "\n[Test 1] Configuration Persistence" << std::endl;
    {
        LauncherConfig cfg;
        cfg.settings_file = config_file;
        cfg.projects_root = test_root.wstring();
        cfg.default_ide = "Antigravity IDE";
        cfg.view_mode = "list";
        cfg.startup = true;
        cfg.global_shortcut = false;
        cfg.global_shortcut_keys = "Ctrl+Alt+L";
        cfg.minimize_to_tray = false;

        std::wstring p1 = test_root.wstring() + L"\\Project Alpha";
        cfg.set_nickname(p1, L"Super Alpha");
        cfg.set_working_now(p1, true);

        TEST_ASSERT(cfg.save(), "Save configuration to settings.json");

        auto loaded = LauncherConfig::load(config_file);
        TEST_ASSERT(loaded.default_ide == "Antigravity IDE", "Loaded default_ide is Antigravity IDE");
        TEST_ASSERT(loaded.view_mode == "list", "Loaded view_mode is list");
        TEST_ASSERT(loaded.startup == true, "Loaded startup is true");
        TEST_ASSERT(loaded.global_shortcut == false, "Loaded global_shortcut is false");
        TEST_ASSERT(loaded.global_shortcut_keys == "Ctrl+Alt+L", "Loaded global_shortcut_keys is Ctrl+Alt+L");
        TEST_ASSERT(loaded.minimize_to_tray == false, "Loaded minimize_to_tray is false");
        TEST_ASSERT(loaded.is_working_now(p1) == true, "Loaded working_now has Project Alpha");
        TEST_ASSERT(loaded.get_nickname(p1) == L"Super Alpha", "Loaded nickname is Super Alpha");

        // Remove nickname
        loaded.set_nickname(p1, L"");
        TEST_ASSERT(loaded.get_nickname(p1).empty(), "Nickname successfully removed");
    }

    // ----------------------------------------------------
    // Test 2: Project Manager & Discovery
    // ----------------------------------------------------
    std::cout << "\n[Test 2] Project Discovery & Tech Detection" << std::endl;
    {
        LauncherConfig cfg;
        cfg.settings_file = config_file;
        cfg.projects_root = test_root.wstring();

        // 1. Empty directory
        ProjectManager pm(cfg);
        TEST_ASSERT(pm.get_total_count() == 0, "Empty directory has 0 projects");

        // 2. Create projects with spaces and Unicode
        auto cpp_proj = test_root / "Modern C++ Engine 🚀";
        std::filesystem::create_directories(cpp_proj, ec);
        {
            std::ofstream f(cpp_proj / "CMakeLists.txt");
            f << "cmake_minimum_required(VERSION 3.20)\nproject(Engine)\n";
        }

        auto node_proj = test_root / "web-frontend";
        std::filesystem::create_directories(node_proj, ec);
        {
            std::ofstream f(node_proj / "package.json");
            f << "{\n  \"name\": \"web-frontend\",\n  \"dependencies\": { \"react\": \"^18.0.0\" }\n}\n";
        }

        auto rust_proj = test_root / "rust-service";
        std::filesystem::create_directories(rust_proj, ec);
        {
            std::ofstream f(rust_proj / "Cargo.toml");
            f << "[package]\nname = \"rust-service\"\nversion = \"0.1.0\"\n";
        }

        pm.scan_projects();
        TEST_ASSERT(pm.get_total_count() == 3, "Discovered 3 projects");

        auto all = pm.get_all_projects();
        bool found_cpp = false, found_react = false, found_rust = false;

        for (const auto& p : all) {
            if (p.folder == "Modern C++ Engine 🚀") {
                found_cpp = true;
                TEST_ASSERT(p.type == "C++", "Modern C++ Engine detected as C++");
                TEST_ASSERT(p.tag == "C++", "Modern C++ Engine has tag C++");
            } else if (p.folder == "web-frontend") {
                found_react = true;
                TEST_ASSERT(p.type == "React", "web-frontend detected as React");
                TEST_ASSERT(p.tag == "JS", "web-frontend has tag JS");
            } else if (p.folder == "rust-service") {
                found_rust = true;
                TEST_ASSERT(p.type == "Rust", "rust-service detected as Rust");
                TEST_ASSERT(p.tag == "RS", "rust-service has tag RS");
            }
        }

        TEST_ASSERT(found_cpp && found_react && found_rust, "All project types correctly identified");

        // ----------------------------------------------------
        // Test 3: Nicknames and Working Now
        // ----------------------------------------------------
        std::cout << "\n[Test 3] Nicknames & Working Now" << std::endl;
        pm.set_nickname(Win32Utils::to_utf8(cpp_proj.wstring()), "Apex Game Engine");
        TEST_ASSERT(pm.get_nickname(Win32Utils::to_utf8(cpp_proj.wstring())) == "Apex Game Engine", "Nickname assigned to C++ project");

        bool pin_res = pm.toggle_pin(Win32Utils::to_utf8(cpp_proj.wstring()));
        TEST_ASSERT(pin_res == true, "Project pinned to Working Now");
        TEST_ASSERT(pm.get_pinned_count() == 1, "Working Now count is 1");

        // ----------------------------------------------------
        // Test 4: Search Filtering
        // ----------------------------------------------------
        std::cout << "\n[Test 4] Instant Search Filtering" << std::endl;
        // Search by nickname
        auto filter1 = pm.filter("Apex", "all");
        TEST_ASSERT(filter1.size() == 1 && filter1[0].name == "Apex Game Engine", "Search matches nickname 'Apex'");

        // Search by original folder
        auto filter2 = pm.filter("Modern C++", "all");
        TEST_ASSERT(filter2.size() == 1, "Search matches original folder name 'Modern C++'");

        // Search by tech type
        auto filter3 = pm.filter("Rust", "all");
        TEST_ASSERT(filter3.size() == 1 && filter3[0].folder == "rust-service", "Search matches type 'Rust'");

        // Filter by section 'pinned'
        auto pinned_only = pm.filter("", "pinned");
        TEST_ASSERT(pinned_only.size() == 1 && pinned_only[0].name == "Apex Game Engine", "Section 'pinned' returns pinned project only");
    }

    // ----------------------------------------------------
    // Test 5: IDE Detection & Launch Validation
    // ----------------------------------------------------
    std::cout << "\n[Test 5] IDE Detection & Error Handling" << std::endl;
    {
        auto ides = IDELauncher::get_available_ides();
        TEST_ASSERT(!ides.empty(), "At least one IDE option returned");

        bool has_vsc = false, has_ag = false, has_ag_ide = false, has_cursor = false, has_zed = false, has_default = false;
        for (const auto& ide : ides) {
            if (ide.name == "Visual Studio Code") has_vsc = true;
            if (ide.name == "Antigravity") has_ag = true;
            if (ide.name == "Antigravity IDE") has_ag_ide = true;
            if (ide.name == "Cursor") has_cursor = true;
            if (ide.name == "Zed") has_zed = true;
            if (ide.name == "System default") has_default = true;
        }
        TEST_ASSERT(has_vsc && !has_ag && has_ag_ide && has_cursor && has_zed && has_default,
            "VS Code, Antigravity IDE, Cursor, Zed, and System Default detected in IDE list (without duplicate Antigravity)");

        // Test launch with invalid path
        std::string err;
        bool launch_bad_path = IDELauncher::launch("System default", L"C:\\NonExistent_Path_12345", L"", L"", err);
        TEST_ASSERT(!launch_bad_path, "Launching nonexistent path fails gracefully");
        TEST_ASSERT(!err.empty(), "Error message returned for invalid path");

        // Test launch with fake IDE name
        bool launch_fake_ide = IDELauncher::launch("FakeIDE_9999", test_root.wstring(), L"C:\\fake_ide.exe", L"", err);
        TEST_ASSERT(!launch_fake_ide, "Launching fake IDE fails gracefully");
    }

    // ----------------------------------------------------
    // Test 6: Win32 Utilities (Clipboard & String Conversion)
    // ----------------------------------------------------
    std::cout << "\n[Test 6] Win32 Clipboard & Conversions" << std::endl;
    {
        std::wstring test_wstr = L"C:\\Users\\Alex\\Documents\\PROJECTS\\Project Alpha 🚀";
        std::string utf8_str = Win32Utils::to_utf8(test_wstr);
        std::wstring round_trip = Win32Utils::to_wstring(utf8_str);
        TEST_ASSERT(test_wstr == round_trip, "Unicode UTF-8 / UTF-16 round trip conversion preserves text");

        TEST_ASSERT(!Win32Utils::copy_to_clipboard(test_wstr), "Clipboard rejects missing window owner safely");

        std::wstring current_user = Win32Utils::get_current_user_name();
        TEST_ASSERT(!current_user.empty(), "Current user name retrieved successfully");
    }

    // ----------------------------------------------------
    // Test 7: Filesystem Watcher Event Trigger
    // ----------------------------------------------------
    std::cout << "\n[Test 7] Filesystem Watcher Event Trigger" << std::endl;
    {
        std::atomic<bool> event_fired{false};
        FsWatcher watcher([&]() {
            event_fired = true;
        });

        watcher.start(test_root.wstring());
        std::this_thread::sleep_for(std::chrono::milliseconds(150));

        // Create a new directory
        auto new_folder = test_root / "dynamic-new-folder";
        std::filesystem::create_directories(new_folder, ec);

        // Wait up to 3000ms for event
        for (int i = 0; i < 30; ++i) {
            if (event_fired) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        watcher.stop();
        TEST_ASSERT(event_fired == true, "Filesystem watcher detected directory creation");
    }

    // ----------------------------------------------------
    // Test 8: Win32 Tray Icon Handling & Global Hotkey Parsing
    // ----------------------------------------------------
    std::cout << "\n[Test 8] Win32 Tray Icon & Global Hotkey Parsing" << std::endl;
    {
        bool removed = Win32Utils::remove_tray_icon(nullptr);
        TEST_ASSERT(!removed, "remove_tray_icon on null HWND returns false safely");

        Win32Utils::GlobalHotkey hk;
        TEST_ASSERT(Win32Utils::parse_global_hotkey("ctrl+shift+p", hk)
            && hk.canonical == "Ctrl+Shift+P" && hk.vk == 'P' && hk.modifiers == (MOD_CONTROL | MOD_SHIFT),
            "parse_global_hotkey normalizes Ctrl+Shift+P");
        TEST_ASSERT(Win32Utils::parse_global_hotkey("Alt+Space", hk)
            && hk.canonical == "Alt+Space" && hk.vk == VK_SPACE && hk.modifiers == MOD_ALT,
            "parse_global_hotkey parses Alt+Space");
        TEST_ASSERT(Win32Utils::parse_global_hotkey("Ctrl+Alt+f9", hk)
            && hk.canonical == "Ctrl+Alt+F9" && hk.vk == VK_F9 && hk.modifiers == (MOD_CONTROL | MOD_ALT),
            "parse_global_hotkey parses function keys");
        TEST_ASSERT(!Win32Utils::parse_global_hotkey("Shift+P", hk),
            "parse_global_hotkey rejects Shift-only shortcuts");
        TEST_ASSERT(!Win32Utils::parse_global_hotkey("P", hk),
            "parse_global_hotkey rejects bare keys without Ctrl or Alt");

        bool mod_only = false;
        TEST_ASSERT(!Win32Utils::build_global_hotkey_from_event(true, false, false, "\x11", hk, mod_only) && mod_only,
            "build_global_hotkey_from_event ignores bare modifier keydown");
        TEST_ASSERT(!Win32Utils::build_global_hotkey_from_event(false, false, true, "P", hk, mod_only) && !mod_only,
            "build_global_hotkey_from_event rejects Shift+letter");
        TEST_ASSERT(Win32Utils::build_global_hotkey_from_event(true, true, false, "l", hk, mod_only)
            && !mod_only && hk.canonical == "Ctrl+Alt+L",
            "build_global_hotkey_from_event builds Ctrl+Alt+L");
        TEST_ASSERT(Win32Utils::build_global_hotkey_from_event(true, false, true, "!", hk, mod_only)
            && hk.canonical == "Ctrl+Shift+1" && hk.vk == '1',
            "build_global_hotkey_from_event maps shifted US punctuation back to base key");
        TEST_ASSERT(Win32Utils::build_global_hotkey_from_event(false, true, false, " ", hk, mod_only)
            && hk.canonical == "Alt+Space" && hk.vk == VK_SPACE,
            "build_global_hotkey_from_event maps Space");
        // F9 is U+F70C -> UTF-8 EF 9C 8C
        TEST_ASSERT(Win32Utils::build_global_hotkey_from_event(true, false, true, "\xEF\x9C\x8C", hk, mod_only)
            && hk.canonical == "Ctrl+Shift+F9" && hk.vk == VK_F9,
            "build_global_hotkey_from_event maps Slint PUA F9");

        // Invalid saved shortcut falls back safely to Ctrl+Shift+P
        const auto bad_cfg_file = test_root / "bad-shortcut.json";
        {
            std::ofstream out(bad_cfg_file);
            out << R"({"global_shortcut_keys":"Shift+A"})";
        }
        const auto bad_loaded = LauncherConfig::load(bad_cfg_file);
        TEST_ASSERT(bad_loaded.global_shortcut_keys == "Ctrl+Shift+P",
            "Invalid persisted global_shortcut_keys falls back to Ctrl+Shift+P");
    }

    // Clean up temporary test files
    std::filesystem::remove_all(test_root, ec);

    std::cout << "\n========================================" << std::endl;
    std::cout << "All 8 Test Suites Passed Successfully!" << std::endl;
    std::cout << "========================================" << std::endl;

    return 0;
}
