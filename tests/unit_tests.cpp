#include "../src/config.hpp"
#include "../src/project_manager.hpp"
#include "../src/ide_launcher.hpp"
#include "../src/win32_utils.hpp"
#include "../src/fs_watcher.hpp"
#include "../src/app_updater.hpp"
#include "../src/action_detector.hpp"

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
        TEST_ASSERT(!cfg.colored_sidebar_icons && cfg.colored_project_icons, "Grid/list stack icons default colored while sidebar defaults monochrome");
        cfg.colored_sidebar_icons = true;
        cfg.colored_project_icons = false;

        std::wstring p1 = test_root.wstring() + L"\\Project Alpha";
        cfg.set_nickname(p1, L"Super Alpha");
        cfg.set_working_now(p1, true);
        TEST_ASSERT(cfg.set_project_editor(p1, "Cursor"), "Save per-project editor override");
        TEST_ASSERT(cfg.set_project_links(p1, { { "Staging", "https://staging.example.com" }, { "Bad", "javascript:alert(1)" } }),
            "Save per-project links with unsafe URL filtering");

        TEST_ASSERT(cfg.save(), "Save configuration to settings.json");

        auto loaded = LauncherConfig::load(config_file);
        TEST_ASSERT(loaded.default_ide == "Antigravity IDE", "Loaded default_ide is Antigravity IDE");
        TEST_ASSERT(loaded.view_mode == "list", "Loaded view_mode is list");
        TEST_ASSERT(loaded.startup == true, "Loaded startup is true");
        TEST_ASSERT(loaded.global_shortcut == false, "Loaded global_shortcut is false");
        TEST_ASSERT(loaded.global_shortcut_keys == "Ctrl+Alt+L", "Loaded global_shortcut_keys is Ctrl+Alt+L");
        TEST_ASSERT(loaded.minimize_to_tray == false, "Loaded minimize_to_tray is false");
        TEST_ASSERT(loaded.colored_sidebar_icons && !loaded.colored_project_icons, "Stack icon preferences saved independently");
        TEST_ASSERT(loaded.is_working_now(p1) == true, "Loaded working_now has Project Alpha");
        TEST_ASSERT(loaded.get_nickname(p1) == L"Super Alpha", "Loaded nickname is Super Alpha");
        TEST_ASSERT(loaded.get_project_editor(p1) == "Cursor", "Loaded per-project editor override is Cursor");
        TEST_ASSERT(loaded.get_project_links(p1).size() == 1
            && loaded.get_project_links(p1)[0].label == "Staging"
            && loaded.get_project_links(p1)[0].url == "https://staging.example.com",
            "Loaded per-project links preserve valid HTTPS bookmarks and drop unsafe schemes");

        // Remove nickname
        loaded.set_nickname(p1, L"");
        TEST_ASSERT(loaded.get_nickname(p1).empty(), "Nickname successfully removed");

        const auto legacy_file = test_root / "legacy-icons.json";
        std::ofstream(legacy_file) << R"({"colored_stack_icons":true})";
        auto legacy = LauncherConfig::load(legacy_file);
        TEST_ASSERT(legacy.colored_sidebar_icons && legacy.colored_project_icons, "Existing icon choice applies to both areas");
        legacy.colored_sidebar_icons = false;
        TEST_ASSERT(legacy.save(), "Save split preferences after migration");
        const auto migrated = LauncherConfig::load(legacy_file);
        TEST_ASSERT(!migrated.colored_sidebar_icons && migrated.colored_project_icons, "Independent choices survive migration");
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

        // Invalid saved shortcut falls back safely to Ctrl+Alt+L
        const auto bad_cfg_file = test_root / "bad-shortcut.json";
        {
            std::ofstream out(bad_cfg_file);
            out << R"({"global_shortcut_keys":"Shift+A"})";
        }
        const auto bad_loaded = LauncherConfig::load(bad_cfg_file);
        TEST_ASSERT(bad_loaded.global_shortcut_keys == "Ctrl+Alt+L",
            "Invalid persisted global_shortcut_keys falls back to Ctrl+Alt+L");
    }

    // ----------------------------------------------------
    // Test 9: In-App Updater (SemVer, Allowlist, JSON, BCrypt SHA-256, Download)
    // ----------------------------------------------------
    std::cout << "\n[Test 9] In-App Updater Core & Integrity Verification" << std::endl;
    {
        TEST_ASSERT(AppUpdater::is_newer_version("v1.5.0", "1.4.0"), "v1.5.0 is newer than 1.4.0");
        TEST_ASSERT(AppUpdater::is_newer_version("1.10.0", "1.9.9"), "1.10.0 is newer than 1.9.9");
        TEST_ASSERT(AppUpdater::is_newer_version("2.0.0", "1.99.99"), "2.0.0 is newer than 1.99.99");
        TEST_ASSERT(!AppUpdater::is_newer_version("1.4.0", "1.4.0"), "Equal versions are not newer");
        TEST_ASSERT(!AppUpdater::is_newer_version("1.3.9", "1.4.0"), "Older version is not newer");
        TEST_ASSERT(AppUpdater::is_newer_version("1.4.0", "1.4.0-rc1"), "Stable beats prerelease of same version");
        TEST_ASSERT(!AppUpdater::is_newer_version("not-a-ver", "1.4.0"), "Malformed version rejected");

        TEST_ASSERT(AppUpdater::is_trusted_github_url("https://api.github.com/repos/izzaldin-salah/Project-Launcher/releases/latest"),
            "Allows api.github.com HTTPS URL");
        TEST_ASSERT(AppUpdater::is_trusted_github_url("https://objects.githubusercontent.com/github-production-release-asset/foo.exe"),
            "Allows objects.githubusercontent.com HTTPS URL");
        TEST_ASSERT(!AppUpdater::is_trusted_github_url("http://github.com/izzaldin-salah/Project-Launcher/releases"),
            "Rejects plain HTTP URL");
        TEST_ASSERT(!AppUpdater::is_trusted_github_url("https://github.com.evil.example/setup.exe"),
            "Rejects lookalike untrusted host");
        TEST_ASSERT(!AppUpdater::is_trusted_github_url("https://github.com:8443/setup.exe"),
            "Rejects non-standard HTTPS port");

        const std::string release_json = R"({
            "tag_name": "v9.9.0",
            "html_url": "https://github.com/izzaldin-salah/Project-Launcher/releases/tag/v9.9.0",
            "draft": false,
            "prerelease": false,
            "body": "Faster updates and polish.",
            "assets": [
                {
                    "name": "Launchdeck-Setup-Windows-x64.exe",
                    "size": 36700160,
                    "browser_download_url": "https://github.com/izzaldin-salah/Project-Launcher/releases/download/v9.9.0/Launchdeck-Setup-Windows-x64.exe"
                },
                {
                    "name": "SHA256SUMS.txt",
                    "size": 512,
                    "browser_download_url": "https://github.com/izzaldin-salah/Project-Launcher/releases/download/v9.9.0/SHA256SUMS.txt"
                },
                {
                    "name": "ProjectLauncher-Windows-x64.zip",
                    "size": 1234567,
                    "browser_download_url": "https://evil.example/ProjectLauncher-Windows-x64.zip"
                }
            ]
        })";
        UpdateReleaseInfo parsed_rel;
        std::string parse_err;
        TEST_ASSERT(AppUpdater::parse_release_json(release_json, parsed_rel, parse_err), "Parses GitHub release JSON");
        TEST_ASSERT(parsed_rel.version == "9.9.0" && parsed_rel.installer_size == 36700160, "Extracts version and installer size");
        TEST_ASSERT(!parsed_rel.installer_url.empty() && !parsed_rel.checksums_url.empty(), "Extracts trusted installer and checksum URLs");
        TEST_ASSERT(parsed_rel.portable_url.empty(), "Drops untrusted asset URL");

        UpdateReleaseInfo draft_rel;
        TEST_ASSERT(!AppUpdater::parse_release_json(R"({"tag_name":"v9.9.1","draft":true})", draft_rel, parse_err),
            "Ignores draft releases");

        // Compute real BCrypt SHA-256 on known payload ("abc" -> ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad)
        const auto sample_file = test_root / "sha-sample.bin";
        {
            std::ofstream out(sample_file, std::ios::binary);
            out << "abc";
        }
        std::string computed_sha, sha_err;
        TEST_ASSERT(AppUpdater::compute_file_sha256(sample_file, computed_sha, sha_err)
            && computed_sha == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            "BCrypt SHA-256 matches NIST test vector for \"abc\"");

        const std::string sums_content =
            "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD *Launchdeck-Setup-Windows-x64.exe\r\n"
            "0000000000000000000000000000000000000000000000000000000000000000 *ProjectLauncher-Windows-x64.zip\r\n";
        std::string extracted_sha;
        TEST_ASSERT(AppUpdater::parse_sha256sums(sums_content, "Launchdeck-Setup-Windows-x64.exe", extracted_sha)
            && extracted_sha == computed_sha,
            "parse_sha256sums extracts lowercase SHA-256 for installer");

        // Full download + verify flow via mock hooks (success + tampered mismatch + cancel)
        AppUpdater::Hooks hooks;
        hooks.http_get_text = [&](const std::string& url, std::string& out_body, std::string&) {
            if (url.find("SHA256SUMS.txt") != std::string::npos) { out_body = sums_content; return true; }
            out_body = release_json;
            return true;
        };
        std::string payload = "abc";
        hooks.http_download_file = [&](const std::string&, const std::filesystem::path& dest,
                                       const AppUpdater::ProgressCallback& prog, const std::atomic_bool& cancel,
                                       std::string& err) {
            if (cancel.load()) { err = "Cancelled"; return false; }
            std::ofstream f(dest, std::ios::binary);
            f << payload;
            if (prog) prog(payload.size(), payload.size(), 100);
            return true;
        };
        const auto check_ok = AppUpdater::check_latest_release("1.4.0", &hooks);
        TEST_ASSERT(check_ok.ok && check_ok.update_available && check_ok.release.version == "9.9.0",
            "check_latest_release detects newer version");

        std::atomic_bool cancel{false};
        const auto upd_root = test_root / "upd-profile";
        // Tampered payload MUST fail SHA-256 verification and leave no .exe behind
        payload = "tampered!";
        const auto bad_dl = AppUpdater::download_and_verify_installer(check_ok.release, upd_root, nullptr, cancel, &hooks);
        TEST_ASSERT(!bad_dl.ok && bad_dl.error.find("SHA-256") != std::string::npos
            && !std::filesystem::exists(upd_root / "updates" / "Launchdeck-Setup-9.9.0.exe"),
            "Tampered installer rejected on SHA-256 mismatch");

        // Valid payload succeeds and verifies SHA-256
        payload = "abc";
        const auto good_dl = AppUpdater::download_and_verify_installer(check_ok.release, upd_root, nullptr, cancel, &hooks);
        TEST_ASSERT(good_dl.ok && good_dl.sha256 == computed_sha && std::filesystem::exists(good_dl.installer_path),
            "Valid installer passes SHA-256 verification and finalizes");

        // Config persistence of auto_check_updates & last_update_check
        const auto upd_cfg_path = test_root / "upd-settings.json";
        LauncherConfig upd_cfg = LauncherConfig::load(upd_cfg_path);
        TEST_ASSERT(upd_cfg.auto_check_updates && upd_cfg.last_update_check == 0, "Default update preferences initialized");
        upd_cfg.auto_check_updates = false;
        upd_cfg.last_update_check = 1796000000;
        TEST_ASSERT(upd_cfg.save(), "Saved update preferences");
        const auto upd_reloaded = LauncherConfig::load(upd_cfg_path);
        TEST_ASSERT(!upd_reloaded.auto_check_updates && upd_reloaded.last_update_check == 1796000000,
            "Reloaded auto_check_updates and last_update_check accurately");
    }

    // ----------------------------------------------------
    // Test 10: Extended Stack Detection (29 new stacks + false-positive guards)
    // ----------------------------------------------------
    std::cout << "\n[Test 10] Extended Stack Detection" << std::endl;
    {
        const auto stacks_root = test_root / "extended-stacks";
        auto mk = [&](const std::string& name) {
            const auto d = stacks_root / name;
            std::filesystem::create_directories(d, ec);
            return d;
        };
        auto write_f = [](const std::filesystem::path& p, const std::string& body) {
            std::error_code f_ec;
            std::filesystem::create_directories(p.parent_path(), f_ec);
            std::ofstream out(p);
            out << body;
        };

        // 1. Nuxt + Tailwind + Prisma + Supabase (unlinked -> plain!) + Bun + Docker
        {
            const auto d = mk("nuxt-saas");
            write_f(d / "package.json", R"({"dependencies":{"nuxt":"^3.15.0","@prisma/client":"^6.0.0","@supabase/supabase-js":"^2.0.0"},"devDependencies":{"tailwindcss":"^4.0.0","typescript":"^5.7.0"}})");
            write_f(d / "bun.lock", "");
            write_f(d / "Dockerfile", "FROM oven/bun:1\n");
            // Placeholder URL must be rejected so Supabase stays plain non-clickable!
            write_f(d / ".env", "NEXT_PUBLIC_SUPABASE_URL=https://your-project.supabase.co\n");
        }
        // 1b. Linked Cloud Project (Supabase + Firebase + Vercel + Netlify + Cloudflare + Expo + Fly.io + Convex + Live Site)
        {
            const auto d = mk("cloud-linked");
            write_f(d / "package.json", R"({"homepage":"https://launchdeck.app","dependencies":{"next":"15","react":"19","expo":"^52"}})");
            write_f(d / ".env.local", "NEXT_PUBLIC_SUPABASE_URL=\"https://abcdefghijklmnop.supabase.co\"\nCONVEX_DEPLOYMENT=dev:happy-otter-123\n");
            write_f(d / ".firebaserc", R"({"projects":{"default":"launchdeck-prod"}})");
            write_f(d / ".vercel" / "project.json", R"({"projectId":"prj_12345","projectName":"launchdeck-web"})");
            write_f(d / ".netlify" / "state.json", R"({"siteId":"site-abcdef-9876"})");
            write_f(d / "wrangler.toml", "name = \"edge-worker\"\naccount_id = \"0123456789abcdef0123456789abcdef\"\n");
            write_f(d / "app.json", R"({"expo":{"slug":"launchdeck","extra":{"eas":{"projectId":"12345678-aaaa-bbbb-cccc-1234567890ab"}}}})");
            write_f(d / "fly.toml", "app = \"launchdeck-api\"\n");
        }
        // 2. Python FastAPI + PyTorch (and false-positive guard: "flashlight" must NOT trigger Flask)
        {
            const auto d = mk("ai-api");
            write_f(d / "requirements.txt", "fastapi>=0.115.0\ntorch>=2.5.0\nflashlight-utils==1.0\n");
        }
        // 3. Python Django + Flask
        {
            const auto d = mk("py-web");
            write_f(d / "pyproject.toml", "[project]\ndependencies = [\"django>=5.1\", \"flask>=3.0\"]\n");
        }
        // 4. Tauri + Rust + Slint
        {
            const auto d = mk("native-desktop");
            write_f(d / "Cargo.toml", "[dependencies]\nslint = \"1.18\"\n");
            write_f(d / "src-tauri" / "tauri.conf.json", "{}");
        }
        // 5. C++ Qt + Slint
        {
            const auto d = mk("cpp-gui");
            write_f(d / "CMakeLists.txt", "find_package(Slint REQUIRED)\nfind_package(Qt6 REQUIRED)\n");
        }
        // 6. Laravel + Rails + Spring Boot + Android
        {
            const auto d = mk("laravel-shop");
            write_f(d / "composer.json", R"({"require":{"laravel/framework":"^11.0"}})");
        }
        {
            const auto d = mk("rails-blog");
            write_f(d / "Gemfile", "gem 'rails', '~> 8.0'\n");
        }
        {
            const auto d = mk("spring-svc");
            write_f(d / "pom.xml", "<dependency><artifactId>spring-boot-starter-web</artifactId></dependency>");
        }
        {
            const auto d = mk("android-app");
            write_f(d / "build.gradle.kts", "plugins { id(\"com.android.application\") }\n");
        }
        // 7. Express + NestJS + Hono + Fastify + Expo + Remix + Deno + Firebase
        {
            const auto d = mk("js-backends");
            write_f(d / "package.json", R"({"dependencies":{"express":"^4","@nestjs/core":"^10","hono":"^4","fastify":"^5","expo":"^52","@remix-run/react":"^2","firebase":"^11"}})");
            write_f(d / "deno.json", "{}");
        }
        // 8. Game Engines & Infra (Unity, Unreal, Godot, Terraform)
        {
            const auto d = mk("unity-game");
            std::filesystem::create_directories(d / "Assets", ec);
            write_f(d / "ProjectSettings" / "ProjectVersion.txt", "m_EditorVersion: 6000.0\n");
        }
        {
            const auto d = mk("unreal-game");
            write_f(d / "MyGame.uproject", "{}");
        }
        {
            const auto d = mk("godot-game");
            write_f(d / "project.godot", "[application]\n");
        }
        {
            const auto d = mk("infra-tf");
            write_f(d / "main.tf", "terraform {}\n");
        }
        {
            const auto d = mk("docker-only");
            write_f(d / "Dockerfile", "FROM alpine:3.20\n");
        }

        LauncherConfig s_cfg = LauncherConfig::load(test_root / "stacks-settings.json");
        s_cfg.projects_root = stacks_root.wstring();
        ProjectManager spm(s_cfg);
        auto find_proj = [&](const std::string& folder) -> const ProjectItem* {
            for (const auto& p : spm.get_all_projects()) if (p.folder == folder) return &p;
            return nullptr;
        };
        auto has_stack = [](const ProjectItem* p, const std::string& s) {
            return p && std::find(p->stacks.begin(), p->stacks.end(), s) != p->stacks.end();
        };
        auto has_tool = [](const ProjectItem* p, const std::string& t) {
            return p && std::any_of(p->tools.begin(), p->tools.end(), [&](const auto& x) { return x.name == t; });
        };
        auto tool_url = [](const ProjectItem* p, const std::string& t) -> std::string {
            if (!p) return {};
            for (const auto& x : p->tools) if (x.name == t) return x.url;
            return {};
        };

        const auto* nuxt = find_proj("nuxt-saas");
        TEST_ASSERT(nuxt && nuxt->type == "Nuxt" && has_stack(nuxt, "Nuxt") && has_stack(nuxt, "TypeScript")
            && !has_stack(nuxt, "Tailwind CSS") && !has_stack(nuxt, "Prisma") && !has_stack(nuxt, "Supabase")
            && !has_stack(nuxt, "Bun") && !has_stack(nuxt, "Docker"),
            "Companion utilities stay out of core stacks (sidebar stays clean)");
        TEST_ASSERT(has_tool(nuxt, "Tailwind CSS") && has_tool(nuxt, "Prisma") && has_tool(nuxt, "Supabase")
            && has_tool(nuxt, "Bun") && has_tool(nuxt, "Docker"),
            "Tailwind CSS, Prisma, Supabase, Bun, and Docker are recorded in item.tools for the Actions drawer");
        TEST_ASSERT(tool_url(nuxt, "Supabase").empty() && tool_url(nuxt, "Tailwind CSS").empty()
            && tool_url(nuxt, "Prisma").empty() && tool_url(nuxt, "Docker").empty(),
            "Placeholder Supabase URL and non-cloud tools stay plain non-clickable (empty url)");
        TEST_ASSERT(nuxt->stacks[0] == "Nuxt" && nuxt->stacks[1] == "TypeScript",
            "Primary framework + language stay in slots 0 and 1");
        TEST_ASSERT(spm.filter("supabase", "all").size() == 2,
            "Search still finds projects by companion tools");

        const auto* cl = find_proj("cloud-linked");
        TEST_ASSERT(tool_url(cl, "Supabase") == "https://supabase.com/dashboard/project/abcdefghijklmnop", "Supabase project dashboard URL extracted");
        TEST_ASSERT(tool_url(cl, "Firebase") == "https://console.firebase.google.com/project/launchdeck-prod/overview", "Firebase console URL extracted");
        TEST_ASSERT(tool_url(cl, "Vercel") == "https://vercel.com/dashboard?search=launchdeck-web", "Vercel project search URL extracted");
        TEST_ASSERT(tool_url(cl, "Netlify") == "https://app.netlify.com/sites/site-abcdef-9876", "Netlify site URL extracted");
        TEST_ASSERT(tool_url(cl, "Cloudflare") == "https://dash.cloudflare.com/0123456789abcdef0123456789abcdef/workers/services/view/edge-worker", "Cloudflare worker dashboard URL extracted");
        TEST_ASSERT(tool_url(cl, "Expo") == "https://expo.dev/projects/12345678-aaaa-bbbb-cccc-1234567890ab", "Expo EAS project URL extracted");
        TEST_ASSERT(tool_url(cl, "Fly.io") == "https://fly.io/apps/launchdeck-api", "Fly.io app URL extracted");
        TEST_ASSERT(tool_url(cl, "Convex") == "https://dashboard.convex.dev/d/happy-otter-123", "Convex deployment URL extracted");
        TEST_ASSERT(tool_url(cl, "Live Site") == "https://launchdeck.app", "Live Site homepage URL extracted");

        const auto* ai = find_proj("ai-api");
        TEST_ASSERT(has_stack(ai, "Python") && has_stack(ai, "FastAPI") && has_stack(ai, "PyTorch") && !has_stack(ai, "Flask"),
            "FastAPI + PyTorch detected without flashlight->Flask false positive");

        const auto* pyw = find_proj("py-web");
        TEST_ASSERT(has_stack(pyw, "Python") && has_stack(pyw, "Django") && has_stack(pyw, "Flask"),
            "Django + Flask detected from pyproject.toml");

        const auto* nd = find_proj("native-desktop");
        TEST_ASSERT(has_stack(nd, "Rust") && has_stack(nd, "Slint") && has_stack(nd, "Tauri"),
            "Rust + Slint + Tauri detected");

        const auto* cg = find_proj("cpp-gui");
        TEST_ASSERT(has_stack(cg, "C++") && has_stack(cg, "Slint") && has_stack(cg, "Qt"),
            "C++ + Slint + Qt detected from CMakeLists.txt");

        TEST_ASSERT(has_stack(find_proj("laravel-shop"), "Laravel") && has_stack(find_proj("laravel-shop"), "PHP"), "Laravel detected");
        TEST_ASSERT(has_stack(find_proj("rails-blog"), "Rails") && has_stack(find_proj("rails-blog"), "Ruby"), "Rails detected");
        TEST_ASSERT(has_stack(find_proj("spring-svc"), "Spring Boot") && has_stack(find_proj("spring-svc"), "Java"), "Spring Boot detected");
        TEST_ASSERT(has_stack(find_proj("android-app"), "Android") && has_stack(find_proj("android-app"), "Kotlin"), "Android detected");

        const auto* jb = find_proj("js-backends");
        TEST_ASSERT(has_stack(jb, "Express") && has_stack(jb, "NestJS") && has_stack(jb, "Hono")
            && has_stack(jb, "Fastify") && has_stack(jb, "Expo") && has_stack(jb, "Remix")
            && has_stack(jb, "Deno") && has_tool(jb, "Firebase") && !has_stack(jb, "Firebase"),
            "Express, NestJS, Hono, Fastify, Expo, Remix, Deno in stacks and Firebase in tools");

        TEST_ASSERT(find_proj("unity-game") && find_proj("unity-game")->type == "Unity", "Unity detected");
        TEST_ASSERT(find_proj("unreal-game") && find_proj("unreal-game")->type == "Unreal Engine", "Unreal Engine detected");
        TEST_ASSERT(find_proj("godot-game") && find_proj("godot-game")->type == "Godot", "Godot detected");
        TEST_ASSERT(find_proj("infra-tf") && find_proj("infra-tf")->type == "Terraform", "Terraform detected");
        TEST_ASSERT(find_proj("docker-only") && find_proj("docker-only")->type == "Docker" && has_stack(find_proj("docker-only"), "Docker"),
            "Standalone Docker-only repo still promotes Docker to primary stack");
    }

    // ---------------------------------------------------------
    // Test 11: Multi-Stack Automatic Action Detection
    // ---------------------------------------------------------
    std::cout << "\n--- Test 11: Multi-Stack Action Detection ---" << std::endl;
    {
        const auto act_root = test_root / "action-detect";
        std::filesystem::create_directories(act_root, ec);
        auto mk = [&](const char* name) {
            const auto d = act_root / name;
            std::filesystem::create_directories(d, ec);
            return d;
        };
        auto write_f = [&](const std::filesystem::path& p, const std::string& body) {
            std::filesystem::create_directories(p.parent_path(), ec);
            std::ofstream out(p, std::ios::binary);
            out << body;
        };
        auto find_cmd = [](const std::vector<QuickAction>& list, const std::string& name) -> std::string {
            for (const auto& a : list) {
                if (a.name == name) return Win32Utils::to_utf8(a.command);
            }
            return {};
        };

        // 1. JS package managers: pnpm, bun, yarn, npm + .launchdeck.json override
        {
            const auto d = mk("js-pnpm");
            write_f(d / "pnpm-lock.yaml", "lockfileVersion: '9.0'\n");
            write_f(d / "package.json", R"({"scripts":{"build":"vite build","dev":"vite","test":"vitest"}})");
            write_f(d / ".launchdeck.json", R"({"scripts":{"dev":"pnpm dev --port 4000"}})");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "dev") == "pnpm dev --port 4000", ".launchdeck.json overrides package.json script");
            TEST_ASSERT(find_cmd(acts, "build") == "pnpm run build", "pnpm-lock.yaml selects pnpm run");
            TEST_ASSERT(!acts.empty() && acts.front().name == "dev", "dev ranks first as primary action");
        }
        {
            const auto d = mk("js-bun");
            write_f(d / "bun.lock", "");
            write_f(d / "package.json", R"({"scripts":{"start":"bun index.ts"}})");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "start") == "bun run start", "bun.lock selects bun run");
        }
        {
            const auto d = mk("js-yarn");
            write_f(d / "package.json", R"({"packageManager":"yarn@4.5.0","scripts":{"dev":"next dev"}})");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "dev") == "yarn dev", "packageManager yarn selects yarn <script>");
        }
        {
            const auto d = mk("deno-app");
            write_f(d / "deno.jsonc", "// comment\n{\"tasks\":{\"dev\":\"deno run --watch main.ts\",\"test\":\"deno test\"}}\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "dev") == "deno task dev" && find_cmd(acts, "test") == "deno task test",
                "deno.jsonc tasks detected with comments ignored");
        }

        // 2. Python: Django + .venv, FastAPI + custom app var + uv, Flask, Streamlit
        {
            const auto d = mk("py-django");
            write_f(d / "manage.py", "#!/usr/bin/env python\n");
            write_f(d / ".venv" / "Scripts" / "python.exe", "stub");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "runserver") == ".venv\\Scripts\\python.exe manage.py runserver",
                "Django detects local .venv python and runserver");
            TEST_ASSERT(find_cmd(acts, "migrate") == ".venv\\Scripts\\python.exe manage.py migrate",
                "Django detects migrate");
            TEST_ASSERT(!acts.empty() && acts.front().name == "runserver", "Django runserver ranks first");
        }
        {
            const auto d = mk("py-fastapi");
            write_f(d / "pyproject.toml", "[project]\ndependencies = [\"fastapi\", \"uvicorn\", \"pytest\"]\n");
            write_f(d / "uv.lock", "version = 1\n");
            write_f(d / "app" / "main.py", "from fastapi import FastAPI\napi = FastAPI()\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "dev") == "uv run uvicorn app.main:api --reload",
                "FastAPI detects app/main.py variable name and uv runner");
            TEST_ASSERT(find_cmd(acts, "test") == "uv run pytest", "pytest detected with uv runner");
        }
        {
            const auto d = mk("py-flask");
            write_f(d / "requirements.txt", "flask==3.0.0\n");
            write_f(d / "app.py", "from flask import Flask\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "dev") == "python -m flask run --debug", "Flask dev server detected");
        }
        {
            const auto d = mk("py-streamlit");
            write_f(d / "requirements.txt", "streamlit>=1.40\n");
            write_f(d / "streamlit_app.py", "import streamlit as st\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "dev") == "python -m streamlit run streamlit_app.py", "Streamlit app detected");
        }

        // 3. Rust, Flutter, Dart, Go
        {
            const auto d = mk("rust-bin");
            write_f(d / "Cargo.toml", "[package]\nname = \"demo\"\n");
            write_f(d / "src" / "main.rs", "fn main() {}\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "run") == "cargo run" && find_cmd(acts, "test") == "cargo test"
                && find_cmd(acts, "build") == "cargo build", "Rust binary actions detected");
            TEST_ASSERT(!acts.empty() && acts.front().name == "run", "cargo run ranks first");
        }
        {
            const auto d = mk("flutter-app");
            write_f(d / "pubspec.yaml", "name: app\ndependencies:\n  flutter:\n    sdk: flutter\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "run") == "flutter run" && find_cmd(acts, "test") == "flutter test"
                && find_cmd(acts, "pub get") == "flutter pub get", "Flutter actions detected");
        }
        {
            const auto d = mk("go-cmd");
            write_f(d / "go.mod", "module example.com/svc\n");
            write_f(d / "cmd" / "api" / "main.go", "package main\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "run") == "go run ./cmd/api" && find_cmd(acts, "test") == "go test ./...",
                "Go cmd/<name> and test detected");
        }

        // 4. .NET, Laravel/Composer, Rails, Maven/Gradle, CMake, Elixir, Zig
        {
            const auto d = mk("dotnet-web");
            write_f(d / "Api.csproj", "<Project Sdk=\"Microsoft.NET.Sdk.Web\"></Project>\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "watch") == "dotnet watch run" && find_cmd(acts, "run") == "dotnet run"
                && find_cmd(acts, "build") == "dotnet build", ".NET Web actions detected");
        }
        {
            const auto d = mk("laravel-app");
            write_f(d / "artisan", "#!/usr/bin/env php\n");
            write_f(d / "composer.json", R"({"scripts":{"post-autoload-dump":"echo skip","lint":"pint"}})");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "serve") == "php artisan serve" && find_cmd(acts, "lint") == "composer run-script lint"
                && find_cmd(acts, "post-autoload-dump").empty(), "Laravel serve + Composer scripts detected, hooks skipped");
        }
        {
            const auto d = mk("rails-app");
            write_f(d / "Gemfile", "gem 'rails'\n");
            write_f(d / "bin" / "rails", "#!/usr/bin/env ruby\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "server") == "bundle exec rails server", "Rails server detected");
        }
        {
            const auto d = mk("spring-maven");
            write_f(d / "mvnw.cmd", "@echo off\n");
            write_f(d / "pom.xml", "<artifactId>spring-boot-starter-web</artifactId>\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "dev") == "mvnw.cmd spring-boot:run" && find_cmd(acts, "test") == "mvnw.cmd test",
                "Maven wrapper + Spring Boot detected");
        }
        {
            const auto d = mk("spring-gradle");
            write_f(d / "gradlew.bat", "@echo off\n");
            write_f(d / "build.gradle.kts", "plugins { id(\"org.springframework.boot\") }\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "dev") == "gradlew.bat bootRun", "Gradle wrapper + bootRun detected");
        }
        {
            const auto d = mk("cmake-cpp");
            write_f(d / "CMakeLists.txt", "project(Demo)\ninclude(CTest)\n");
            write_f(d / "build" / "CMakeCache.txt", "# cache\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "build") == "cmake --build build"
                && find_cmd(acts, "test") == "ctest --test-dir build --output-on-failure", "CMake build + CTest detected");
        }
        {
            const auto d = mk("phoenix-zig");
            write_f(d / "mix.exs", "def deps, do: [{:phoenix, \"~> 1.7\"}]\n");
            write_f(d / "build.zig", "pub fn build() void {}\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "server") == "mix phx.server" && find_cmd(acts, "run") == "zig build run",
                "Phoenix and Zig actions detected");
        }

        // 5. Docker Compose (vs bare Dockerfile), Justfile, Taskfile.yml, Makefile
        {
            const auto d = mk("bare-dockerfile");
            write_f(d / "Dockerfile", "FROM node:22\n");
            TEST_ASSERT(ActionDetector::detect(d.wstring()).empty(), "Bare Dockerfile does not emit bogus actions");
        }
        {
            const auto d = mk("compose-and-runners");
            write_f(d / "compose.yaml", "services:\n  web:\n    image: nginx\n");
            write_f(d / "Justfile", "set dotenv-load\n_internal:\n\techo no\npreview:\n\techo hi\nwith-arg x:\n\techo x\n");
            write_f(d / "Taskfile.yml", "version: '3'\ntasks:\n  lint:\n    cmds:\n      - echo lint\n");
            write_f(d / "Makefile", "CC := gcc\n.PHONY: clean\nclean:\n\trm -rf out\n");
            const auto acts = ActionDetector::detect(d.wstring());
            TEST_ASSERT(find_cmd(acts, "docker up") == "docker compose up" && find_cmd(acts, "docker down") == "docker compose down",
                "Docker Compose detected");
            TEST_ASSERT(find_cmd(acts, "preview") == "just preview" && find_cmd(acts, "_internal").empty() && find_cmd(acts, "with-arg").empty(),
                "Justfile recipes parsed safely");
            TEST_ASSERT(find_cmd(acts, "lint") == "task lint", "Taskfile.yml task parsed");
            TEST_ASSERT(find_cmd(acts, "clean") == "make clean" && find_cmd(acts, "CC").empty(),
                "Makefile targets parsed without variable false positives");
        }
    }

    // Clean up temporary test files
    std::filesystem::remove_all(test_root, ec);

    std::cout << "\n========================================" << std::endl;
    std::cout << "All 11 Test Suites Passed Successfully!" << std::endl;
    std::cout << "========================================" << std::endl;

    return 0;
}
