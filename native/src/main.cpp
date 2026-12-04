#include "app_window.h"
#include "config.hpp"
#include "project_manager.hpp"
#include "project_scanner.hpp"
#include "ide_launcher.hpp"
#include "win32_utils.hpp"
#include "fs_watcher.hpp"
#include "process_manager.hpp"
#include "workspace_controller.hpp"
#include <slint.h>
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>

namespace {
slint::Color parse_color(const std::string& hex) {
    unsigned r = 124, g = 108, b = 242;
    if (hex.size() == 7) std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b);
    return slint::Color::from_rgb_uint8(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
}
std::string text(const slint::SharedString& value) { return std::string(value.data(), value.size()); }
}

class AppController {
public:
    AppController(slint::ComponentHandle<AppWindow> window, LauncherConfig& profile, std::wstring helper = {})
        : app(window), config(profile), projects(profile, false), signal_helper(std::move(helper)) {}

    ~AppController() {
        alive->store(false);
        workspace.reset();
        watcher.reset();
        scanner.reset();
        if (hwnd) {
            RemoveWindowSubclass(hwnd, SubclassProc, 1);
            if (hotkey_registered) Win32Utils::unregister_global_hotkey(hwnd);
            if (tray_registered) Win32Utils::remove_tray_icon(hwnd);
        }
    }

    void initialize(bool minimized) {
        update_motion_preference();
        const auto username = Win32Utils::to_utf8(Win32Utils::get_current_user_name());
        app->set_user_name(username.c_str());
        app->set_user_initials(Win32Utils::first_character(username).c_str());
        update_directory();
        app->set_view_mode(config.view_mode.c_str());
        app->window().on_close_requested([this] {
            // Always handle Slint's close request, even if native integration
            // could not be attached. RunUntilQuit otherwise leaves a hidden
            // process alive after Slint's default close behavior.
            if (!config.minimize_to_tray || !tray_registered) slint::quit_event_loop();
            return slint::CloseRequestResponse::HideWindow;
        });
        app->show();
        // winit creates the HWND when its event loop resumes, not during show().
        // Bind shell integration after that point rather than caching nullptr.
        slint::invoke_from_event_loop([this, guard = alive, minimized] {
            if (guard->load()) attach_native_window(minimized);
        });
        refresh_editors();
        wire_callbacks();
        WorkspaceController::Hooks hooks;
        hooks.save = [this](LauncherConfig value) { return save_config(std::move(value)); };
        hooks.toast = [this](std::string message, bool error) { toast(message, error); };
        hooks.refresh = [this] { refresh_lists(); };
        hooks.pick_folder = [this](std::wstring& path) { return Win32Utils::pick_folder(hwnd, path); };
        hooks.pick_executable = [this](std::wstring& path) { return Win32Utils::pick_executable(hwnd, path); };
        hooks.pick_image = [this](std::wstring& path) { return Win32Utils::pick_image(hwnd, path); };
        hooks.copy = [this](const std::wstring& value) { return Win32Utils::copy_to_clipboard(value, hwnd); };
        hooks.open_url = [this](const std::wstring& value) { return Win32Utils::open_http_url(value, hwnd); };
        workspace = std::make_unique<WorkspaceController>(app, config, projects, std::move(hooks), signal_helper);
        scanner = std::make_unique<ProjectScanner>([this, guard = alive](uint64_t generation, auto items, auto error) {
            slint::invoke_from_event_loop([this, guard, generation, items = std::move(items), error = std::move(error)]() mutable {
                if (!guard->load() || generation != scan_generation) return;
                projects.replace_projects(std::move(items));
                if (workspace) workspace->projects_changed();
                refresh_lists();
                app->set_is_refreshing(false);
                SYSTEMTIME time = {};
                GetLocalTime(&time);
                char checked[64];
                std::snprintf(checked, sizeof(checked), "Last checked %02u:%02u:%02u", time.wHour, time.wMinute, time.wSecond);
                app->set_last_checked(checked);
                if (!error.empty()) toast(error, true);
            });
        });
        restart_watcher();
        request_scan();
    }

    // Keep Slint's visibility and software-renderer damage state in sync with
    // the native window. Showing a previously hidden Slint window invalidates
    // the full surface, which Windows may have discarded while it was hidden.
    void hide_to_tray() { app->hide(); }

    void show_and_focus() {
        app->window().set_minimized(false);
        app->show();
        app->window().request_redraw();
        if (hwnd) SetForegroundWindow(hwnd);
    }

private:
    slint::ComponentHandle<AppWindow> app;
    LauncherConfig& config;
    ProjectManager projects;
    std::wstring signal_helper;
    std::unique_ptr<WorkspaceController> workspace;
    std::shared_ptr<std::atomic_bool> alive = std::make_shared<std::atomic_bool>(true);
    std::unique_ptr<ProjectScanner> scanner;
    std::unique_ptr<FsWatcher> watcher;
    uint64_t scan_generation = 0;
    uint64_t watch_generation = 0;
    HWND hwnd = nullptr;
    UINT taskbar_created = 0;
    bool hotkey_registered = false;
    bool tray_registered = false;
    std::vector<DetectedIDE> editor_options;
    std::string selected_custom;
    slint::Timer toast_timer;

    void attach_native_window(bool minimized) {
        hwnd = app->window().win32_hwnd();
        if (!hwnd) return; // Offscreen platforms do not provide native windows.

        // Ensure the native window titlebar and taskbar button use the authentic app logo
        int cxBig = GetSystemMetrics(SM_CXICON);
        int cyBig = GetSystemMetrics(SM_CYICON);
        int cxSmall = GetSystemMetrics(SM_CXSMICON);
        int cySmall = GetSystemMetrics(SM_CYSMICON);
        HICON hIconBig = static_cast<HICON>(LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, cxBig, cyBig, LR_DEFAULTCOLOR));
        HICON hIconSmall = static_cast<HICON>(LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, cxSmall, cySmall, LR_DEFAULTCOLOR));
        if (hIconBig) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIconBig));
        if (hIconSmall) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIconSmall));

        if (!SetWindowSubclass(hwnd, SubclassProc, 1, reinterpret_cast<DWORD_PTR>(this))) {
            config.minimize_to_tray = false;
            config.global_shortcut = false;
            refresh_editors();
            toast("Windows integration unavailable. Closing the launcher will exit it.", true);
            return;
        }
        taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
        if (config.minimize_to_tray) {
            tray_registered = Win32Utils::add_tray_icon(hwnd, 1, L"Project Launcher");
            if (!tray_registered) {
                config.minimize_to_tray = false;
                toast("System tray unavailable. Closing the launcher will exit it.", true);
            }
        }
        if (config.global_shortcut) {
            hotkey_registered = Win32Utils::register_global_hotkey(hwnd);
            if (!hotkey_registered) {
                config.global_shortcut = false;
                toast("Ctrl + Shift + P is unavailable. Choose the shortcut again in Settings to retry.", true);
            }
        }
        // Reflect the actual login entry; do not change login settings at launch.
        config.startup = Win32Utils::is_run_at_startup_enabled();
        refresh_editors();
        if (minimized && config.minimize_to_tray && tray_registered) hide_to_tray();
    }

    void update_motion_preference() {
        BOOL enabled = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
            app->set_motion_enabled(enabled != FALSE);
        }
    }

    void toast(const std::string& message, bool error = false) {
        app->set_toast_message(message.c_str());
        app->set_toast_type(error ? "error" : "copied");
        app->set_toast_visible(true);
        toast_timer.start(slint::TimerMode::SingleShot, std::chrono::milliseconds(error ? 5000 : 1800), [this] {
            app->set_toast_visible(false);
            app->set_copied_project_path("");
            app->set_launched_project_path("");
        });
    }

    bool save_config(LauncherConfig candidate) {
        if (!candidate.save()) {
            toast("Preferences could not be saved. Check access to the settings folder.", true);
            return false;
        }
        config = std::move(candidate);
        return true;
    }

    void update_directory() {
        const std::filesystem::path path = std::filesystem::path(config.projects_root).lexically_normal();
        auto name = path.filename().wstring();
        if (name.empty()) name = path.root_name().wstring();
        auto parent_name = path.parent_path().filename().wstring();
        if (parent_name.empty()) parent_name = path.root_name().wstring();
        auto display = path.parent_path().filename() / path.filename();
        app->set_watching_dir_full(Win32Utils::to_utf8(config.projects_root).c_str());
        app->set_watching_dir_display(Win32Utils::to_utf8(display.wstring()).c_str());
        app->set_watching_dir_name(Win32Utils::to_utf8(name).c_str());
        app->set_watching_dir_parent(Win32Utils::to_utf8(parent_name).c_str());
    }

    void request_scan() {
        if (!scanner) return;
        app->set_is_refreshing(true);
        scanner->request(++scan_generation, config);
    }

    void restart_watcher() {
        const auto generation = ++watch_generation;
        watcher.reset();
        app->set_monitoring_active(false);
        app->set_monitor_status("Starting directory monitor…");
        watcher = std::make_unique<FsWatcher>([this, guard = alive, generation] {
            slint::invoke_from_event_loop([this, guard, generation] {
                if (guard->load() && generation == watch_generation) request_scan();
            });
        }, [this, guard = alive, generation](bool active, const std::string& status) {
            slint::invoke_from_event_loop([this, guard, generation, active, status] {
                if (!guard->load() || generation != watch_generation) return;
                app->set_monitoring_active(active);
                app->set_monitor_status(status.c_str());
            });
        });
        watcher->start(config.projects_root);
    }

    void refresh_lists() {
        const auto filtered = projects.filter(text(app->get_search_query()), text(app->get_active_section()));
        std::vector<ProjectData> pinned, others;
        for (const auto& item : filtered) {
            ProjectData data{};
            data.id = item.id;
            data.name = item.name.c_str(); data.folder = item.folder.c_str(); data.path = item.path.c_str();
            data.project_type = item.type.c_str(); data.color = parse_color(item.color);
            data.initial = item.initial.c_str(); data.pinned = item.pinned;
            data.updated = item.updated.c_str(); data.tag = item.tag.c_str();
            if (workspace) workspace->fill(data, item);
            (item.pinned ? pinned : others).push_back(std::move(data));
        }
        app->set_pinned_projects(std::make_shared<slint::VectorModel<ProjectData>>(pinned));
        app->set_other_projects(std::make_shared<slint::VectorModel<ProjectData>>(others));
        app->set_all_count(static_cast<int>(projects.get_total_count()));
        app->set_pinned_count(static_cast<int>(projects.get_pinned_count()));
    }

    void refresh_editors() {
        editor_options = IDELauncher::get_available_ides();
        for (const auto& editor : config.custom_editors) {
            std::error_code ec;
            editor_options.push_back({editor.name, editor.executable, std::filesystem::is_regular_file(editor.executable, ec)});
        }
        std::vector<slint::SharedString> labels;
        int selected = -1;
        for (size_t i = 0; i < editor_options.size(); ++i) {
            const auto& editor = editor_options[i];
            labels.emplace_back((editor.name + (editor.is_available ? "" : " — unavailable")).c_str());
            if (editor.name == config.default_ide) selected = static_cast<int>(i);
        }
        if (selected < 0) {
            selected = static_cast<int>(labels.size());
            labels.emplace_back((config.default_ide + " — unavailable").c_str());
            editor_options.push_back({config.default_ide, L"", false});
        }
        app->set_editor_labels(std::make_shared<slint::VectorModel<slint::SharedString>>(labels));
        app->set_editor_index(-1);
        app->set_editor_index(selected);
        app->set_default_ide(config.default_ide.c_str());
        app->set_startup_enabled(config.startup);
        app->set_global_shortcut_enabled(config.global_shortcut);
        app->set_tray_enabled(config.minimize_to_tray);
        selected_custom.clear();
        app->set_custom_name(""); app->set_custom_executable(""); app->set_custom_arguments("");
        for (const auto& editor : config.custom_editors) {
            if (editor.name != config.default_ide) continue;
            selected_custom = editor.name;
            app->set_custom_name(editor.name.c_str());
            app->set_custom_executable(Win32Utils::to_utf8(editor.executable).c_str());
            app->set_custom_arguments(Win32Utils::to_utf8(editor.arguments).c_str());
        }
        app->set_custom_selected(!selected_custom.empty());
    }

    void save_editor() {
        CustomEditor editor { text(app->get_custom_name()), Win32Utils::to_wstring(text(app->get_custom_executable())),
            Win32Utils::to_wstring(text(app->get_custom_arguments())) };
        const auto first = editor.name.find_first_not_of(" \t\r\n"), last = editor.name.find_last_not_of(" \t\r\n");
        editor.name = first == std::string::npos ? "" : editor.name.substr(first, last - first + 1);
        std::error_code ec;
        if (editor.name.empty() || !std::filesystem::is_regular_file(editor.executable, ec)
            || _wcsicmp(std::filesystem::path(editor.executable).extension().c_str(), L".exe") != 0) {
            toast("Enter an editor name and choose an existing .exe application.", true); return;
        }
        for (const auto& builtin : IDELauncher::get_available_ides()) {
            if (CompareStringOrdinal(Win32Utils::to_wstring(editor.name).c_str(), -1,
                Win32Utils::to_wstring(builtin.name).c_str(), -1, TRUE) == CSTR_EQUAL) {
                toast("Use a different name for the custom editor.", true); return;
            }
        }
        auto candidate = config;
        std::erase_if(candidate.custom_editors, [&](const auto& existing) {
            return existing.name == selected_custom || existing.name == editor.name;
        });
        candidate.custom_editors.push_back(editor);
        candidate.default_ide = editor.name;
        if (save_config(std::move(candidate))) { refresh_editors(); toast("Custom editor saved"); }
    }

    void open_project(const slint::SharedString& path) {
        if (workspace) workspace->interact(Win32Utils::to_wstring(text(path)));
        std::wstring executable, arguments;
        for (const auto& editor : config.custom_editors) {
            if (editor.name == config.default_ide) { executable = editor.executable; arguments = editor.arguments; }
        }
        std::string error;
        if (!IDELauncher::launch(config.default_ide, Win32Utils::to_wstring(text(path)), executable, arguments, error)) {
            toast(error, true); return;
        }
        app->set_launched_project_path(path);
        toast("Opened in " + config.default_ide);
        if (!projects.record_launch(text(path))) toast("Editor opened, but recent history could not be saved.", true);
        refresh_lists();
    }

    void wire_callbacks() {
        app->on_search_changed([this](slint::SharedString query) { app->set_search_query(query); refresh_lists(); });
        app->on_section_changed([this](slint::SharedString) { app->set_workspace_open(false); refresh_lists(); });
        app->on_view_mode_changed([this](slint::SharedString mode) {
            auto candidate = config; candidate.view_mode = text(mode);
            if (!save_config(std::move(candidate))) app->set_view_mode(config.view_mode.c_str());
        });
        app->on_toggle_pin([this](slint::SharedString path) {
            projects.toggle_pin(text(path));
            if (!projects.last_error.empty()) toast(projects.last_error, true);
            refresh_lists();
        });
        app->on_copy_path([this](slint::SharedString path) {
            if (Win32Utils::copy_to_clipboard(Win32Utils::to_wstring(text(path)), hwnd)) {
                app->set_copied_project_path(path); toast("Project path copied");
            } else toast("Could not copy the path. The clipboard may be busy; try again.", true);
        });
        app->on_open_project([this](slint::SharedString path) { open_project(path); });
        app->on_refresh_clicked([this] { if (workspace) workspace->refresh_git_all(); restart_watcher(); request_scan(); });
        app->on_change_projects_directory([this] {
            std::wstring picked;
            if (!Win32Utils::pick_folder(hwnd, picked)) return;
            auto candidate = config; candidate.projects_root = Win32Utils::normalize_path(picked);
            if (save_config(std::move(candidate))) {
                projects.replace_projects({}); refresh_lists(); update_directory(); restart_watcher(); request_scan();
            }
        });
        app->on_add_project_clicked([this] {
            std::wstring picked;
            if (!Win32Utils::pick_folder(hwnd, picked)) return;
            auto candidate = config;
            if (std::none_of(candidate.added_projects.begin(), candidate.added_projects.end(), [&](const auto& p) {
                return Win32Utils::same_path(p, picked);
            })) candidate.added_projects.push_back(Win32Utils::normalize_path(picked));
            if (save_config(std::move(candidate))) { request_scan(); toast("Project folder added"); }
        });
        app->on_editor_selection_changed([this](int index) {
            if (index < 0 || static_cast<size_t>(index) >= editor_options.size()) return;
            if (!editor_options[index].is_available) {
                toast("That editor is unavailable. Browse to its executable or choose an installed editor.", true);
                refresh_editors(); return;
            }
            auto candidate = config; candidate.default_ide = editor_options[index].name;
            save_config(std::move(candidate)); refresh_editors();
        });
        app->on_browse_editor([this] {
            std::wstring picked;
            if (Win32Utils::pick_executable(hwnd, picked)) {
                app->set_custom_executable(Win32Utils::to_utf8(picked).c_str());
                if (app->get_custom_name().empty()) app->set_custom_name(Win32Utils::to_utf8(std::filesystem::path(picked).stem().wstring()).c_str());
            }
        });
        app->on_save_editor([this] { save_editor(); });
        app->on_detect_editors([this] { refresh_editors(); toast("Editor list refreshed"); });
        app->on_remove_editor([this] {
            if (selected_custom.empty()) return;
            auto candidate = config;
            std::erase_if(candidate.custom_editors, [&](const auto& item) { return item.name == selected_custom; });
            candidate.default_ide = "System default";
            candidate.custom_ide_path.clear(); candidate.custom_ide_args.clear();
            if (save_config(std::move(candidate))) { refresh_editors(); toast("Custom editor removed"); }
        });
        app->on_startup_toggled([this](bool enabled) {
            const auto previous = config.startup;
            if (!Win32Utils::set_run_at_startup(enabled)) { toast("Windows could not update launch at startup.", true); return; }
            auto candidate = config; candidate.startup = enabled;
            if (!save_config(std::move(candidate))) Win32Utils::set_run_at_startup(previous);
            app->set_startup_enabled(config.startup);
        });
        app->on_global_shortcut_toggled([this](bool enabled) {
            if (enabled && !hotkey_registered && !Win32Utils::register_global_hotkey(hwnd)) {
                toast("Ctrl + Shift + P is already in use or unavailable.", true); return;
            }
            if (!enabled) Win32Utils::unregister_global_hotkey(hwnd);
            const auto previous = hotkey_registered;
            hotkey_registered = enabled;
            auto candidate = config; candidate.global_shortcut = enabled;
            if (!save_config(std::move(candidate))) {
                if (previous) hotkey_registered = Win32Utils::register_global_hotkey(hwnd);
                else { Win32Utils::unregister_global_hotkey(hwnd); hotkey_registered = false; }
            }
            app->set_global_shortcut_enabled(config.global_shortcut);
        });
        app->on_tray_toggled([this](bool enabled) {
            if (enabled && !tray_registered && !Win32Utils::add_tray_icon(hwnd, 1, L"Project Launcher")) {
                toast("Windows could not add the system tray icon.", true); return;
            }
            if (!enabled) Win32Utils::remove_tray_icon(hwnd);
            const auto previous = tray_registered;
            tray_registered = enabled;
            auto candidate = config; candidate.minimize_to_tray = enabled;
            if (!save_config(std::move(candidate))) {
                if (previous) tray_registered = Win32Utils::add_tray_icon(hwnd, 1, L"Project Launcher");
                else { Win32Utils::remove_tray_icon(hwnd); tray_registered = false; }
            }
            app->set_tray_enabled(config.minimize_to_tray);
        });
        app->on_open_nickname_editor([this](slint::SharedString path, slint::SharedString folder, slint::SharedString) {
            app->set_nickname_project_path(path); app->set_nickname_project_folder(folder);
            app->set_nickname_input_val(projects.get_nickname(text(path)).c_str());
            app->set_nickname_modal_open(true);
        });
        app->on_save_nickname([this](slint::SharedString path, slint::SharedString name) {
            if (!projects.set_nickname(text(path), text(name))) toast("The nickname could not be saved.", true);
            refresh_lists();
        });
    }

    void exit_app() { app->hide(); slint::quit_event_loop(); }
    static LRESULT CALLBACK SubclassProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR data) {
        auto* self = reinterpret_cast<AppController*>(data);
        if (message == Win32Utils::WM_SHOW_LAUNCHER) { self->show_and_focus(); return 0; }
        if (message == WM_SETTINGCHANGE) self->update_motion_preference();
        if (self->taskbar_created && message == self->taskbar_created && self->config.minimize_to_tray) {
            self->tray_registered = Win32Utils::add_tray_icon(window, 1, L"Project Launcher");
            if (!self->tray_registered) { self->show_and_focus(); self->toast("The tray icon could not be restored.", true); }
            return 0;
        }
        if (message == WM_HOTKEY && wparam == Win32Utils::HOTKEY_ID_TOGGLE) { self->show_and_focus(); return 0; }
        if (message == Win32Utils::WM_TRAYICON) {
            if (lparam == WM_LBUTTONUP) { self->show_and_focus(); return 0; }
            if (lparam == WM_RBUTTONUP) { POINT point; GetCursorPos(&point); Win32Utils::show_tray_menu(window, point); return 0; }
        }
        if (message == WM_COMMAND) {
            if (LOWORD(wparam) == 1001) { self->show_and_focus(); return 0; }
            if (LOWORD(wparam) == 1002) { self->exit_app(); return 0; }
        }
        if (message == WM_SYSCOMMAND && (wparam & 0xfff0) == SC_MINIMIZE
            && self->config.minimize_to_tray && self->tray_registered) {
            self->hide_to_tray();
            return 0;
        }
        return DefSubclassProc(window, message, wparam, lparam);
    }
};

#ifndef PROJECT_LAUNCHER_NO_ENTRYPOINT
int main() {
    if (!std::getenv("SLINT_BACKEND")) _putenv_s("SLINT_BACKEND", "winit-software");
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool minimized = false;
    DWORD signal_group = 0;
    std::filesystem::path config_file;
    for (int i = 1; argv && i < argc; ++i) {
        if (std::wstring(argv[i]) == L"--minimized") minimized = true;
        if (std::wstring(argv[i]) == L"--signal-group" && i + 1 < argc) signal_group = std::wcstoul(argv[++i], nullptr, 10);
        if (std::wstring(argv[i]) == L"--config" && i + 1 < argc) config_file = argv[++i];
    }
    if (argv) LocalFree(argv);
    if (signal_group) return ProcessRunner::signal_group(signal_group);
    HANDLE instance = Win32Utils::acquire_single_instance_mutex(L"Local\\ProjectLauncher_SingleInstance_Mutex_v1");
    if (!instance) { Win32Utils::focus_existing_instance(L"Project Launcher"); return 0; }
    try {
        auto config = LauncherConfig::load(config_file);
        auto app = AppWindow::create();
        AppController controller(app, config);
        controller.initialize(minimized);
        slint::run_event_loop(slint::EventLoopMode::RunUntilQuit);
    } catch (const std::exception& error) {
        MessageBoxW(nullptr, Win32Utils::to_wstring(error.what()).c_str(), L"Project Launcher could not start", MB_OK | MB_ICONERROR);
        CloseHandle(instance);
        return 1;
    }
    ReleaseMutex(instance);
    CloseHandle(instance);
}
#endif
