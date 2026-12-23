// Run the production controller on the real Windows/winit backend. Only shell
// integrations are replaced: this test owns its window and isolated profile.
#define PROJECT_LAUNCHER_NO_ENTRYPOINT
#include "win32_utils.hpp"
#include <commctrl.h>
#include <iostream>

namespace NativeTestWindows {
using namespace Win32Utils;
int tray_adds = 0, hotkey_adds = 0, tray_removes = 0, hotkey_removes = 0;
int install_attempts = 0;
bool tray_available = true, subclass_available = true;
HWND tray_owner = nullptr, hotkey_owner = nullptr;
SUBCLASSPROC installed_proc = nullptr;
DWORD_PTR installed_data = 0;
bool subclass_installed = false;
bool add_tray_icon(HWND owner, UINT, const wchar_t*) {
    ++tray_adds; tray_owner = owner;
    return tray_available && owner && IsWindow(owner);
}
bool remove_tray_icon(HWND) { ++tray_removes; return true; }
bool register_global_hotkey(HWND owner, const std::string& = "Ctrl+Shift+P") {
    ++hotkey_adds; hotkey_owner = owner; return owner && IsWindow(owner);
}
void unregister_global_hotkey(HWND) { ++hotkey_removes; }
bool is_run_at_startup_enabled() { return false; }
BOOL install_subclass(HWND window, SUBCLASSPROC proc, UINT_PTR id, DWORD_PTR data) {
    ++install_attempts;
    if (!subclass_available) return FALSE;
    installed_proc = proc;
    installed_data = data;
    subclass_installed = ::SetWindowSubclass(window, proc, id, data);
    return subclass_installed;
}
}
#define Win32Utils NativeTestWindows
#define SetWindowSubclass NativeTestWindows::install_subclass
#include "../src/main.cpp"
#undef SetWindowSubclass
#undef Win32Utils

enum class Scenario { Tray, NoTray, TrayFailure, SubclassFailure, Startup, StartupTrayFailure, ExplorerLoss };

int run_scenario(Scenario scenario, const std::filesystem::path& root) {
    using namespace NativeTestWindows;
    tray_adds = hotkey_adds = tray_removes = hotkey_removes = 0;
    install_attempts = 0;
    tray_owner = hotkey_owner = nullptr; installed_proc = nullptr;
    installed_data = 0; subclass_installed = false;
    tray_available = scenario != Scenario::TrayFailure && scenario != Scenario::StartupTrayFailure;
    subclass_available = scenario != Scenario::SubclassFailure;
    const bool has_tray = tray_available && subclass_available && scenario != Scenario::NoTray;
    const bool startup = scenario == Scenario::Startup || scenario == Scenario::StartupTrayFailure;
    std::filesystem::create_directories(root / "projects");
    auto config = LauncherConfig::load(root / "settings.json");
    config.projects_root = (root / "projects").wstring();
    config.onboarding_completed = true;
    config.minimize_to_tray = scenario != Scenario::NoTray;
    config.global_shortcut = true; // Registration is mocked; no desktop shortcut changes.
    int result = 0;
    bool exit_requested = false;
    {
        auto app = AppWindow::create();
        AppController controller(app, config);
        controller.initialize(startup);
        int phase = 0;
        slint::Timer driver;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        const auto title = L"ProjectLauncher lifecycle test " + std::to_wstring(GetCurrentProcessId());
        auto fail = [&](const char* message) {
            std::cerr << "FAIL scenario " << static_cast<int>(scenario) << " phase " << phase << ": " << message << '\n';
            result = 1; slint::quit_event_loop();
        };
        driver.start(slint::TimerMode::Repeated, std::chrono::milliseconds(10), [&] {
            if (std::chrono::steady_clock::now() > deadline) {
                wchar_t cur_title[256] = {};
                const auto cur_hwnd = app->window().win32_hwnd();
                if (cur_hwnd) GetWindowTextW(cur_hwnd, cur_title, 256);
                std::cerr << "  diag: IsWindowVisible=" << (cur_hwnd ? IsWindowVisible(cur_hwnd) : -1)
                          << " IsIconic=" << (cur_hwnd ? IsIconic(cur_hwnd) : -1)
                          << " slint_visible=" << app->window().is_visible()
                          << " title=" << Win32Utils::to_utf8(cur_title) << '\n';
                fail("window lifecycle timed out"); return;
            }
            const auto hwnd = app->window().win32_hwnd();
            if (!hwnd) { fail("native HWND missing"); return; }
            if (phase == 0) {
                if (!install_attempts) return; // The queued UI callback can follow the first timer tick.
                if (subclass_installed != subclass_available ||
                    (subclass_installed && (!installed_proc || installed_data != reinterpret_cast<DWORD_PTR>(&controller)))) {
                    fail("native message handler not attached to live HWND"); return;
                }
                const int expected_tray_adds = subclass_available && scenario != Scenario::NoTray ? 1 : 0;
                if (tray_adds != expected_tray_adds || (tray_adds && tray_owner != hwnd)) {
                    fail("tray registration skipped or attached to wrong HWND"); return;
                }
                if (hotkey_adds != (subclass_available ? 1 : 0) || (hotkey_adds && hotkey_owner != hwnd)) {
                    fail("shortcut registration skipped or attached to wrong HWND"); return;
                }
                if (!has_tray) {
                    if (!IsWindowVisible(hwnd)) { fail("no usable tray but window was hidden"); return; }
                    exit_requested = true;
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    phase = 10; // Only the production close handler may exit now.
                } else {
                    app->set_window_title(Win32Utils::to_utf8(title).c_str());
                    SetWindowTextW(hwnd, title.c_str());
                    if (startup) {
                        if (IsWindowVisible(hwnd)) { fail("startup did not hide to a usable tray"); return; }
                        Win32Utils::focus_existing_instance(title.c_str());
                        phase = 2;
                    } else {
                        PostMessageW(hwnd, WM_CLOSE, 0, 0);
                        phase = 1;
                    }
                }
            } else if (phase == 1 && !IsWindowVisible(hwnd)) {
                Win32Utils::focus_existing_instance(title.c_str());
                phase = 2;
            } else if (phase == 2 && IsWindowVisible(hwnd) && !IsIconic(hwnd) && app->window().is_visible()) {
                app->invoke_window_minimize_clicked();
                phase = 3;
            } else if (phase == 3) {
                if (!IsWindowVisible(hwnd)) { fail("title bar minimize hid window to tray"); return; }
                if (IsIconic(hwnd)) {
                    ShowWindow(hwnd, SW_RESTORE);
                    phase = 4;
                }
            } else if (phase == 4) {
                if (!IsWindowVisible(hwnd)) { fail("window hidden while restoring from title bar minimize"); return; }
                if (!IsIconic(hwnd) && app->window().is_visible()) {
                    if (scenario == Scenario::Tray) ShowWindow(hwnd, SW_MAXIMIZE);
                    PostMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
                    phase = 5;
                }
            } else if (phase == 5) {
                if (!IsWindowVisible(hwnd)) { fail("SC_MINIMIZE hid window to tray"); return; }
                if (IsIconic(hwnd)) {
                    ShowWindow(hwnd, SW_RESTORE);
                    phase = 6;
                }
            } else if (phase == 6) {
                if (!IsWindowVisible(hwnd)) { fail("window hidden while restoring from SC_MINIMIZE"); return; }
                if (!IsIconic(hwnd) && app->window().is_visible()) {
                    if (scenario == Scenario::Tray && !IsZoomed(hwnd)) {
                        fail("minimizing a maximized window lost its maximized state"); return;
                    }
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    phase = 7;
                }
            } else if (phase == 7 && !IsWindowVisible(hwnd)) {
                PostMessageW(hwnd, Win32Utils::WM_TRAYICON, 0, WM_LBUTTONUP);
                phase = 8;
            } else if (phase == 8 && IsWindowVisible(hwnd) && !IsIconic(hwnd) && app->window().is_visible()) {
                if (scenario == Scenario::ExplorerLoss) {
                    tray_available = false;
                    PostMessageW(hwnd, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
                    phase = 9;
                } else {
                    exit_requested = true;
                    PostMessageW(hwnd, WM_COMMAND, 1002, 0); // Tray Exit, not a forced quit.
                    phase = 10;
                }
            } else if (phase == 9 && tray_adds == 2 && IsWindowVisible(hwnd)) {
                exit_requested = true;
                PostMessageW(hwnd, WM_CLOSE, 0, 0); // Lost tray must fall back to real exit.
                phase = 10;
            }
        });
        slint::run_event_loop(slint::EventLoopMode::RunUntilQuit);
        driver.stop();
        if (!exit_requested && !result) { std::cerr << "FAIL: event loop exited while hidden to tray\n"; result = 1; }
    }
    if (subclass_available && hotkey_removes != 1) { std::cerr << "FAIL: shortcut cleanup\n"; result = 1; }
    if (has_tray && scenario != Scenario::ExplorerLoss && tray_removes != 1) { std::cerr << "FAIL: tray cleanup\n"; result = 1; }
    return result;
}

int main() {
    std::cout << std::unitbuf;
    std::cerr << "Starting native lifecycle scenarios\n";
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    _putenv_s("SLINT_BACKEND", "winit-software");
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        ("window-lifecycle-" + std::to_string(GetCurrentProcessId()));
    int result = 0;
    for (const auto scenario : {Scenario::Tray, Scenario::NoTray, Scenario::TrayFailure, Scenario::SubclassFailure,
                               Scenario::Startup, Scenario::StartupTrayFailure, Scenario::ExplorerLoss}) {
        std::cerr << "Starting scenario " << static_cast<int>(scenario) << '\n';
        if (run_scenario(scenario, root / std::to_string(static_cast<int>(scenario)))) { result = 1; break; }
    }
    std::filesystem::remove_all(root);
    if (!result) std::cout << "PASS: real HWND binding, close/reopen, minimize/restore, tray click restore, startup, failed integrations and Exit\n";
    return result;
}
