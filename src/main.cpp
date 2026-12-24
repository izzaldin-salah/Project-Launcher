#include "app_window.h"
#include "app_updater.hpp"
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
#include <windowsx.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commctrl.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cwchar>
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <thread>
#include <unordered_map>
#include <utility>

namespace {
slint::Color parse_color(const std::string& hex) {
    unsigned r = 26, g = 36, b = 35;
    if (hex.size() == 7 && hex[0] == '#') std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b);
    return slint::Color::from_rgb_uint8(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
}
std::string text(const slint::SharedString& value) { return std::string(value.data(), value.size()); }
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
std::string format_bytes(std::uint64_t bytes) {
    char buf[64];
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
        return buf;
    }
    if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(bytes) / 1024.0);
        return buf;
    }
    return std::to_string(bytes) + " B";
}
std::int64_t now_epoch_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
bool looks_like_mono_detail(const std::string& detail) {
    if (detail.empty()) return false;
    return detail.find('\\') != std::string::npos
        || detail.find("://") != std::string::npos
        || (detail.size() >= 2 && detail[0] == '~' && detail[1] == '/');
}
std::string middle_truncate_path(const std::string& raw, size_t max_len = 40) {
    if (raw.size() <= max_len || raw.find("://") != std::string::npos) return raw;
    const bool has_back = raw.find('\\') != std::string::npos;
    const bool has_fwd = raw.find('/') != std::string::npos;
    if (!has_back && !has_fwd) return raw;
    const char sep = has_back ? '\\' : '/';
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos <= raw.size()) {
        const size_t next = raw.find(sep, pos);
        const std::string seg = next == std::string::npos ? raw.substr(pos) : raw.substr(pos, next - pos);
        if (!seg.empty()) parts.push_back(seg);
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    if (parts.size() <= 2) return raw;
    const std::string sep_str(1, sep);
    const std::string ellipsis = "\xE2\x80\xA6";
    const std::string two_tail = parts.front() + sep_str + ellipsis + sep_str + parts[parts.size() - 2] + sep_str + parts.back();
    if (two_tail.size() <= max_len) return two_tail;
    return parts.front() + sep_str + ellipsis + sep_str + parts.back();
}
}

class AppController {
public:
    AppController(slint::ComponentHandle<AppWindow> window, LauncherConfig& profile, std::wstring helper = {})
        : app(window), config(profile), projects(profile, false), signal_helper(std::move(helper)) {}

    ~AppController() {
        alive->store(false);
        update_cancel.store(true);
        toast_cleanup_timer.stop();
        feedback_clear_timer.stop();
        auto_update_timer.stop();
        update_exit_timer.stop();
        if (update_worker.joinable()) update_worker.join();
        workspace.reset();
        watcher.reset();
        scanner.reset();
        if (hwnd) {
            RemoveWindowSubclass(hwnd, SubclassProc, 1);
            if (hotkey_registered) Win32Utils::unregister_global_hotkey(hwnd);
            if (tray_registered) Win32Utils::remove_tray_icon(hwnd);
        }
        set_high_res_timer(false);
    }

    void set_updater_hooks(std::shared_ptr<AppUpdater::Hooks> hooks) {
        updater_hooks = std::move(hooks);
        const bool installed = (updater_hooks && updater_hooks->is_installed_app)
            ? updater_hooks->is_installed_app()
            : AppUpdater::is_installed_via_installer();
        app->set_update_is_installed(installed);
    }

    bool is_update_busy() const { return update_busy.load(); }

    void initialize(bool minimized) {
        update_motion_preference();
        app->set_toasts(toast_model);
        app->set_app_version(AppUpdater::current_version().c_str());
        app->set_auto_check_updates(config.auto_check_updates);
        app->set_update_is_installed(AppUpdater::is_installed_via_installer());
        AppUpdater::cleanup_old_updates(updates_root());
        const auto username = Win32Utils::to_utf8(Win32Utils::get_current_user_name());
        app->set_user_name(username.c_str());
        app->set_user_initials(Win32Utils::first_character(username).c_str());
        update_directory();
        app->set_view_mode(config.view_mode.c_str());
        app->set_sort_mode(config.sort_mode.c_str());
        app->set_colored_sidebar_icons(config.colored_sidebar_icons);
        app->set_colored_project_icons(config.colored_project_icons);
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
        hooks.toast_rich = [this](std::string title, std::string detail, bool error, bool mono) {
            return push_toast(title, detail, error ? ToastKind::Error : ToastKind::Success, "", {}, "", mono);
        };
        hooks.toast_loading = [this](std::string title, std::string detail, bool mono) {
            return push_toast(title, detail, ToastKind::Loading, "", {}, "", mono);
        };
        hooks.morph_toast = [this](int id, std::string title, std::string detail, bool error, bool mono, bool push_if_missing) {
            update_toast(id, title, detail, error ? ToastKind::Error : ToastKind::Success, "", {}, "", mono, push_if_missing);
        };
        hooks.toast_action = [this](std::string title, std::string detail, std::string action_label, std::function<void()> cb) {
            push_toast(title, detail, ToastKind::Info, action_label, std::move(cb));
        };
        hooks.event = [this](std::string label, std::string detail) { push_event(std::move(label), std::move(detail)); };
        hooks.notify_inbox = [this](std::string dedupe_key, std::string kind, std::string title, std::string detail,
                                    bool detail_mono, std::string action_label, std::function<void()> on_action,
                                    std::string secondary_label, std::function<void()> on_secondary) {
            push_inbox(std::move(dedupe_key), std::move(kind), std::move(title), std::move(detail), detail_mono,
                       std::move(action_label), std::move(on_action), std::move(secondary_label), std::move(on_secondary));
        };
        hooks.remove_inbox = [this](std::string dedupe_key) { remove_inbox_by_key(dedupe_key); };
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
                std::vector<std::pair<std::string, std::wstring>> newly_discovered;
                std::set<std::wstring> next_known;
                for (const auto& item : items) {
                    const auto norm = Win32Utils::normalize_path(item.wpath);
                    next_known.insert(norm);
                    if (initial_scan_done && !known_project_paths.contains(norm)) {
                        newly_discovered.emplace_back(item.name, norm);
                    }
                }
                known_project_paths = std::move(next_known);
                const bool was_initialized = initial_scan_done;
                initial_scan_done = true;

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

                if (!app->get_onboarding_open()) {
                    // Check for missing watched folders -> single deduplicated actionable inbox warning
                    std::error_code ec;
                    std::wstring missing_folder;
                    if (!config.projects_root.empty() && !std::filesystem::is_directory(config.projects_root, ec)) {
                        missing_folder = config.projects_root;
                    } else {
                        for (const auto& extra : config.added_projects) {
                            if (!std::filesystem::is_directory(extra, ec)) { missing_folder = extra; break; }
                        }
                    }
                    if (!missing_folder.empty()) {
                        push_inbox("missing-folder", "warning", "Watched folder missing",
                                   Win32Utils::to_utf8(missing_folder), true,
                                   "Fix folder", [this] {
                                       app->set_activity_open(false);
                                       app->set_workspace_open(false);
                                       app->set_active_section("folders");
                                   });
                    } else {
                        remove_inbox_by_key("missing-folder");
                    }

                    // Notify only when genuinely new project folders appear on disk after initial boot
                    if (was_initialized && !newly_discovered.empty()) {
                        const std::string title = newly_discovered.size() == 1
                            ? "New project detected"
                            : (std::to_string(newly_discovered.size()) + " new projects detected");
                        std::string detail = newly_discovered.front().first;
                        for (size_t i = 1; i < newly_discovered.size() && i < 3; ++i) {
                            detail += ", " + newly_discovered[i].first;
                        }
                        if (newly_discovered.size() > 3) detail += "…";
                        const auto first_path = newly_discovered.front().second;
                        const bool single = newly_discovered.size() == 1;
                        push_inbox("new-projects", "info", title, detail, false,
                                   single ? "Open" : "View all", [this, single, first_path] {
                                       app->set_activity_open(false);
                                       app->set_active_section("all");
                                       app->set_stack_filter("All");
                                       app->set_search_query("");
                                       refresh_lists();
                                       if (single && workspace) workspace->open_workspace(first_path, true);
                                   });
                    }
                    if (!error.empty()) toast(error, true);
                }
            });
        });
        if (!minimized) set_high_res_timer(true);
        if (!config.onboarding_completed) {
            open_onboarding();
        } else {
            restart_watcher();
            request_scan();
        }
    }

    // Request 1ms Windows timer resolution while visible so Slint's VSync / animation
    // waits don't quantize to 15.6ms jitter, and release it immediately when hidden to tray.
    void set_high_res_timer(bool enable) {
        if (enable == high_res_timer_active) return;
        if (enable) {
            if (timeBeginPeriod(1) == TIMERR_NOERROR) high_res_timer_active = true;
        } else {
            timeEndPeriod(1);
            high_res_timer_active = false;
        }
    }

    // Keep Slint's visibility and software-renderer damage state in sync with
    // the native window. Showing a previously hidden Slint window invalidates
    // the full surface, which Windows may have discarded while it was hidden.
    void hide_to_tray() {
        set_high_res_timer(false);
        app->hide();
    }

    void show_and_focus() {
        set_high_res_timer(true);
        app->window().set_minimized(false);
        app->show();
        app->window().request_redraw();
        if (hwnd) SetForegroundWindow(hwnd);
    }

    enum class ToastKind { Default, Success, Warning, Error, Info, Loading };

    int push_toast(const std::string& title, const std::string& detail = "",
                   ToastKind kind = ToastKind::Success, const std::string& action_label = "",
                   std::function<void()> on_action = {}, const std::string& cancel_label = "",
                   bool force_mono = false) {
        if (app->get_activity_open()) {
            clear_toasts();
            return 0;
        }
        const std::string variant = kind == ToastKind::Loading ? "loading"
            : (kind == ToastKind::Error ? "error"
            : (kind == ToastKind::Warning ? "warning"
            : (kind == ToastKind::Info ? "info"
            : (kind == ToastKind::Default ? "default" : "success"))));
        const int duration_ms = kind == ToastKind::Loading
            ? 0
            : (!action_label.empty() ? 4500 : (kind == ToastKind::Error ? 3600 : 2400));
        const bool mono = force_mono || looks_like_mono_detail(detail);
        const std::string display_detail = mono ? middle_truncate_path(detail) : detail;

        // Deduplicate identical active toast in-place and restart its timer.
        for (size_t i = active_toasts.size(); i > 0; --i) {
            const size_t idx = i - 1;
            auto& existing = active_toasts[idx];
            if (!existing.exiting && existing.title == title && existing.detail == display_detail && existing.variant == variant) {
                existing.action_label = action_label;
                existing.cancel_label = cancel_label;
                existing.on_action = std::move(on_action);
                existing.duration_ms = duration_ms;
                existing.generation += 1;
                toast_model->set_row_data(idx, to_toast_data(existing));
                sync_toast_summary();
                app->window().request_redraw();
                return existing.id;
            }
        }

        const bool immediate = !app->get_motion_enabled();
        const int assigned_id = next_toast_id++;
        active_toasts.push_back(ManagedToast{
            assigned_id,
            title,
            display_detail,
            mono,
            variant,
            action_label,
            cancel_label,
            std::move(on_action),
            duration_ms,
            immediate,
            false,
            1,
            0,
            {}
        });
        toast_model->push_back(to_toast_data(active_toasts.back()));
        recompute_toast_depths();
        sync_toast_summary();
        schedule_toast_cleanup();
        app->window().request_redraw();
        return assigned_id;
    }

    int update_toast(int id, const std::string& title, const std::string& detail = "",
                     ToastKind kind = ToastKind::Success, const std::string& action_label = "",
                     std::function<void()> on_action = {}, const std::string& cancel_label = "",
                     bool force_mono = false, bool push_if_missing = true) {
        if (app->get_activity_open()) {
            clear_toasts();
            return 0;
        }
        const std::string variant = kind == ToastKind::Loading ? "loading"
            : (kind == ToastKind::Error ? "error"
            : (kind == ToastKind::Warning ? "warning"
            : (kind == ToastKind::Info ? "info"
            : (kind == ToastKind::Default ? "default" : "success"))));
        const int duration_ms = kind == ToastKind::Loading
            ? 0
            : (!action_label.empty() ? 4500 : (kind == ToastKind::Error ? 3600 : 2400));
        const bool mono = force_mono || looks_like_mono_detail(detail);
        const std::string display_detail = mono ? middle_truncate_path(detail) : detail;

        if (id > 0) {
            for (size_t i = 0; i < active_toasts.size(); ++i) {
                auto& existing = active_toasts[i];
                if (existing.id == id && !existing.exiting) {
                    existing.title = title;
                    existing.detail = display_detail;
                    existing.detail_mono = mono;
                    existing.variant = variant;
                    existing.action_label = action_label;
                    existing.cancel_label = cancel_label;
                    existing.on_action = std::move(on_action);
                    existing.duration_ms = duration_ms;
                    existing.generation += 1;
                    toast_model->set_row_data(i, to_toast_data(existing));
                    sync_toast_summary();
                    app->window().request_redraw();
                    return existing.id;
                }
            }
        }
        if (!push_if_missing) return 0;
        return push_toast(title, detail, kind, action_label, std::move(on_action), cancel_label, force_mono);
    }

    void dismiss_toast(int id) {
        size_t idx = active_toasts.size();
        for (size_t i = 0; i < active_toasts.size(); ++i) {
            if (active_toasts[i].id == id) { idx = i; break; }
        }
        if (idx >= active_toasts.size() || active_toasts[idx].exiting) return;
        if (!app->get_motion_enabled()) {
            active_toasts.erase(active_toasts.begin() + static_cast<ptrdiff_t>(idx));
            toast_model->erase(idx);
            recompute_toast_depths();
            sync_toast_summary();
            schedule_toast_cleanup();
            return;
        }
        active_toasts[idx].exiting = true;
        active_toasts[idx].remove_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
        // Mutate the existing row in-place so Slint runs the 200ms upward retract animation.
        toast_model->set_row_data(idx, to_toast_data(active_toasts[idx]));
        recompute_toast_depths();
        sync_toast_summary();
        schedule_toast_cleanup();
    }

    void dismiss_front_toast() {
        for (size_t i = active_toasts.size(); i > 0; --i) {
            if (!active_toasts[i - 1].exiting) {
                dismiss_toast(active_toasts[i - 1].id);
                return;
            }
        }
    }

    void trigger_toast_action(int id) {
        const auto it = std::find_if(active_toasts.begin(), active_toasts.end(),
            [&](const ManagedToast& t) { return t.id == id; });
        if (it == active_toasts.end()) return;
        auto callback = std::move(it->on_action);
        dismiss_toast(id);
        if (callback) callback();
    }

    void clear_toasts() {
        toast_cleanup_timer.stop();
        if (active_toasts.empty() && toast_model->row_count() == 0 && !app->get_toast_visible()) return;
        active_toasts.clear();
        while (toast_model->row_count() > 0) {
            toast_model->erase(toast_model->row_count() - 1);
        }
        sync_toast_summary();
    }

private:
    struct ManagedToast {
        int id = 0;
        std::string title;
        std::string detail;
        bool detail_mono = false;
        std::string variant = "success";
        std::string action_label;
        std::string cancel_label;
        std::function<void()> on_action;
        int duration_ms = 2400;
        bool entered = false;
        bool exiting = false;
        int generation = 1;
        int stack_depth = 0;
        std::chrono::steady_clock::time_point remove_at{};
    };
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
    bool frameless_active = false;
    bool was_minimized = false;
    std::vector<DetectedIDE> editor_options;
    std::string selected_custom;
    struct InboxEntry {
        int id = 0;
        std::string dedupe_key;
        InboxItemData data{};
        std::function<void()> on_action;
        std::function<void()> on_secondary;
    };
    std::vector<ActivityEventData> activity_events;
    std::vector<InboxEntry> inbox_entries;
    int next_inbox_id = 1;
    int unread_activity_count = 0;
    bool initial_scan_done = false;
    std::set<std::wstring> known_project_paths;
    std::vector<ProjectLink> customize_draft_links;
    std::vector<std::wstring> onboarding_folder_paths;
    std::wstring onboarding_picker_dir;
    std::vector<ManagedToast> active_toasts;
    std::shared_ptr<slint::VectorModel<ToastData>> toast_model = std::make_shared<slint::VectorModel<ToastData>>();
    int next_toast_id = 1;
    slint::Timer toast_cleanup_timer;
    slint::Timer feedback_clear_timer;
    slint::Timer auto_update_timer;
    slint::Timer update_exit_timer;
    std::shared_ptr<AppUpdater::Hooks> updater_hooks;
    std::atomic_bool update_busy{false};
    std::atomic_bool update_cancel{false};
    std::thread update_worker;
    UpdateReleaseInfo available_update;
    std::string last_notified_update_version;
    int update_toast_id = 0;
    std::deque<std::chrono::steady_clock::time_point> fps_frames;
    std::chrono::steady_clock::time_point fps_last_frame{};
    std::chrono::steady_clock::time_point fps_last_publish{};
    double fps_window_max_ms = 0.0;
    bool high_res_timer_active = false;

    std::filesystem::path updates_root() const {
        return config.settings_file.empty()
            ? LauncherConfig::get_config_dir()
            : config.settings_file.parent_path();
    }

    void open_settings_and_update() {
        app->set_activity_open(false);
        start_update_download();
    }

    void start_update_check(bool user_initiated) {
        if (update_busy.exchange(true)) return;
        if (update_worker.joinable()) update_worker.join();

        app->set_update_state("checking");
        app->set_update_status_text("Checking GitHub Releases…");

        const std::string cur_ver = AppUpdater::current_version();
        auto hooks = updater_hooks;
        auto guard = alive;
        update_worker = std::thread([this, guard, cur_ver, hooks, user_initiated] {
            auto res = AppUpdater::check_latest_release(cur_ver, hooks.get());
            slint::invoke_from_event_loop([this, guard, res = std::move(res), user_initiated]() mutable {
                if (!guard->load()) return;
                update_busy.store(false);
                if (!res.ok) {
                    if (user_initiated) {
                        app->set_update_state("error");
                        app->set_update_status_text(res.error.c_str());
                        push_toast("Could not check for updates", res.error, ToastKind::Error);
                    } else {
                        app->set_update_state(available_update.version.empty() ? "idle" : "available");
                        app->set_update_status_text("");
                    }
                    return;
                }

                config.last_update_check = now_epoch_seconds();
                config.save();

                if (res.update_available) {
                    available_update = std::move(res.release);
                    app->set_update_state("available");
                    app->set_update_version(available_update.version.c_str());
                    app->set_update_size_label(available_update.installer_size > 0
                        ? format_bytes(available_update.installer_size).c_str() : "");
                    app->set_update_status_text(available_update.installer_url.empty()
                        ? "Available on GitHub Releases"
                        : "SHA-256 verified installer ready to download");

                    if (user_initiated || last_notified_update_version != available_update.version) {
                        last_notified_update_version = available_update.version;
                        const bool has_installer = !available_update.installer_url.empty();
                        push_inbox("app-update", "update",
                                   "Update available \xC2\xB7 v" + available_update.version,
                                   has_installer ? "SHA-256 verified installer ready" : "Available on GitHub Releases",
                                   false,
                                   has_installer ? "Install" : "Release notes",
                                   [this] { open_settings_and_update(); });
                        push_toast("Update available · v" + available_update.version,
                                   "Launchdeck v" + available_update.version + " is ready to install",
                                   ToastKind::Info, "Update", [this] { open_settings_and_update(); }, "Later");
                    }
                } else {
                    available_update = {};
                    remove_inbox_by_key("app-update");
                    app->set_update_state("up_to_date");
                    app->set_update_version("");
                    app->set_update_size_label("");
                    app->set_update_status_text("");
                }
            });
        });
    }

    void start_update_download() {
        if (available_update.version.empty()) return;
        if (available_update.installer_url.empty()) {
            const std::string target = available_update.release_url.empty()
                ? AppUpdater::releases_page_url() : available_update.release_url;
            if (!Win32Utils::open_http_url(Win32Utils::to_wstring(target), hwnd)) {
                toast("Could not open release notes in browser.", true);
            }
            return;
        }
        if (update_busy.exchange(true)) return;
        if (update_worker.joinable()) update_worker.join();

        update_cancel.store(false);
        app->set_update_state("downloading");
        app->set_update_progress(0);
        app->set_update_status_text("Fetching SHA-256 checksums…");

        const UpdateReleaseInfo release = available_update;
        update_toast_id = push_toast("Downloading Launchdeck v" + release.version + "…",
                                     "Verifying SHA-256 signature from GitHub Releases",
                                     ToastKind::Loading);
        const std::filesystem::path root_dir = updates_root();
        auto hooks = updater_hooks;
        auto guard = alive;
        update_worker = std::thread([this, guard, release, root_dir, hooks] {
            auto progress_cb = [this, guard, ver = release.version](std::uint64_t downloaded, std::uint64_t total, int percent) {
                std::string label;
                if (total > 0) {
                    label = format_bytes(downloaded) + " / " + format_bytes(total) + " (" + std::to_string(percent) + "%)";
                } else {
                    label = format_bytes(downloaded) + " downloaded";
                }
                slint::invoke_from_event_loop([this, guard, ver, percent, label = std::move(label)] {
                    if (!guard->load()) return;
                    if (text(app->get_update_state()) != "downloading") return;
                    app->set_update_progress(percent);
                    app->set_update_status_text(label.c_str());
                    if (update_toast_id > 0) {
                        update_toast(update_toast_id, "Downloading Launchdeck v" + ver + "…", label,
                                     ToastKind::Loading, "", {}, "", true, false);
                    }
                });
            };
            auto dl = AppUpdater::download_and_verify_installer(release, root_dir, progress_cb, update_cancel, hooks.get());
            slint::invoke_from_event_loop([this, guard, release, hooks, dl = std::move(dl)]() mutable {
                if (!guard->load()) return;
                update_busy.store(false);
                if (dl.cancelled) {
                    app->set_update_state("available");
                    app->set_update_progress(0);
                    app->set_update_status_text("Download cancelled");
                    if (update_toast_id > 0) dismiss_toast(update_toast_id);
                    update_toast_id = 0;
                    return;
                }
                if (!dl.ok) {
                    app->set_update_state("available");
                    app->set_update_progress(0);
                    app->set_update_status_text(dl.error.c_str());
                    update_toast(update_toast_id, "Update download failed", dl.error, ToastKind::Error);
                    update_toast_id = 0;
                    return;
                }

                app->set_update_state("installing");
                app->set_update_progress(100);
                app->set_update_status_text("SHA-256 verified · Starting installer…");

                const bool silent_relaunch = (hooks && hooks->is_installed_app)
                    ? hooks->is_installed_app()
                    : AppUpdater::is_installed_via_installer();
                std::string launch_err;
                if (!AppUpdater::launch_installer(dl.installer_path, silent_relaunch, launch_err, hooks.get())) {
                    app->set_update_state("available");
                    app->set_update_status_text(launch_err.c_str());
                    update_toast(update_toast_id, "Could not launch installer", launch_err, ToastKind::Error);
                    update_toast_id = 0;
                    return;
                }

                update_toast(update_toast_id, "Update verified · v" + release.version,
                             "SHA-256 matched. Ready to restart and install.", ToastKind::Success);
                update_toast_id = 0;
                remove_inbox_by_key("app-update");
                push_event("Installing Launchdeck v" + release.version, "Verified SHA-256");
                if (!hooks) {
                    update_exit_timer.start(slint::TimerMode::SingleShot, std::chrono::milliseconds(150), [this] {
                        exit_app();
                    });
                }
            });
        });
    }

    static int count_direct_subfolders(const std::filesystem::path& dir, int limit = 200) {
        std::error_code ec;
        int count = 0;
        for (std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
             it != end && count < limit; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            std::error_code type_ec;
            if (!it->is_directory(type_ec) || type_ec) continue;
            const auto name = it->path().filename().wstring();
            if (name.empty() || name[0] == L'.') continue;
            ++count;
        }
        return count;
    }

    void sync_onboarding_folders() {
        std::vector<OnboardingFolderItem> items;
        items.reserve(onboarding_folder_paths.size());
        for (const auto& folder : onboarding_folder_paths) {
            items.push_back({
                Win32Utils::to_utf8(folder).c_str(),
                count_direct_subfolders(std::filesystem::path(folder))
            });
        }
        app->set_onboarding_folders(std::make_shared<slint::VectorModel<OnboardingFolderItem>>(items));
    }

    void add_onboarding_folder(const std::wstring& raw_path) {
        std::error_code ec;
        const auto norm = Win32Utils::normalize_path(raw_path);
        if (norm.empty() || !std::filesystem::is_directory(norm, ec)) {
            toast("Choose an existing folder on disk.", true);
            return;
        }
        if (std::none_of(onboarding_folder_paths.begin(), onboarding_folder_paths.end(), [&](const auto& p) {
                return Win32Utils::same_path(p, norm);
            })) {
            onboarding_folder_paths.push_back(norm);
        }
        sync_onboarding_folders();
    }

    void load_onboarding_picker_dir(const std::wstring& dir_path) {
        onboarding_picker_dir = dir_path;
        std::vector<FolderBrowserEntry> entries;
        if (dir_path.empty()) {
            // Top-level "This PC" showing real Windows drives
            wchar_t drives[512] = {};
            const DWORD len = GetLogicalDriveStringsW(511, drives);
            for (const wchar_t* p = drives; len > 0 && *p; p += std::wcslen(p) + 1) {
                std::wstring root_drive(p);
                std::wstring label = root_drive;
                if (label.size() > 1 && label.back() == L'\\') label.pop_back();
                entries.push_back({
                    Win32Utils::to_utf8(label).c_str(),
                    Win32Utils::to_utf8(root_drive).c_str(),
                    "Drive"
                });
            }
            app->set_onboarding_picker_path("");
            app->set_onboarding_picker_can_up(false);
            app->set_onboarding_picker_selected(entries.empty() ? "" : entries.front().path);
            app->set_onboarding_picker_entries(std::make_shared<slint::VectorModel<FolderBrowserEntry>>(entries));
            return;
        }

        const std::filesystem::path dir(dir_path);
        std::error_code ec;
        struct DirRow { std::wstring name; std::wstring path; int children; };
        std::vector<DirRow> rows;
        for (std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
             it != end && rows.size() < 250; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            std::error_code type_ec;
            if (!it->is_directory(type_ec) || type_ec) continue;
            const auto name = it->path().filename().wstring();
            if (name.empty() || name[0] == L'.') continue;
            const DWORD attrs = GetFileAttributesW(it->path().c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) continue;
            rows.push_back({ name, it->path().wstring(), count_direct_subfolders(it->path(), 99) });
        }
        std::sort(rows.begin(), rows.end(), [](const DirRow& a, const DirRow& b) {
            return CompareStringOrdinal(a.name.c_str(), -1, b.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        });
        for (const auto& row : rows) {
            std::string sub;
            if (row.children > 0) sub = std::to_string(row.children) + (row.children == 1 ? " folder" : " folders");
            entries.push_back({
                Win32Utils::to_utf8(row.name).c_str(),
                Win32Utils::to_utf8(row.path).c_str(),
                sub.c_str()
            });
        }
        app->set_onboarding_picker_path(Win32Utils::to_utf8(dir_path).c_str());
        app->set_onboarding_picker_can_up(true);
        app->set_onboarding_picker_selected(entries.empty() ? "" : entries.front().path);
        app->set_onboarding_picker_entries(std::make_shared<slint::VectorModel<FolderBrowserEntry>>(entries));
    }

    void refresh_onboarding_editors(bool reset_selection = false) {
        const auto detected = IDELauncher::get_available_ides();
        auto find_available = [&](const std::string& name) {
            for (const auto& d : detected) if (d.name == name) return d.is_available;
            return false;
        };
        std::vector<OnboardingEditorOption> list = {
            { "vscode", "VS Code", "vscode", find_available("Visual Studio Code") },
            { "antigravity", "Antigravity IDE", "antigravity", find_available("Antigravity IDE") },
            { "zed", "Zed", "zed", find_available("Zed") },
            { "cursor", "Cursor", "cursor", find_available("Cursor") }
        };
        app->set_onboarding_editors(std::make_shared<slint::VectorModel<OnboardingEditorOption>>(list));
        if (reset_selection) {
            std::string picked = "system";
            for (const auto& item : list) {
                if (item.available) { picked = text(item.id); break; }
            }
            app->set_onboarding_editor_id(picked.c_str());
        }
    }

    void open_onboarding() {
        if (app->get_recording_shortcut()) {
            app->set_recording_shortcut(false);
            if (config.global_shortcut && !hotkey_registered) {
                hotkey_registered = Win32Utils::register_global_hotkey(hwnd, config.global_shortcut_keys);
            }
        }
        onboarding_folder_paths.clear();
        sync_onboarding_folders();
        refresh_onboarding_editors(true);
        app->set_onboarding_step(1);
        app->set_onboarding_max_step(1);
        app->set_onboarding_picker_open(false);
        app->set_onboarding_custom_editor("");
        app->set_onboarding_terminal_id(config.terminal_shell == "cmd" ? "cmd" : "powershell");
        app->set_onboarding_custom_terminal("");
        app->set_onboarding_open(true);
    }

    void sync_inbox_model() {
        std::vector<InboxItemData> rows;
        rows.reserve(inbox_entries.size());
        for (const auto& entry : inbox_entries) rows.push_back(entry.data);
        app->set_inbox_items(std::make_shared<slint::VectorModel<InboxItemData>>(std::move(rows)));
        if (unread_activity_count > static_cast<int>(inbox_entries.size())) {
            unread_activity_count = static_cast<int>(inbox_entries.size());
            app->set_unread_notification_count(unread_activity_count);
        }
    }

    void push_inbox(std::string dedupe_key, std::string kind, std::string title, std::string detail,
                    bool detail_mono = false, std::string action_label = "", std::function<void()> on_action = {},
                    std::string secondary_label = "", std::function<void()> on_secondary = {}) {
        SYSTEMTIME t = {};
        GetLocalTime(&t);
        char ts[16];
        std::snprintf(ts, sizeof(ts), "%02u:%02u", t.wHour, t.wMinute);

        bool updated_existing = false;
        if (!dedupe_key.empty()) {
            for (auto it = inbox_entries.begin(); it != inbox_entries.end(); ++it) {
                if (it->dedupe_key == dedupe_key) {
                    const int keep_id = it->id;
                    InboxEntry updated;
                    updated.id = keep_id;
                    updated.dedupe_key = std::move(dedupe_key);
                    updated.data = InboxItemData{
                        keep_id, kind.c_str(), title.c_str(), detail.c_str(), detail_mono,
                        ts, action_label.c_str(), secondary_label.c_str()
                    };
                    updated.on_action = std::move(on_action);
                    updated.on_secondary = std::move(on_secondary);
                    inbox_entries.erase(it);
                    inbox_entries.insert(inbox_entries.begin(), std::move(updated));
                    updated_existing = true;
                    break;
                }
            }
        }
        if (!updated_existing) {
            const int id = next_inbox_id++;
            InboxEntry entry;
            entry.id = id;
            entry.dedupe_key = std::move(dedupe_key);
            entry.data = InboxItemData{
                id, kind.c_str(), title.c_str(), detail.c_str(), detail_mono,
                ts, action_label.c_str(), secondary_label.c_str()
            };
            entry.on_action = std::move(on_action);
            entry.on_secondary = std::move(on_secondary);
            inbox_entries.insert(inbox_entries.begin(), std::move(entry));
            if (inbox_entries.size() > 20) inbox_entries.resize(20);
        }
        if (!app->get_activity_open()) {
            if (!updated_existing || unread_activity_count == 0) {
                ++unread_activity_count;
                app->set_unread_notification_count(unread_activity_count);
            }
        }
        sync_inbox_model();
    }

    void remove_inbox_by_key(const std::string& dedupe_key) {
        if (dedupe_key.empty()) return;
        const size_t before = inbox_entries.size();
        std::erase_if(inbox_entries, [&](const InboxEntry& e) { return e.dedupe_key == dedupe_key; });
        if (inbox_entries.size() != before) sync_inbox_model();
    }

    void dismiss_inbox_item(int id) {
        const size_t before = inbox_entries.size();
        std::erase_if(inbox_entries, [&](const InboxEntry& e) { return e.id == id; });
        if (inbox_entries.size() != before) sync_inbox_model();
    }

    void trigger_inbox_action(int id, bool secondary) {
        std::function<void()> cb;
        for (const auto& entry : inbox_entries) {
            if (entry.id == id) {
                cb = secondary ? entry.on_secondary : entry.on_action;
                break;
            }
        }
        app->set_activity_open(false);
        if (cb) cb();
    }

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
        // Seamless frameless top chrome while preserving WS_OVERLAPPEDWINDOW (Aero Snap, DWM shadow, Win11 rounded corners).
        constexpr DWORD kDwmwaWindowCornerPreference = 33;
        constexpr DWORD kDwmwcpRound = 2;
        DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &kDwmwcpRound, sizeof(kDwmwcpRound));
        frameless_active = true;
        RECT wr{};
        POINT client_origin{ 0, 0 };
        if (GetWindowRect(hwnd, &wr) && ClientToScreen(hwnd, &client_origin) && !IsZoomed(hwnd)) {
            const int top_nonclient = client_origin.y - wr.top;
            const int new_h = (top_nonclient > 0) ? ((wr.bottom - wr.top) - top_nonclient) : (wr.bottom - wr.top);
            SetWindowPos(hwnd, nullptr, 0, 0, wr.right - wr.left, new_h,
                SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        } else {
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
        app->set_window_maximized(IsZoomed(hwnd) != FALSE);
        app->set_window_focused(GetForegroundWindow() == hwnd || GetActiveWindow() == hwnd);
        taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
        if (config.minimize_to_tray) {
            tray_registered = Win32Utils::add_tray_icon(hwnd, 1, L"Launchdeck");
            if (!tray_registered) {
                config.minimize_to_tray = false;
                toast("System tray unavailable. Closing the launcher will exit it.", true);
            }
        }
        if (config.global_shortcut) {
            hotkey_registered = Win32Utils::register_global_hotkey(hwnd, config.global_shortcut_keys);
            if (!hotkey_registered) {
                config.global_shortcut = false;
                toast(config.global_shortcut_keys + " is unavailable. Choose the shortcut again in Settings to retry.", true);
            }
        }
        // Reflect the actual login entry; do not change login settings at launch.
        config.startup = Win32Utils::is_run_at_startup_enabled();
        refresh_editors();
        if (minimized && config.minimize_to_tray && tray_registered) hide_to_tray();

        // Schedule a quiet background update check (at most once every 12 hours) for real desktop sessions.
        constexpr std::int64_t kAutoCheckCooldownSeconds = 12 * 3600;
        if (config.auto_check_updates && (now_epoch_seconds() - config.last_update_check) >= kAutoCheckCooldownSeconds) {
            auto_update_timer.start(slint::TimerMode::SingleShot, std::chrono::milliseconds(4000), [this] {
                if (config.auto_check_updates) start_update_check(false);
            });
        }
    }

    void update_motion_preference() {
        BOOL enabled = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
        app->set_animations_enabled(config.animations_enabled);
        app->set_motion_enabled(config.animations_enabled && (enabled != FALSE));
    }

    static ToastData to_toast_data(const ManagedToast& t) {
        return ToastData{
            t.id,
            t.title.c_str(),
            t.detail.c_str(),
            t.detail_mono,
            t.variant.c_str(),
            t.action_label.c_str(),
            t.cancel_label.c_str(),
            t.duration_ms,
            t.entered,
            t.exiting,
            t.generation,
            t.stack_depth
        };
    }

    void recompute_toast_depths() {
        constexpr int kMaxVisibleToasts = 3;
        int depth = 0;
        const auto evict_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
        for (size_t i = active_toasts.size(); i > 0; --i) {
            const size_t idx = i - 1;
            auto& t = active_toasts[idx];
            if (t.exiting) continue;
            bool changed = false;
            if (t.stack_depth != depth) {
                t.stack_depth = depth;
                changed = true;
            }
            if (depth >= kMaxVisibleToasts) {
                t.exiting = true;
                t.remove_at = evict_at;
                changed = true;
            }
            if (changed && idx < toast_model->row_count()) {
                toast_model->set_row_data(idx, to_toast_data(t));
            }
            ++depth;
        }
    }

    void sync_toast_summary() {
        bool any_active = false;
        const ManagedToast* front = nullptr;
        for (size_t i = active_toasts.size(); i > 0; --i) {
            if (!active_toasts[i - 1].exiting) {
                any_active = true;
                front = &active_toasts[i - 1];
                break;
            }
        }
        app->set_toast_visible(any_active);
        if (front) {
            app->set_toast_message(front->title.c_str());
            app->set_toast_detail(front->detail.c_str());
            app->set_toast_type(front->variant.c_str());
        } else {
            app->set_toast_message("");
            app->set_toast_detail("");
            app->set_toast_type("");
        }
    }

    void schedule_toast_cleanup() {
        const auto now = std::chrono::steady_clock::now();
        bool has_exiting = false;
        auto earliest = now;
        for (const auto& t : active_toasts) {
            if (!t.exiting) continue;
            if (!has_exiting || t.remove_at < earliest) {
                earliest = t.remove_at;
                has_exiting = true;
            }
        }
        if (!has_exiting) {
            toast_cleanup_timer.stop();
            return;
        }
        const auto remaining = earliest > now
            ? std::chrono::duration_cast<std::chrono::milliseconds>(earliest - now)
            : std::chrono::milliseconds(1);
        toast_cleanup_timer.start(slint::TimerMode::SingleShot, remaining, [this] {
            const auto cutoff = std::chrono::steady_clock::now();
            for (size_t i = active_toasts.size(); i > 0; --i) {
                const size_t idx = i - 1;
                if (active_toasts[idx].exiting && active_toasts[idx].remove_at <= cutoff) {
                    active_toasts.erase(active_toasts.begin() + static_cast<ptrdiff_t>(idx));
                    toast_model->erase(idx);
                }
            }
            sync_toast_summary();
            schedule_toast_cleanup();
        });
    }

    void schedule_feedback_clear() {
        feedback_clear_timer.start(slint::TimerMode::SingleShot, std::chrono::milliseconds(1800), [this] {
            app->set_copied_project_path("");
            app->set_launched_project_path("");
        });
    }

    void toast(const std::string& message, bool error = false, const std::string& detail = "") {
        push_toast(message, detail, error ? ToastKind::Error : ToastKind::Success);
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
                if (active) {
                    remove_inbox_by_key("watcher-err");
                } else if (!app->get_onboarding_open() && !status.empty()
                           && status.find("Starting") == std::string::npos
                           && status.find("Waiting") == std::string::npos) {
                    push_inbox("watcher-err", "warning", "Directory monitor paused", status, false,
                               "Retry", [this] { restart_watcher(); request_scan(); });
                }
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
            const std::string ov = config.get_project_editor(item.wpath);
            data.editor_label = short_editor(ov.empty() ? config.default_ide : ov).c_str();
            if (workspace) workspace->fill(data, item);
            return data;
        };

        std::vector<ProjectData> working, visible;
        std::unordered_map<int, ProjectData> built_by_id;
        built_by_id.reserve(all.size());
        int dirty_git_total = 0;
        for (const auto& item : all) {
            auto d = to_project_data(item);
            if (d.pinned) working.push_back(d);
            if (d.git_changed) ++dirty_git_total;
            built_by_id.emplace(item.id, std::move(d));
        }
        visible.reserve(filtered.size());
        for (const auto& item : filtered) {
            const auto found = built_by_id.find(item.id);
            const auto d = found != built_by_id.end() ? found->second : to_project_data(item);
            if (active_stack == "Dirty" && !d.git_changed) continue;
            visible.push_back(d);
        }

        // Apply active sort mode ("recent" | "name" | "dirty")
        const std::string sort_mode = config.sort_mode;
        auto name_less = [](const ProjectData& a, const ProjectData& b) {
            const auto wa = Win32Utils::to_wstring(text(a.name));
            const auto wb = Win32Utils::to_wstring(text(b.name));
            return CompareStringOrdinal(wa.c_str(), -1, wb.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        };
        if (sort_mode == "recent") {
            auto recent_rank = [&](const ProjectData& d) -> size_t {
                const auto wp = Win32Utils::to_wstring(text(d.path));
                for (size_t i = 0; i < config.recent_projects.size(); ++i) {
                    if (Win32Utils::same_path(config.recent_projects[i], wp)) return i;
                }
                return config.recent_projects.size();
            };
            std::stable_sort(visible.begin(), visible.end(), [&](const ProjectData& a, const ProjectData& b) {
                const auto ra = recent_rank(a), rb = recent_rank(b);
                if (ra != rb) return ra < rb;
                if (a.pinned != b.pinned) return a.pinned > b.pinned;
                return name_less(a, b);
            });
        } else if (sort_mode == "dirty") {
            std::stable_sort(visible.begin(), visible.end(), [&](const ProjectData& a, const ProjectData& b) {
                if (a.git_changed != b.git_changed) return a.git_changed > b.git_changed;
                if (a.git_changed && a.git_changed_count != b.git_changed_count) return a.git_changed_count > b.git_changed_count;
                if (a.git_is_repo != b.git_is_repo) return a.git_is_repo > b.git_is_repo;
                return name_less(a, b);
            });
        }

        // Sidebar STACKS (supports every detected language, framework, engine & tool)
        static const char* SIDEBAR_STACK_ORDER[] = {
            "React", "Next.js", "Nuxt", "Remix", "TypeScript", "JavaScript", "Vue", "Svelte",
            "Angular", "Astro", "Tailwind CSS", "Vite", "Node.js", "Express", "NestJS", "Fastify",
            "Hono", "Bun", "Deno", "Electron", "Tauri", "Expo", "React Native", "Rust", "Go",
            "Python", "Django", "FastAPI", "Flask", "PyTorch", "C++", "Slint", "Qt", "C",
            "Flutter", "Dart", "Android", ".NET", "Java", "Spring Boot", "Kotlin", "Swift",
            "PHP", "Laravel", "Ruby", "Rails", "Unity", "Unreal Engine", "Godot",
            "Prisma", "Supabase", "Firebase", "Docker", "Terraform",
            "Zig", "Elixir", "Erlang", "Scala", "Haskell", "Lua", "Solidity", "GraphQL",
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

        // Dev Servers project picker: all projects filtered by server_project_query, running first -> pinned -> name A-Z
        const std::string srv_q = text(app->get_server_project_query());
        std::vector<ProjectData> server_list;
        server_list.reserve(all.size());
        for (const auto& item : all) {
            if (!srv_q.empty()
                && !Win32Utils::contains_ignore_case(item.name, srv_q)
                && !Win32Utils::contains_ignore_case(item.folder, srv_q)) {
                continue;
            }
            const auto found = built_by_id.find(item.id);
            server_list.push_back(found != built_by_id.end() ? found->second : to_project_data(item));
        }
        std::stable_sort(server_list.begin(), server_list.end(), [&](const ProjectData& a, const ProjectData& b) {
            if (a.running != b.running) return a.running > b.running;
            if (a.pinned != b.pinned) return a.pinned > b.pinned;
            return name_less(a, b);
        });

        app->set_working_projects(std::make_shared<slint::VectorModel<ProjectData>>(working));
        app->set_visible_projects(std::make_shared<slint::VectorModel<ProjectData>>(visible));
        app->set_server_projects(std::make_shared<slint::VectorModel<ProjectData>>(server_list));
        app->set_stack_counts(std::make_shared<slint::VectorModel<StackNavItem>>(stack_nav));
        app->set_watched_folders(std::make_shared<slint::VectorModel<WatchedFolderData>>(folders));
        app->set_watched_folder_count(static_cast<int>(folders.size()));
        app->set_dirty_count(dirty_git_total);
        app->set_all_count(static_cast<int>(projects.get_total_count()));
        app->set_pinned_count(static_cast<int>(projects.get_pinned_count()));
        if (workspace) workspace->refresh_running_processes();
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
        app->set_global_shortcut_keys(config.global_shortcut_keys.c_str());
        app->set_tray_enabled(config.minimize_to_tray);
        app->set_animations_enabled(config.animations_enabled);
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
    }

    void apply_global_shortcut(const std::string& new_spec) {
        Win32Utils::GlobalHotkey parsed;
        if (!Win32Utils::parse_global_hotkey(new_spec, parsed)) {
            app->set_shortcut_error("Include Ctrl or Alt with a key (e.g. Ctrl+Alt+L).");
            return;
        }
        const std::string previous_spec = config.global_shortcut_keys;
        if (parsed.canonical == previous_spec) {
            app->set_recording_shortcut(false);
            app->set_shortcut_error("");
            app->set_global_shortcut_keys(config.global_shortcut_keys.c_str());
            if (config.global_shortcut && !hotkey_registered) {
                hotkey_registered = Win32Utils::register_global_hotkey(hwnd, config.global_shortcut_keys);
            }
            return;
        }
        if (config.global_shortcut) {
            if (hotkey_registered) {
                Win32Utils::unregister_global_hotkey(hwnd);
                hotkey_registered = false;
            }
            if (!Win32Utils::register_global_hotkey(hwnd, parsed.canonical)) {
                hotkey_registered = Win32Utils::register_global_hotkey(hwnd, previous_spec);
                app->set_recording_shortcut(false);
                app->set_global_shortcut_keys(config.global_shortcut_keys.c_str());
                app->set_shortcut_error((parsed.canonical + " is already in use or unavailable.").c_str());
                return;
            }
            hotkey_registered = true;
        }
        auto candidate = config;
        candidate.global_shortcut_keys = parsed.canonical;
        if (!save_config(std::move(candidate))) {
            if (config.global_shortcut) {
                Win32Utils::unregister_global_hotkey(hwnd);
                hotkey_registered = Win32Utils::register_global_hotkey(hwnd, previous_spec);
            }
            app->set_recording_shortcut(false);
            app->set_global_shortcut_keys(config.global_shortcut_keys.c_str());
            return;
        }
        app->set_recording_shortcut(false);
        app->set_shortcut_error("");
        app->set_global_shortcut_keys(config.global_shortcut_keys.c_str());
        toast("Global shortcut updated: " + config.global_shortcut_keys);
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
        if (save_config(std::move(candidate))) { refresh_editors(); }
    }

    void open_in_explorer(const slint::SharedString& path) {
        const auto wpath = Win32Utils::to_wstring(text(path));
        if (workspace) workspace->interact(wpath);
        if (!Win32Utils::open_in_explorer(wpath, hwnd)) {
            push_toast("Could not open folder in File Explorer",
                       "The project directory may be missing or inaccessible.",
                       ToastKind::Error);
            return;
        }
        const auto pname = std::filesystem::path(wpath).filename().wstring();
        projects.record_launch(text(path));
        push_event("Opened in File Explorer", Win32Utils::to_utf8(pname));
        refresh_lists();
    }

    void open_project(const slint::SharedString& path) {
        const auto wpath = Win32Utils::to_wstring(text(path));
        if (workspace) workspace->interact(wpath);
        const std::string override_ide = config.get_project_editor(wpath);
        const std::string target_ide = override_ide.empty() ? config.default_ide : override_ide;
        std::wstring executable, arguments;
        for (const auto& editor : config.custom_editors) {
            if (editor.name == target_ide) { executable = editor.executable; arguments = editor.arguments; }
        }
        std::string error;
        if (!IDELauncher::launch(target_ide, wpath, executable, arguments, error)) {
            push_toast(short_editor(target_ide) + " could not open project", error, ToastKind::Error, "Choose editor", [this] {
                app->set_activity_open(false);
                app->set_workspace_open(false);
                app->set_active_section("settings");
            });
            return;
        }
        app->set_launched_project_path(path);
        schedule_feedback_clear();
        const auto pname = std::filesystem::path(wpath).filename().wstring();
        const bool recorded = projects.record_launch(text(path));
        push_event("Launched in " + short_editor(target_ide), Win32Utils::to_utf8(pname));
        refresh_lists();
        if (!recorded) push_toast("Editor opened, but recent history could not be saved.", "", ToastKind::Warning);
    }

    void add_extra_folder(const std::wstring& folder_path) {
        std::error_code ec;
        const auto norm = Win32Utils::normalize_path(folder_path);
        if (norm.empty() || !std::filesystem::is_directory(norm, ec)) {
            toast("Folder does not exist on disk.", true);
            return;
        }
        if (Win32Utils::same_path(norm, config.projects_root)) {
            push_toast("Folder already watched", "That folder is already your primary PROJECTS root.", ToastKind::Warning);
            return;
        }
        if (std::any_of(config.added_projects.begin(), config.added_projects.end(), [&](const auto& p) {
            return Win32Utils::same_path(p, norm);
        })) {
            push_toast("Folder already watched", Win32Utils::to_utf8(norm), ToastKind::Warning);
            return;
        }
        auto candidate = config;
        candidate.added_projects.push_back(norm);
        if (save_config(std::move(candidate))) {
            push_event("Added watched folder", Win32Utils::to_utf8(norm));
            request_scan();
        }
    }

    void wire_callbacks() {
        app->on_frame_rendered([this] {
            const auto now = std::chrono::steady_clock::now();
            if (fps_last_frame.time_since_epoch().count() != 0) {
                const double dt = std::chrono::duration<double, std::milli>(now - fps_last_frame).count();
                if (dt > 0.0 && dt < 2000.0) {
                    if (dt > fps_window_max_ms) fps_window_max_ms = dt;
                } else {
                    fps_frames.clear();
                    fps_window_max_ms = 0.0;
                }
            }
            fps_last_frame = now;
            fps_frames.push_back(now);
            const auto cutoff = now - std::chrono::milliseconds(500);
            while (!fps_frames.empty() && fps_frames.front() < cutoff) fps_frames.pop_front();
            if (fps_last_publish.time_since_epoch().count() == 0
                || now - fps_last_publish >= std::chrono::milliseconds(250)) {
                fps_last_publish = now;
                int fps = 0;
                double avg_ms = 0.0;
                if (fps_frames.size() >= 2) {
                    const double span_ms = std::chrono::duration<double, std::milli>(fps_frames.back() - fps_frames.front()).count();
                    if (span_ms > 1.0) {
                        const double frames = static_cast<double>(fps_frames.size() - 1);
                        fps = static_cast<int>(frames * 1000.0 / span_ms + 0.5);
                        avg_ms = span_ms / frames;
                    }
                }
                char label[64];
                std::snprintf(label, sizeof(label), "%d FPS \xC2\xB7 %.1fms (max %.0fms)", fps, avg_ms, fps_window_max_ms);
                app->set_fps_value(fps);
                app->set_fps_label(label);
                fps_window_max_ms = 0.0;
            }
        });
        app->on_dismiss_toast([this](int id) { dismiss_toast(id); });
        app->on_dismiss_front_toast([this] { dismiss_front_toast(); });
        app->on_toast_action_clicked([this](int id) { trigger_toast_action(id); });
        app->on_window_minimize_clicked([this] {
            if (hwnd) {
                SendMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            } else {
                app->window().set_minimized(true);
            }
        });
        app->on_window_maximize_clicked([this] {
            if (hwnd) {
                ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                app->set_window_maximized(IsZoomed(hwnd) != FALSE);
            } else {
                const bool next = !app->window().is_maximized();
                app->window().set_maximized(next);
                app->set_window_maximized(next);
            }
        });
        app->on_window_close_clicked([this] {
            if (hwnd) {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            } else {
                app->window().dispatch_close_requested_event();
            }
        });
        app->on_notification_center_opened([this] {
            unread_activity_count = 0;
            app->set_unread_notification_count(0);
            clear_toasts();
        });
        app->on_clear_activity_events([this] {
            inbox_entries.clear();
            unread_activity_count = 0;
            app->set_unread_notification_count(0);
            sync_inbox_model();
        });
        app->on_inbox_action_clicked([this](int id) { trigger_inbox_action(id, false); });
        app->on_inbox_secondary_clicked([this](int id) { trigger_inbox_action(id, true); });
        app->on_inbox_dismiss([this](int id) { dismiss_inbox_item(id); });
        app->on_search_changed([this](slint::SharedString query) { app->set_search_query(query); refresh_lists(); });
        app->on_server_project_query_changed([this](slint::SharedString query) { app->set_server_project_query(query); refresh_lists(); });
        app->on_section_changed([this](slint::SharedString sec) {
            app->set_workspace_open(false);
            app->set_shortcut_error("");
            const std::string s = text(sec);
            if (s == "all" || s == "working" || s == "servers") {
                refresh_lists();
            }
        });
        app->on_stack_filter_changed([this](slint::SharedString st) { app->set_stack_filter(st); refresh_lists(); });
        app->on_view_mode_changed([this](slint::SharedString mode) {
            auto candidate = config; candidate.view_mode = text(mode);
            if (!save_config(std::move(candidate))) app->set_view_mode(config.view_mode.c_str());
        });
        app->on_sort_mode_changed([this](slint::SharedString mode) {
            const auto raw = text(mode);
            const std::string normalized = (raw == "recent" || raw == "dirty") ? raw : "name";
            app->set_sort_mode(normalized.c_str());
            auto candidate = config; candidate.sort_mode = normalized;
            if (save_config(std::move(candidate))) refresh_lists();
            else app->set_sort_mode(config.sort_mode.c_str());
        });
        app->on_toggle_pin([this](slint::SharedString path) {
            const std::string p = text(path);
            const bool pinned_now = projects.toggle_pin(p);
            refresh_lists();
            if (!projects.last_error.empty()) {
                toast(projects.last_error, true);
            } else if (!pinned_now) {
                push_toast("Removed from Working now", p, ToastKind::Info, "Undo", [this, p] {
                    if (projects.toggle_pin(p)) {
                        refresh_lists();
                    }
                });
            }
        });
        app->on_copy_path([this](slint::SharedString path) {
            if (Win32Utils::copy_to_clipboard(Win32Utils::to_wstring(text(path)), hwnd)) {
                app->set_copied_project_path(path);
                schedule_feedback_clear();
                push_toast("Path copied to clipboard", text(path), ToastKind::Success);
            } else toast("Could not copy the path. The clipboard may be busy; try again.", true);
        });
        app->on_open_in_explorer([this](slint::SharedString path) { open_in_explorer(path); });
        app->on_open_project([this](slint::SharedString path) { open_project(path); });
        app->on_open_git_remote([this](slint::SharedString url) {
            const std::string normalized = GitStatusService::normalize_remote_url(text(url));
            if (normalized.empty() || !Win32Utils::open_http_url(Win32Utils::to_wstring(normalized), hwnd)) {
                push_toast("Could not open Git remote in browser.", normalized, ToastKind::Error);
                return;
            }
            push_event("Opened " + GitStatusService::remote_host_label(normalized), normalized);
        });
        app->on_refresh_clicked([this] { if (workspace) workspace->refresh_git_all(); restart_watcher(); request_scan(); });
        app->on_change_projects_directory([this] {
            std::wstring picked;
            if (!Win32Utils::pick_folder(hwnd, picked)) return;
            auto candidate = config; candidate.projects_root = Win32Utils::normalize_path(picked);
            if (save_config(std::move(candidate))) {
                initial_scan_done = false;
                known_project_paths.clear();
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
            const std::string folder_utf8 = text(p);
            const std::wstring folder_w = Win32Utils::to_wstring(folder_utf8);
            if (config.remove_added_project(folder_w)) {
                push_event("Removed watched folder", folder_utf8);
                request_scan();
                push_toast("Removed watched folder", folder_utf8, ToastKind::Info, "Undo", [this, folder_w] {
                    add_extra_folder(folder_w);
                });
            }
        });
        app->on_editor_selection_changed([this](int index) {
            if (index < 0) { save_editor(); return; }
            if (static_cast<size_t>(index) >= editor_options.size()) return;
            if (!editor_options[index].is_available) {
                refresh_editors();
                push_toast(short_editor(editor_options[index].name) + " is not installed",
                           "Install it or choose another editor.", ToastKind::Warning);
                return;
            }
            auto candidate = config; candidate.default_ide = editor_options[index].name;
            if (save_config(std::move(candidate))) {
                refresh_editors();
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
        app->on_detect_editors([this] { refresh_editors(); });
        app->on_remove_editor([this] {
            if (selected_custom.empty()) return;
            auto candidate = config;
            std::erase_if(candidate.custom_editors, [&](const auto& item) { return item.name == selected_custom; });
            candidate.default_ide = "System default";
            candidate.custom_ide_path.clear(); candidate.custom_ide_args.clear();
            if (save_config(std::move(candidate))) { refresh_editors(); }
        });
        app->on_minimize_to_tray_requested([this] {
            if (tray_registered) hide_to_tray();
            else app->set_tray_overlay_open(true);
        });
        app->on_startup_toggled([this](bool enabled) {
            const auto previous = config.startup;
            if (!Win32Utils::set_run_at_startup(enabled)) { toast("Windows could not update launch at startup.", true); return; }
            auto candidate = config; candidate.startup = enabled;
            if (!save_config(std::move(candidate))) Win32Utils::set_run_at_startup(previous);
            app->set_startup_enabled(config.startup);
        });
        app->on_global_shortcut_toggled([this](bool enabled) {
            app->set_recording_shortcut(false);
            app->set_shortcut_error("");
            if (enabled && !hotkey_registered && !Win32Utils::register_global_hotkey(hwnd, config.global_shortcut_keys)) {
                app->set_shortcut_error((config.global_shortcut_keys + " is already in use or unavailable.").c_str());
                return;
            }
            if (!enabled) Win32Utils::unregister_global_hotkey(hwnd);
            const auto previous = hotkey_registered;
            hotkey_registered = enabled;
            auto candidate = config; candidate.global_shortcut = enabled;
            if (!save_config(std::move(candidate))) {
                if (previous) hotkey_registered = Win32Utils::register_global_hotkey(hwnd, config.global_shortcut_keys);
                else { Win32Utils::unregister_global_hotkey(hwnd); hotkey_registered = false; }
            }
            app->set_global_shortcut_enabled(config.global_shortcut);
        });
        app->on_global_shortcut_recording_changed([this](bool recording) {
            if (recording) {
                app->set_shortcut_error("");
                if (hotkey_registered) {
                    Win32Utils::unregister_global_hotkey(hwnd);
                    hotkey_registered = false;
                }
            } else if (config.global_shortcut && !hotkey_registered) {
                hotkey_registered = Win32Utils::register_global_hotkey(hwnd, config.global_shortcut_keys);
            }
        });
        app->on_global_shortcut_recorded([this](bool ctrl, bool alt, bool shift, slint::SharedString key) {
            Win32Utils::GlobalHotkey hk;
            bool is_modifier_only = false;
            if (!Win32Utils::build_global_hotkey_from_event(ctrl, alt, shift, text(key), hk, is_modifier_only)) {
                if (is_modifier_only) return;
                app->set_shortcut_error("Include Ctrl or Alt with a key (e.g. Ctrl+Alt+L).");
                return;
            }
            apply_global_shortcut(hk.canonical);
        });
        app->on_global_shortcut_reset([this] {
            apply_global_shortcut("Ctrl+Shift+P");
        });
        app->on_tray_toggled([this](bool enabled) {
            if (enabled && !tray_registered && !Win32Utils::add_tray_icon(hwnd, 1, L"Launchdeck")) {
                toast("Windows could not add the system tray icon.", true); return;
            }
            if (!enabled) Win32Utils::remove_tray_icon(hwnd);
            const auto previous = tray_registered;
            tray_registered = enabled;
            auto candidate = config; candidate.minimize_to_tray = enabled;
            if (!save_config(std::move(candidate))) {
                if (previous) tray_registered = Win32Utils::add_tray_icon(hwnd, 1, L"Launchdeck");
                else { Win32Utils::remove_tray_icon(hwnd); tray_registered = false; }
            }
            app->set_tray_enabled(config.minimize_to_tray);
        });
        app->on_colored_sidebar_icons_toggled([this](bool enabled) {
            auto candidate = config;
            candidate.colored_sidebar_icons = enabled;
            save_config(std::move(candidate));
            app->set_colored_sidebar_icons(config.colored_sidebar_icons);
        });
        app->on_colored_project_icons_toggled([this](bool enabled) {
            auto candidate = config;
            candidate.colored_project_icons = enabled;
            save_config(std::move(candidate));
            app->set_colored_project_icons(config.colored_project_icons);
        });
        app->on_animations_toggled([this](bool enabled) {
            auto candidate = config; candidate.animations_enabled = enabled;
            if (!save_config(std::move(candidate))) {
                app->set_animations_enabled(config.animations_enabled);
                return;
            }
            app->set_animations_enabled(config.animations_enabled);
            update_motion_preference();
        });
        app->on_auto_check_updates_toggled([this](bool enabled) {
            auto candidate = config; candidate.auto_check_updates = enabled;
            if (!save_config(std::move(candidate))) {
                app->set_auto_check_updates(config.auto_check_updates);
                return;
            }
            app->set_auto_check_updates(config.auto_check_updates);
            if (!config.auto_check_updates) auto_update_timer.stop();
        });
        app->on_check_for_updates([this] { start_update_check(true); });
        app->on_download_and_install_update([this] { start_update_download(); });
        app->on_cancel_update_download([this] { update_cancel.store(true); });
        app->on_open_update_release_notes([this] {
            const std::string target = available_update.release_url.empty()
                ? AppUpdater::releases_page_url() : available_update.release_url;
            if (!Win32Utils::open_http_url(Win32Utils::to_wstring(target), hwnd)) {
                toast("Could not open release notes in browser.", true);
            }
        });
        auto sync_customize_links_ui = [this] {
            std::vector<ProjectLinkItem> rows;
            rows.reserve(customize_draft_links.size());
            for (const auto& l : customize_draft_links) {
                rows.push_back(ProjectLinkItem{ l.label.c_str(), l.url.c_str() });
            }
            app->set_customize_links(std::make_shared<slint::VectorModel<ProjectLinkItem>>(std::move(rows)));
        };
        auto try_append_draft_link = [this, sync_customize_links_ui](std::string raw_label, std::string raw_url) -> bool {
            auto trim = [](std::string s) {
                const auto f = s.find_first_not_of(" \t\r\n");
                if (f == std::string::npos) return std::string{};
                return s.substr(f, s.find_last_not_of(" \t\r\n") - f + 1);
            };
            std::string url = trim(std::move(raw_url));
            std::string label = trim(std::move(raw_label));
            if (url.empty()) {
                app->set_customize_link_error("Enter a URL (e.g. https://staging.example.com).");
                return false;
            }
            if (url.find("://") == std::string::npos) {
                const auto colon = url.find(':');
                const bool looks_like_bad_scheme = colon != std::string::npos && url.rfind("localhost:", 0) != 0;
                if (looks_like_bad_scheme) {
                    app->set_customize_link_error("Enter a valid http:// or https:// URL.");
                    return false;
                }
                url = (url.rfind("localhost", 0) == 0 ? "http://" : "https://") + url;
            }
            const auto validated = LocalUrlDetector::validate(url);
            if (!validated) {
                app->set_customize_link_error("Enter a valid http:// or https:// URL.");
                return false;
            }
            if (customize_draft_links.size() >= 8) {
                app->set_customize_link_error("Up to 8 links per project.");
                return false;
            }
            if (label.empty()) {
                // Derive readable label from hostname
                std::string host = validated->url;
                const auto scheme_end = host.find("://");
                if (scheme_end != std::string::npos) host = host.substr(scheme_end + 3);
                const auto slash = host.find('/');
                if (slash != std::string::npos) host = host.substr(0, slash);
                if (host.rfind("www.", 0) == 0) host = host.substr(4);
                std::string low = host;
                std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (low.find("figma.com") != std::string::npos) label = "Figma";
                else if (low.find("vercel.com") != std::string::npos) label = "Vercel";
                else if (low.find("linear.app") != std::string::npos) label = "Linear";
                else if (low.find("notion.so") != std::string::npos) label = "Notion";
                else if (low.find("github.com") != std::string::npos) label = "GitHub";
                else if (low.find("supabase.com") != std::string::npos) label = "Supabase";
                else label = host.empty() ? "Link" : host;
            }
            if (label.size() > 64) label.resize(64);
            for (const auto& existing : customize_draft_links) {
                if (existing.url == validated->url) {
                    app->set_customize_link_error("That link is already added.");
                    return false;
                }
            }
            customize_draft_links.push_back({ std::move(label), validated->url });
            app->set_customize_draft_link_label("");
            app->set_customize_draft_link_url("");
            app->set_customize_link_error("");
            sync_customize_links_ui();
            return true;
        };

        app->on_open_customize_modal([this, sync_customize_links_ui](slint::SharedString path) {
            const auto wpath = Win32Utils::normalize_path(Win32Utils::to_wstring(text(path)));
            const auto& all = projects.get_all_projects();
            const auto it = std::find_if(all.begin(), all.end(), [&](const auto& p) { return Win32Utils::same_path(p.wpath, wpath); });
            if (it == all.end()) return;
            app->set_customize_project_path(it->path.c_str());
            app->set_customize_project_folder(it->folder.c_str());
            app->set_customize_project_initial(it->initial.c_str());
            app->set_customize_nickname_val(projects.get_nickname(it->path).c_str());
            app->set_customize_editor(config.get_project_editor(wpath).c_str());

            std::vector<ProjectEditorChoice> choices;
            choices.push_back({ "", ("Default (" + short_editor(config.default_ide) + ")").c_str(), true });
            for (const auto& ed : editor_options) {
                choices.push_back({ ed.name.c_str(), short_editor(ed.name).c_str(), ed.is_available });
            }
            app->set_customize_editor_choices(std::make_shared<slint::VectorModel<ProjectEditorChoice>>(std::move(choices)));

            customize_draft_links = config.get_project_links(wpath);
            sync_customize_links_ui();
            app->set_customize_draft_link_label("");
            app->set_customize_draft_link_url("");
            app->set_customize_link_error("");

            app->set_customize_modal_open(true);
            if (workspace) workspace->refresh_customize_image(wpath);
        });
        app->on_customize_add_link([try_append_draft_link](slint::SharedString lbl, slint::SharedString u) {
            try_append_draft_link(text(lbl), text(u));
        });
        app->on_customize_remove_link([this, sync_customize_links_ui](int idx) {
            if (idx < 0 || static_cast<size_t>(idx) >= customize_draft_links.size()) return;
            customize_draft_links.erase(customize_draft_links.begin() + idx);
            app->set_customize_link_error("");
            sync_customize_links_ui();
        });
        app->on_save_customization([this, try_append_draft_link](slint::SharedString path, slint::SharedString name, slint::SharedString ed) {
            const auto pending_url = text(app->get_customize_draft_link_url());
            if (!pending_url.empty()) {
                if (!try_append_draft_link(text(app->get_customize_draft_link_label()), pending_url)) {
                    return; // Keep modal open so inline link_error is visible
                }
            }
            const auto wpath = Win32Utils::normalize_path(Win32Utils::to_wstring(text(path)));
            if (!projects.set_nickname(text(path), text(name))) { toast("The nickname could not be saved.", true); return; }
            if (!config.set_project_editor(wpath, text(ed))) { toast("The editor preference could not be saved.", true); return; }
            if (!config.set_project_links(wpath, customize_draft_links)) { toast("Project links could not be saved.", true); return; }
            app->set_customize_modal_open(false);
            refresh_lists();
        });
        app->on_reset_customization([this](slint::SharedString path) {
            const auto wpath = Win32Utils::normalize_path(Win32Utils::to_wstring(text(path)));
            projects.set_nickname(text(path), "");
            config.set_project_editor(wpath, "");
            config.set_project_links(wpath, {});
            config.set_project_preset(wpath, {}, true);
            customize_draft_links.clear();
            if (workspace) workspace->reset_icon_for(wpath);
            refresh_lists();
        });
        app->on_open_onboarding([this] { open_onboarding(); });
        app->on_onboarding_open_picker([this] {
            std::wstring start_dir;
            std::error_code ec;
            PWSTR docs = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &docs)) && docs) {
                start_dir = docs;
                CoTaskMemFree(docs);
            }
            if (start_dir.empty() || !std::filesystem::is_directory(start_dir, ec)) {
                if (const auto profile = _wgetenv(L"USERPROFILE")) {
                    const auto fallback_docs = (std::filesystem::path(profile) / L"Documents").wstring();
                    start_dir = std::filesystem::is_directory(fallback_docs, ec) ? fallback_docs : std::wstring(profile);
                }
            }
            if (start_dir.empty() || !std::filesystem::is_directory(start_dir, ec)) start_dir = L"";
            load_onboarding_picker_dir(start_dir);
            app->set_onboarding_picker_open(true);
        });
        app->on_onboarding_picker_navigate([this](slint::SharedString p) {
            load_onboarding_picker_dir(Win32Utils::to_wstring(text(p)));
        });
        app->on_onboarding_picker_go_up([this] {
            if (onboarding_picker_dir.empty()) return;
            const std::filesystem::path cur(onboarding_picker_dir);
            const auto parent = cur.parent_path();
            if (parent.empty() || parent == cur) load_onboarding_picker_dir(L"");
            else load_onboarding_picker_dir(parent.wstring());
        });
        app->on_onboarding_picker_confirm([this](slint::SharedString p) {
            add_onboarding_folder(Win32Utils::to_wstring(text(p)));
            app->set_onboarding_picker_open(false);
        });
        app->on_onboarding_browse_folder([this] {
            std::wstring picked;
            if (!Win32Utils::pick_folder(hwnd, picked)) return;
            add_onboarding_folder(picked);
            app->set_onboarding_picker_open(false);
        });
        app->on_onboarding_remove_folder([this](int idx) {
            if (idx < 0 || static_cast<size_t>(idx) >= onboarding_folder_paths.size()) return;
            onboarding_folder_paths.erase(onboarding_folder_paths.begin() + idx);
            sync_onboarding_folders();
        });
        app->on_onboarding_detect_editors([this] {
            refresh_onboarding_editors(false);
            refresh_editors();
        });
        app->on_onboarding_editor_unavailable([this](slint::SharedString lbl) {
            push_toast(text(lbl) + " is not installed", "Install it or choose another editor.", ToastKind::Warning);
        });
        app->on_onboarding_browse_custom_editor([this] {
            std::wstring picked;
            if (Win32Utils::pick_executable(hwnd, picked)) {
                app->set_onboarding_custom_editor(Win32Utils::to_utf8(picked).c_str());
            }
        });
        app->on_onboarding_browse_custom_terminal([this] {
            std::wstring picked;
            if (Win32Utils::pick_executable(hwnd, picked)) {
                app->set_onboarding_custom_terminal(Win32Utils::to_utf8(picked).c_str());
            }
        });
        app->on_onboarding_skip([this] {
            auto candidate = config;
            candidate.onboarding_completed = true;
            save_config(std::move(candidate));
            app->set_onboarding_picker_open(false);
            app->set_onboarding_open(false);
            if (!watcher) {
                restart_watcher();
                std::error_code ec;
                if ((!config.projects_root.empty() && std::filesystem::exists(config.projects_root, ec))
                    || !config.added_projects.empty()) {
                    request_scan();
                }
            }
        });
        app->on_onboarding_finish([this] {
            if (onboarding_folder_paths.empty()) {
                toast("Choose at least one project folder.", true);
                app->set_onboarding_step(1);
                return;
            }
            auto candidate = config;
            candidate.projects_root = onboarding_folder_paths.front();
            candidate.added_projects.assign(onboarding_folder_paths.begin() + 1, onboarding_folder_paths.end());

            const std::string ed_id = text(app->get_onboarding_editor_id());
            std::string editor_label = "System Default";
            if (ed_id == "vscode") { candidate.default_ide = "Visual Studio Code"; editor_label = "VS Code"; }
            else if (ed_id == "antigravity") { candidate.default_ide = "Antigravity IDE"; editor_label = "Antigravity IDE"; }
            else if (ed_id == "zed") { candidate.default_ide = "Zed"; editor_label = "Zed"; }
            else if (ed_id == "cursor") { candidate.default_ide = "Cursor"; editor_label = "Cursor"; }
            else if (ed_id == "system") { candidate.default_ide = "System default"; editor_label = "System Default"; }
            else if (ed_id == "custom") {
                const auto exe = Win32Utils::to_wstring(text(app->get_onboarding_custom_editor()));
                std::error_code ec;
                if (exe.empty() || !std::filesystem::is_regular_file(exe, ec)
                    || _wcsicmp(std::filesystem::path(exe).extension().c_str(), L".exe") != 0) {
                    toast("Choose an existing .exe for the custom editor.", true);
                    app->set_onboarding_step(2);
                    return;
                }
                std::string name = Win32Utils::to_utf8(std::filesystem::path(exe).stem().wstring());
                if (name.empty()) name = "Custom Editor";
                std::erase_if(candidate.custom_editors, [&](const auto& existing) { return existing.name == name; });
                candidate.custom_editors.push_back({ name, exe, L"" });
                candidate.default_ide = name;
                editor_label = name;
            }

            const std::string term_id = text(app->get_onboarding_terminal_id());
            std::string term_label = "PowerShell";
            if (term_id == "cmd") {
                candidate.terminal_shell = "cmd";
                candidate.terminal_executable.clear();
                candidate.terminal_arguments.clear();
                term_label = "Command Prompt";
            } else if (term_id == "custom") {
                const auto exe = Win32Utils::to_wstring(text(app->get_onboarding_custom_terminal()));
                std::error_code ec;
                if (exe.empty() || !std::filesystem::is_regular_file(exe, ec)
                    || _wcsicmp(std::filesystem::path(exe).extension().c_str(), L".exe") != 0) {
                    toast("Choose an existing .exe for the custom terminal.", true);
                    app->set_onboarding_step(3);
                    return;
                }
                candidate.terminal_executable = exe;
                term_label = Win32Utils::to_utf8(std::filesystem::path(exe).stem().wstring());
                if (term_label.empty()) term_label = "Custom Terminal";
            } else {
                candidate.terminal_shell = "powershell";
                candidate.terminal_executable.clear();
                candidate.terminal_arguments.clear();
                term_label = "PowerShell";
            }

            candidate.onboarding_completed = true;
            if (!save_config(std::move(candidate))) return;

            app->set_terminal_shell(config.terminal_shell.c_str());
            app->set_terminal_executable(Win32Utils::to_utf8(config.terminal_executable).c_str());
            app->set_terminal_arguments(Win32Utils::to_utf8(config.terminal_arguments).c_str());
            app->set_custom_terminal_saved(!config.terminal_executable.empty());
            app->set_onboarding_picker_open(false);
            app->set_onboarding_open(false);
            initial_scan_done = false;
            known_project_paths.clear();
            projects.replace_projects({});
            refresh_editors();
            refresh_lists();
            update_directory();
            restart_watcher();
            request_scan();
        });
    }

    void exit_app() { app->hide(); slint::quit_event_loop(); }
    static LRESULT CALLBACK SubclassProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR data) {
        auto* self = reinterpret_cast<AppController*>(data);
        if (self->frameless_active && message == WM_NCCALCSIZE && wparam == TRUE) {
            auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam);
            const LONG orig_top = params->rgrc[0].top;
            const LRESULT def = DefSubclassProc(window, message, wparam, lparam);
            if (def != 0) return def;
            if (IsZoomed(window)) {
                HMONITOR mon = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(mon, &mi)) {
                    params->rgrc[0].top = mi.rcWork.top;
                }
            } else {
                params->rgrc[0].top = orig_top;
            }
            return 0;
        }
        if (self->frameless_active && message == WM_NCACTIVATE && !IsIconic(window)) {
            return DefSubclassProc(window, message, wparam, static_cast<LPARAM>(-1));
        }
        if (message == WM_ACTIVATE) {
            const bool focused = LOWORD(wparam) != WA_INACTIVE;
            slint::invoke_from_event_loop([self, guard = self->alive, focused] {
                if (guard->load() && self->hwnd && IsWindowVisible(self->hwnd)
                    && self->app->get_window_focused() != focused) {
                    self->app->set_window_focused(focused);
                }
            });
        }
        if (message == WM_SIZE && wparam == SIZE_MINIMIZED) {
            self->was_minimized = true;
        } else if (message == WM_SIZE && (wparam == SIZE_RESTORED || wparam == SIZE_MAXIMIZED)) {
            const bool restoring = std::exchange(self->was_minimized, false);
            const bool zoomed = IsZoomed(window) != FALSE;
            slint::invoke_from_event_loop([self, guard = self->alive, zoomed, restoring] {
                if (!guard->load() || !self->hwnd || !IsWindowVisible(self->hwnd) || IsIconic(self->hwnd)) return;
                if (self->app->get_window_maximized() != zoomed) {
                    self->app->set_window_maximized(zoomed);
                }
                if (restoring) {
                    // Windows can discard the client surface while minimized. Slint's
                    // software renderer otherwise only presents changed items.
                    self->app->invoke_invalidate_surface();
                    self->app->window().request_redraw();
                }
            });
        }
        if (self->frameless_active && message == WM_NCHITTEST) {
            const LRESULT def = DefSubclassProc(window, message, wparam, lparam);
            if (def != HTCLIENT) return def;
            POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            ScreenToClient(window, &pt);
            RECT rc{};
            GetClientRect(window, &rc);
            const float scale = std::max(0.5f, self->app->window().scale_factor());
            const float lx = static_cast<float>(pt.x) / scale;
            const float ly = static_cast<float>(pt.y) / scale;
            const float lw = static_cast<float>(rc.right - rc.left) / scale;
            const bool zoomed = IsZoomed(window) != FALSE;

            if (!zoomed && ly >= 0.0f && ly < 5.0f) {
                if (lx < 12.0f) return HTTOPLEFT;
                if (lx >= lw - 12.0f) return HTTOPRIGHT;
                return HTTOP;
            }

            const bool overlay_open = self->app->get_onboarding_open()
                || self->app->get_customize_modal_open()
                || self->app->get_tray_overlay_open()
                || self->app->get_activity_open()
                || self->app->get_workspace_open();
            if (!overlay_open) {
                // Seamless 36px right-pane titlebar (window controls occupy right 130px)
                if (lx >= 268.0f && ly >= 0.0f && ly < 36.0f) {
                    if (lx >= lw - 130.0f) return HTCLIENT;
                    if (self->app->get_toast_visible()) {
                        const float half_toast = std::min(372.0f, std::max(240.0f, lw - 32.0f)) * 0.5f + 12.0f;
                        if (lx >= lw * 0.5f - half_toast && lx <= lw * 0.5f + half_toast && ly >= 6.0f) {
                            return HTCLIENT;
                        }
                    }
                    return HTCAPTION;
                }
                // Left sidebar brand header row (bell button on right marked no-drag)
                if (lx >= 0.0f && lx < 268.0f && ly >= 0.0f && ly < 56.0f) {
                    if (lx >= 210.0f && lx <= 258.0f && ly >= 10.0f && ly <= 56.0f) return HTCLIENT;
                    return HTCAPTION;
                }
            }
            return HTCLIENT;
        }
        if (message == Win32Utils::WM_SHOW_LAUNCHER) { self->show_and_focus(); return 0; }
        if (message == WM_SETTINGCHANGE) self->update_motion_preference();
        if (self->taskbar_created && message == self->taskbar_created && self->config.minimize_to_tray) {
            self->tray_registered = Win32Utils::add_tray_icon(window, 1, L"Launchdeck");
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
        if (message == WM_ENDSESSION && wparam) { self->exit_app(); return 0; }
        return DefSubclassProc(window, message, wparam, lparam);
    }
};

#ifndef PROJECT_LAUNCHER_NO_ENTRYPOINT
int main() {
    // Use the lightweight CPU software renderer (~20 MB RAM instead of ~220 MB for D3D12/OpenGL).
    // Callers can still override via SLINT_BACKEND (e.g. SLINT_BACKEND=winit-skia).
    if (!std::getenv("SLINT_BACKEND")) _putenv_s("SLINT_BACKEND", "winit-software");
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool minimized = false;
    bool force_onboarding = false;
    DWORD signal_group = 0;
    std::filesystem::path config_file;
    for (int i = 1; argv && i < argc; ++i) {
        if (std::wstring(argv[i]) == L"--minimized") minimized = true;
        if (std::wstring(argv[i]) == L"--onboarding") force_onboarding = true;
        if (std::wstring(argv[i]) == L"--signal-group" && i + 1 < argc) signal_group = std::wcstoul(argv[++i], nullptr, 10);
        if (std::wstring(argv[i]) == L"--config" && i + 1 < argc) config_file = argv[++i];
    }
    if (argv) LocalFree(argv);
    if (signal_group) return ProcessRunner::signal_group(signal_group);
    HANDLE instance = Win32Utils::acquire_single_instance_mutex(L"Local\\ProjectLauncher_SingleInstance_Mutex_v1");
    if (!instance) { Win32Utils::focus_existing_instance(L"Launchdeck"); return 0; }
    try {
        auto config = LauncherConfig::load(config_file);
        if (force_onboarding) config.onboarding_completed = false;
        auto app = AppWindow::create();
        AppController controller(app, config);
        controller.initialize(minimized);
        slint::run_event_loop(slint::EventLoopMode::RunUntilQuit);
    } catch (const std::exception& error) {
        MessageBoxW(nullptr, Win32Utils::to_wstring(error.what()).c_str(), L"Launchdeck could not start", MB_OK | MB_ICONERROR);
        CloseHandle(instance);
        return 1;
    }
    ReleaseMutex(instance);
    CloseHandle(instance);
}
#endif
