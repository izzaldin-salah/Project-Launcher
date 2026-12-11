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
#include <fstream>
#include <memory>

namespace {
slint::Color parse_color(const std::string& hex) {
    unsigned r = 26, g = 36, b = 35;
    if (hex.size() == 7 && hex[0] == '#') std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b);
    return slint::Color::from_rgb_uint8(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
}
std::string text(const slint::SharedString& value) { return std::string(value.data(), value.size()); }
slint::Color stack_dot_color(const std::string& stack) {
    if (stack == "React") return parse_color("#2563EB");
    if (stack == "Next.js") return parse_color("#1A1D1F");
    if (stack == "Rust") return parse_color("#D97706");
    if (stack == "Go") return parse_color("#0891B2");
    if (stack == "Python") return parse_color("#16A34A");
    if (stack == "C++") return parse_color("#7C3AED");
    if (stack == "Flutter") return parse_color("#0284C7");
    if (stack == "TypeScript") return parse_color("#3B82F6");
    if (stack == "Node.js") return parse_color("#15803D");
    if (stack == "Vue") return parse_color("#3F9F79");
    if (stack == "Svelte") return parse_color("#EA580C");
    if (stack == "Angular") return parse_color("#DC2626");
    if (stack == "Astro") return parse_color("#D5678B");
    if (stack == "Vite") return parse_color("#7C3AED");
    if (stack == "Electron") return parse_color("#0891B2");
    if (stack == "JavaScript") return parse_color("#CA8A04");
    if (stack == "Dart") return parse_color("#0284C7");
    if (stack == "Java" || stack == "Swift" || stack == "HTML") return parse_color("#EA580C");
    if (stack == "Kotlin" || stack == ".NET" || stack == "F#" || stack == "Elixir") return parse_color("#7C3AED");
    if (stack == "PHP") return parse_color("#4F46E5");
    if (stack == "Ruby") return parse_color("#DC2626");
    if (stack == "Zig") return parse_color("#D97706");
    if (stack == "CSS") return parse_color("#2563EB");
    if (stack == "C") return parse_color("#475569");
    if (stack == "Shell") return parse_color("#0F766E");
    return parse_color("#1A1D1F");
}
std::string short_editor(const std::string& name) {
    if (name == "Visual Studio Code") return "VS Code";
    if (name == "System default") return "System Default";
    return name;
}
std::string editor_hint_for(const DetectedIDE& ed) {
    if (ed.name == "Visual Studio Code") return "code \"<project-path>\"";
    if (ed.name == "Antigravity IDE") return "antigravity-ide \"<project-path>\"";
    if (ed.name == "Cursor") return "cursor \"<project-path>\"";
    if (ed.name == "Zed") return "zed \"<project-path>\"";
    if (ed.name == "System default") return "Opens folder with OS file handler";
    return Win32Utils::to_utf8(ed.exe_path);
}
std::string editor_icon_id(const DetectedIDE& ed, bool is_custom) {
    if (is_custom) return "custom";
    if (ed.name == "Visual Studio Code") return "vscode";
    if (ed.name == "Antigravity IDE") return "antigravity";
    if (ed.name == "Cursor") return "cursor";
    if (ed.name == "Zed") return "zed";
    if (ed.name == "System default") return "system";
    return "custom";
}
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
        hooks.event = [this](std::string label, std::string detail) { push_event(std::move(label), std::move(detail)); };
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
                push_event("Rescanned workspace", std::to_string(projects.get_total_count()) + " projects indexed");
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
    std::vector<ActivityEventData> activity_events;
    slint::Timer toast_timer;
    slint::Timer settings_notice_timer;

    void push_event(std::string label, std::string detail) {
        SYSTEMTIME t = {};
        GetLocalTime(&t);
        char ts[32];
        std::snprintf(ts, sizeof(ts), "%02u:%02u:%02u", t.wHour, t.wMinute, t.wSecond);
        ActivityEventData item{ label.c_str(), detail.c_str(), ts };
        activity_events.insert(activity_events.begin(), std::move(item));
        if (activity_events.size() > 25) activity_events.resize(25);
        app->set_activity_events(std::make_shared<slint::VectorModel<ActivityEventData>>(activity_events));
    }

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

    void toast(const std::string& message, bool error = false, const std::string& detail = "") {
        app->set_toast_message(message.c_str());
        app->set_toast_detail(detail.c_str());
        app->set_toast_type(error ? "error" : "copied");
        app->set_toast_visible(true);
        if (!error && text(app->get_active_section()) == "settings") {
            app->set_settings_saved_notice(message.c_str());
            settings_notice_timer.start(slint::TimerMode::SingleShot, std::chrono::milliseconds(2200), [this] {
                app->set_settings_saved_notice("");
            });
        }
        toast_timer.start(slint::TimerMode::SingleShot, std::chrono::milliseconds(error ? 5000 : 2200), [this] {
            app->set_toast_visible(false);
            app->set_toast_detail("");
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
        sync_settings_metadata();
        return true;
    }

    void sync_settings_metadata() {
        const auto active_file = config.settings_file.empty() ? LauncherConfig::get_config_file_path() : config.settings_file;
        app->set_settings_file_path(Win32Utils::to_utf8(active_file.wstring()).c_str());
        app->set_settings_json_text(config.dump_json().c_str());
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
        const auto& all = projects.get_all_projects();
        const auto active_stack = text(app->get_stack_filter());
        const auto filtered = projects.filter(text(app->get_search_query()), text(app->get_active_section()), active_stack);

        auto to_project_data = [&](const ProjectItem& item) {
            ProjectData data{};
            data.id = item.id;
            data.name = item.name.c_str(); data.folder = item.folder.c_str(); data.path = item.path.c_str();
            data.project_type = item.type.c_str(); data.color = parse_color(item.color);
            data.initial = item.initial.c_str(); data.pinned = item.pinned;
            data.updated = item.updated.c_str(); data.tag = item.tag.c_str();
            if (workspace) workspace->fill(data, item);
            return data;
        };

        std::vector<ProjectData> working, visible;
        int dirty_git_total = 0;
        for (const auto& item : all) {
            const auto d = to_project_data(item);
            if (d.pinned) working.push_back(d);
            if (d.git_changed) ++dirty_git_total;
        }
        for (const auto& item : filtered) {
            auto d = to_project_data(item);
            if (active_stack == "Dirty" && !d.git_changed) continue;
            visible.push_back(std::move(d));
        }

        // Sidebar STACKS + Main Filter Chips (supports every detected language/framework)
        static const char* SIDEBAR_STACK_ORDER[] = {
            "React", "Next.js", "TypeScript", "JavaScript", "Vue", "Svelte", "Angular", "Astro",
            "Node.js", "Vite", "Electron", "React Native", "Rust", "Go", "Python", "C++", "C",
            "Flutter", "Dart", ".NET", "Java", "Kotlin", "Swift", "PHP", "Ruby", "Zig",
            "Elixir", "Erlang", "Scala", "Haskell", "Lua", "Solidity", "GraphQL",
            "HTML", "CSS", "Shell", "R", "Julia", "Perl", "Nim", "Clojure", "OCaml",
            "F#", "Fortran", "Groovy", "WebAssembly", "Markdown"
        };
        std::map<std::string, int> stack_totals;
        for (const auto& item : all) {
            std::set<std::string> seen;
            for (const auto& s : item.stacks) if (!s.empty() && s != "Folder") seen.insert(s);
            if (seen.empty() && !item.type.empty() && item.type != "Folder") seen.insert(item.type);
            for (const auto& s : seen) ++stack_totals[s];
        }
        std::vector<StackNavItem> stack_nav;
        std::set<std::string> added_stacks;
        for (const char* name : SIDEBAR_STACK_ORDER) {
            const auto it = stack_totals.find(name);
            if (it != stack_totals.end() && it->second > 0) {
                stack_nav.push_back({ name, it->second });
                added_stacks.insert(name);
            }
        }
        for (const auto& [name, cnt] : stack_totals) {
            if (cnt > 0 && !added_stacks.contains(name)) stack_nav.push_back({ name.c_str(), cnt });
        }
        std::vector<FilterChipItem> chips;
        chips.push_back({ "All", "All", slint::Color::from_rgb_uint8(0xE5, 0xA9, 0x10), false });
        for (size_t i = 0; i < stack_nav.size() && chips.size() < 8; ++i) {
            const std::string name = text(stack_nav[i].name);
            chips.push_back({ name.c_str(), name.c_str(), stack_dot_color(name), true });
        }
        if (dirty_git_total > 0) {
            chips.push_back({ "Dirty", ("Dirty Git (" + std::to_string(dirty_git_total) + ")").c_str(),
                slint::Color::from_rgb_uint8(0xEA, 0x58, 0x0C), true });
        }

        // Watched Folders list
        std::vector<WatchedFolderData> folders;
        std::error_code ec;
        {
            const std::filesystem::path root(config.projects_root);
            int root_cnt = 0;
            for (const auto& item : all) {
                if (Win32Utils::same_path(std::filesystem::path(item.wpath).parent_path().wstring(), config.projects_root)) ++root_cnt;
            }
            folders.push_back({ Win32Utils::to_utf8(config.projects_root).c_str(), true, std::filesystem::is_directory(root, ec), root_cnt });
        }
        for (const auto& extra : config.added_projects) {
            const bool present = std::filesystem::is_directory(extra, ec);
            int cnt = 0;
            for (const auto& item : all) {
                if (Win32Utils::same_path(item.wpath, extra) || Win32Utils::same_path(std::filesystem::path(item.wpath).parent_path().wstring(), extra)) ++cnt;
            }
            folders.push_back({ Win32Utils::to_utf8(extra).c_str(), false, present, cnt });
        }

        app->set_working_projects(std::make_shared<slint::VectorModel<ProjectData>>(working));
        app->set_visible_projects(std::make_shared<slint::VectorModel<ProjectData>>(visible));
        app->set_stack_counts(std::make_shared<slint::VectorModel<StackNavItem>>(stack_nav));
        app->set_filter_chips(std::make_shared<slint::VectorModel<FilterChipItem>>(chips));
        app->set_watched_folders(std::make_shared<slint::VectorModel<WatchedFolderData>>(folders));
        app->set_watched_folder_count(static_cast<int>(folders.size()));
        app->set_dirty_count(dirty_git_total);
        app->set_all_count(static_cast<int>(projects.get_total_count()));
        app->set_pinned_count(static_cast<int>(projects.get_pinned_count()));
        if (workspace) workspace->refresh_running_processes();
        sync_settings_metadata();
    }

    void refresh_editors() {
        editor_options = IDELauncher::get_available_ides();
        const size_t builtin_count = editor_options.size();
        for (const auto& editor : config.custom_editors) {
            std::error_code ec;
            editor_options.push_back({editor.name, editor.executable, std::filesystem::is_regular_file(editor.executable, ec)});
        }
        std::vector<slint::SharedString> labels;
        std::vector<EditorCardItem> cards;
        int selected = -1;
        for (size_t i = 0; i < editor_options.size(); ++i) {
            const auto& editor = editor_options[i];
            labels.emplace_back((editor.name + (editor.is_available ? "" : " — unavailable")).c_str());
            const bool is_custom = i >= builtin_count;
            cards.push_back({ static_cast<int>(i), short_editor(editor.name).c_str(), editor_hint_for(editor).c_str(), editor.is_available, is_custom, editor_icon_id(editor, is_custom).c_str() });
            if (editor.name == config.default_ide) selected = static_cast<int>(i);
        }
        if (selected < 0) {
            selected = static_cast<int>(labels.size());
            labels.emplace_back((config.default_ide + " — unavailable").c_str());
            editor_options.push_back({config.default_ide, L"", false});
            cards.push_back({ selected, short_editor(config.default_ide).c_str(), "Unavailable", false, true, "custom" });
        }
        if (config.custom_editors.empty()) {
            cards.push_back({ -1, "Custom .exe", "Specify an executable path below", true, true, "custom" });
        }
        app->set_editor_labels(std::make_shared<slint::VectorModel<slint::SharedString>>(labels));
        app->set_editor_cards(std::make_shared<slint::VectorModel<EditorCardItem>>(cards));
        app->set_editor_index(-1);
        app->set_editor_index(selected);
        app->set_default_ide(config.default_ide.c_str());
        app->set_short_editor_label(short_editor(config.default_ide).c_str());
        app->set_startup_enabled(config.startup);
        app->set_global_shortcut_enabled(config.global_shortcut);
        app->set_tray_enabled(config.minimize_to_tray);
        selected_custom.clear();
        app->set_custom_name("");
        app->set_custom_executable(Win32Utils::to_utf8(config.custom_ide_path).c_str());
        app->set_custom_arguments(Win32Utils::to_utf8(config.custom_ide_args).c_str());
        for (const auto& editor : config.custom_editors) {
            if (editor.name != config.default_ide) continue;
            selected_custom = editor.name;
            app->set_custom_name(editor.name.c_str());
            app->set_custom_executable(Win32Utils::to_utf8(editor.executable).c_str());
            app->set_custom_arguments(Win32Utils::to_utf8(editor.arguments).c_str());
        }
        app->set_custom_selected(!selected_custom.empty());
        sync_settings_metadata();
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
        const auto pname = std::filesystem::path(Win32Utils::to_wstring(text(path))).filename().wstring();
        push_event("Launched in " + short_editor(config.default_ide), Win32Utils::to_utf8(pname));
        toast("Opened in " + short_editor(config.default_ide), false, text(path));
        if (!projects.record_launch(text(path))) toast("Editor opened, but recent history could not be saved.", true);
        refresh_lists();
    }

    void add_extra_folder(const std::wstring& folder_path) {
        std::error_code ec;
        const auto norm = Win32Utils::normalize_path(folder_path);
        if (norm.empty() || !std::filesystem::is_directory(norm, ec)) {
            toast("Folder does not exist on disk.", true);
            return;
        }
        if (Win32Utils::same_path(norm, config.projects_root)) {
            toast("That folder is already your primary PROJECTS root.", true);
            return;
        }
        auto candidate = config;
        if (std::none_of(candidate.added_projects.begin(), candidate.added_projects.end(), [&](const auto& p) {
            return Win32Utils::same_path(p, norm);
        })) candidate.added_projects.push_back(norm);
        if (save_config(std::move(candidate))) {
            push_event("Added watched folder", Win32Utils::to_utf8(norm));
            toast("Added watched folder", false, Win32Utils::to_utf8(norm));
            request_scan();
        }
    }

    void scaffold_sample_project(const std::string& raw_name, const std::string& stack) {
        std::string name = raw_name;
        const auto s = name.find_first_not_of(" \t\r\n"), e = name.find_last_not_of(" \t\r\n");
        name = (s == std::string::npos) ? "" : name.substr(s, e - s + 1);
        if (name.empty() || name.find_first_of("\\/:*?\"<>|") != std::string::npos || name == "." || name == "..") {
            toast("Enter a valid folder name.", true); return;
        }
        std::error_code ec;
        const auto target = std::filesystem::path(config.projects_root) / Win32Utils::to_wstring(name);
        if (std::filesystem::exists(target, ec)) {
            toast("A folder with that name already exists.", true); return;
        }
        if (!std::filesystem::create_directories(target, ec)) {
            toast("Could not create project folder.", true); return;
        }
        auto write_text = [&](const char* rel, const std::string& content) {
            const auto file = target / rel;
            std::filesystem::create_directories(file.parent_path(), ec);
            std::ofstream out(file, std::ios::binary);
            out << content;
        };
        if (stack == "Rust") {
            write_text("Cargo.toml", "[package]\nname = \"" + name + "\"\nversion = \"0.1.0\"\nedition = \"2021\"\ndescription = \"New Rust workspace\"\n");
            write_text("src/main.rs", "fn main() { println!(\"Hello from " + name + "\"); }\n");
        } else if (stack == "Go") {
            write_text("go.mod", "module example.com/" + name + "\n\ngo 1.22\n");
            write_text("main.go", "package main\nfunc main() {}\n");
        } else if (stack == "Python") {
            write_text("pyproject.toml", "[project]\nname = \"" + name + "\"\nversion = \"0.1.0\"\ndescription = \"New Python workspace\"\n");
            write_text("main.py", "print(\"ready\")\n");
        } else if (stack == "C++") {
            write_text("CMakeLists.txt", "cmake_minimum_required(VERSION 3.21)\nproject(" + name + ")\n");
            write_text("main.cpp", "int main() { return 0; }\n");
        } else if (stack == "Flutter") {
            write_text("pubspec.yaml", "name: " + name + "\ndescription: Cross-platform Flutter workspace\nversion: 1.0.0\n");
            write_text("lib/main.dart", "void main() {}\n");
        } else if (stack == "Next.js") {
            write_text("package.json", "{\n  \"name\": \"" + name + "\",\n  \"description\": \"Next.js workspace\",\n  \"dependencies\": { \"next\": \"15.0.0\", \"react\": \"19.0.0\" },\n  \"scripts\": { \"dev\": \"next dev\", \"build\": \"next build\" }\n}\n");
        } else {
            write_text("package.json", "{\n  \"name\": \"" + name + "\",\n  \"description\": \"React web workspace\",\n  \"dependencies\": { \"react\": \"19.0.0\" },\n  \"scripts\": { \"dev\": \"vite\", \"build\": \"vite build\" }\n}\n");
        }
        push_event("Scaffolded " + name, stack + " workspace created");
        toast("Discovered \"" + name + "\"", false, stack + " workspace added");
        request_scan();
    }

    void wire_callbacks() {
        app->on_search_changed([this](slint::SharedString query) { app->set_search_query(query); refresh_lists(); });
        app->on_section_changed([this](slint::SharedString) { app->set_workspace_open(false); refresh_lists(); });
        app->on_stack_filter_changed([this](slint::SharedString st) { app->set_stack_filter(st); refresh_lists(); });
        app->on_view_mode_changed([this](slint::SharedString mode) {
            auto candidate = config; candidate.view_mode = text(mode);
            if (!save_config(std::move(candidate))) app->set_view_mode(config.view_mode.c_str());
        });
        app->on_toggle_pin([this](slint::SharedString path) {
            const bool pinned_now = projects.toggle_pin(text(path));
            if (!projects.last_error.empty()) toast(projects.last_error, true);
            else toast(pinned_now ? "Pinned to Working now" : "Removed from Working now", false, text(path));
            refresh_lists();
        });
        app->on_copy_path([this](slint::SharedString path) {
            if (Win32Utils::copy_to_clipboard(Win32Utils::to_wstring(text(path)), hwnd)) {
                app->set_copied_project_path(path); toast("Path copied to clipboard", false, text(path));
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
            add_extra_folder(picked);
        });
        app->on_add_folder_path([this](slint::SharedString p) { add_extra_folder(Win32Utils::to_wstring(text(p))); });
        app->on_remove_folder_path([this](slint::SharedString p) {
            if (config.remove_added_project(Win32Utils::to_wstring(text(p)))) {
                sync_settings_metadata();
                push_event("Removed watched folder", text(p));
                toast("Removed watched folder");
                request_scan();
            }
        });
        app->on_create_sample_project([this](slint::SharedString n, slint::SharedString s) { scaffold_sample_project(text(n), text(s)); });
        app->on_editor_selection_changed([this](int index) {
            if (index < 0) { save_editor(); return; }
            if (static_cast<size_t>(index) >= editor_options.size()) return;
            if (!editor_options[index].is_available) {
                toast("That editor is unavailable. Browse to its executable or choose an installed editor.", true);
                refresh_editors(); return;
            }
            auto candidate = config; candidate.default_ide = editor_options[index].name;
            if (save_config(std::move(candidate))) {
                refresh_editors();
                toast("Default editor saved: " + short_editor(config.default_ide));
            }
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
        app->on_minimize_to_tray_requested([this] {
            if (tray_registered) hide_to_tray();
            else app->set_tray_overlay_open(true);
        });
        app->on_copy_settings_json([this] {
            if (Win32Utils::copy_to_clipboard(Win32Utils::to_wstring(config.dump_json()), hwnd)) toast("Copied settings.json");
            else toast("Could not copy settings.json.", true);
        });
        app->on_export_settings_json([this] {
            std::wstring dir;
            if (!Win32Utils::pick_folder(hwnd, dir)) return;
            const auto out_path = std::filesystem::path(dir) / L"settings.json";
            std::ofstream out(out_path, std::ios::binary);
            if (!out) { toast("Could not export settings.json.", true); return; }
            out << config.dump_json();
            toast("Exported settings.json", false, Win32Utils::to_utf8(out_path.wstring()));
        });
        app->on_startup_toggled([this](bool enabled) {
            const auto previous = config.startup;
            if (!Win32Utils::set_run_at_startup(enabled)) { toast("Windows could not update launch at startup.", true); return; }
            auto candidate = config; candidate.startup = enabled;
            if (!save_config(std::move(candidate))) Win32Utils::set_run_at_startup(previous);
            else toast("Windows startup preference saved");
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
            } else toast("Global hotkey preference saved");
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
            } else toast("System tray preference saved");
            app->set_tray_enabled(config.minimize_to_tray);
        });
        app->on_open_customize_modal([this](slint::SharedString path) {
            const auto wpath = Win32Utils::normalize_path(Win32Utils::to_wstring(text(path)));
            const auto& all = projects.get_all_projects();
            const auto it = std::find_if(all.begin(), all.end(), [&](const auto& p) { return Win32Utils::same_path(p.wpath, wpath); });
            if (it == all.end()) return;
            app->set_customize_project_path(it->path.c_str());
            app->set_customize_project_folder(it->folder.c_str());
            app->set_customize_nickname_val(projects.get_nickname(it->path).c_str());
            std::string icon = "folder", sym, col = it->color;
            for (const auto& [k, p] : config.project_presets) {
                if (Win32Utils::same_path(k, wpath)) {
                    const bool is_builtin = p.icon == "folder" || p.icon == "globe" || p.icon == "cpu" || p.icon == "layers"
                        || p.icon == "rocket" || p.icon == "terminal" || p.icon == "database" || p.icon == "box"
                        || p.icon == "shield" || p.icon == "flame" || p.icon == "compass" || p.icon == "code";
                    if (is_builtin) icon = p.icon; else sym = p.icon;
                    if (!p.color.empty()) col = p.color;
                    break;
                }
            }
            app->set_customize_preset_icon(icon.c_str());
            app->set_customize_custom_symbol(sym.c_str());
            app->set_customize_color(parse_color(col));
            app->set_customize_color_hex(col.c_str());
            app->set_customize_modal_open(true);
            if (workspace) workspace->refresh_customize_image(wpath);
        });
        app->on_save_customization([this](slint::SharedString path, slint::SharedString name, slint::SharedString ic, slint::SharedString col) {
            const auto wpath = Win32Utils::normalize_path(Win32Utils::to_wstring(text(path)));
            if (!projects.set_nickname(text(path), text(name))) { toast("The nickname could not be saved.", true); return; }
            if (!config.set_project_preset(wpath, { text(ic), text(col) })) { toast("Project appearance could not be saved.", true); return; }
            sync_settings_metadata();
            toast("Project appearance updated", false, "Saved to settings.json");
            refresh_lists();
        });
        app->on_reset_customization([this](slint::SharedString path) {
            const auto wpath = Win32Utils::normalize_path(Win32Utils::to_wstring(text(path)));
            projects.set_nickname(text(path), "");
            config.set_project_preset(wpath, {}, true);
            sync_settings_metadata();
            toast("Default appearance restored");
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
