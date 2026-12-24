#include "workspace_controller.hpp"
#include "action_detector.hpp"
#include "win32_utils.hpp"
#include <algorithm>

namespace {
std::string str(const slint::SharedString& value) { return std::string(value.data(), value.size()); }
template<class Map> auto association(Map& map, const std::wstring& path) {
    const auto exact = map.find(path);
    if (exact != map.end()) return exact;
    return std::find_if(map.begin(), map.end(), [&](const auto& entry) { return Win32Utils::same_path(entry.first, path); });
}
slint::Color parse_hex_color(const std::string& hex) {
    unsigned r = 26, g = 36, b = 35;
    if (hex.size() == 7 && hex[0] == '#') std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b);
    return slint::Color::from_rgb_uint8(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
}
}
WorkspaceController::WorkspaceController(slint::ComponentHandle<AppWindow> window, LauncherConfig& profile,
    ProjectManager& manager, Hooks callbacks, std::wstring helper)
    : app(window), config(profile), projects(manager), hooks(std::move(callbacks)) {
    processes = std::make_unique<ProcessManager>([this, guard = alive](const auto&) { if (guard->load()) schedule_update(false); }, helper);
    terminals = std::make_unique<TerminalLauncher>();
    git = std::make_unique<GitStatusService>([this, guard = alive](const auto& path, const auto& status) {
        if (!guard->load()) return;
        { std::lock_guard lock(pending_git_mutex); pending_git[path] = status; }
        schedule_update();
    });
    const auto profile_directory = config.settings_file.empty() ? LauncherConfig::get_config_dir() : config.settings_file.parent_path();
    icons = std::make_unique<ProjectIconManager>(profile_directory,
        [this, guard = alive](const auto&) { if (guard->load()) schedule_update(); });
    app->set_terminal_shell(config.terminal_shell.c_str());
    app->set_terminal_executable(Win32Utils::to_utf8(config.terminal_executable).c_str());
    app->set_terminal_arguments(Win32Utils::to_utf8(config.terminal_arguments).c_str());
    app->set_custom_terminal_saved(!config.terminal_executable.empty());
    wire();
}
WorkspaceController::~WorkspaceController() {
    alive->store(false); update_timer.stop(); server_toast_timer.stop();
    processes.reset(); terminals.reset(); git.reset(); icons.reset();
}
void WorkspaceController::schedule_update(bool metadata_changed) {
    if (metadata_changed) metadata_dirty->store(true);
    auto pending = update_pending;
    if (pending->exchange(true)) return;
    slint::invoke_from_event_loop([this, guard = alive, pending] {
        if (!guard->load()) return;
        // A one-shot only while data arrives; no idle timer or Git polling.
        update_timer.start(slint::TimerMode::SingleShot, std::chrono::milliseconds(50), [this, guard, pending] {
            pending->store(false);
            if (guard->load()) update();
        });
    });
}
void WorkspaceController::check_server_toast(const std::string& id, const ActionSnapshot& snapshot) {
    const auto toast_it = server_start_toasts.find(id);
    if (toast_it == server_start_toasts.end()) return;
    const auto& pending = toast_it->second;
    const auto url = snapshot.preferred_url();
    if (url && hooks.morph_toast) {
        hooks.morph_toast(pending.toast_id, "Started \"" + pending.label + "\"",
                          "Listening on " + url->url, false, true, true);
        server_start_toasts.erase(toast_it);
    } else if (!snapshot.active()) {
        if (hooks.morph_toast) {
            if (snapshot.state == ActionState::Failed) {
                const std::string err = snapshot.error.empty()
                    ? ("Exited with code " + std::to_string(snapshot.exit_code))
                    : snapshot.error;
                hooks.morph_toast(pending.toast_id, "Failed \"" + pending.label + "\"", err, true, true, true);
            } else if (snapshot.state == ActionState::Completed) {
                hooks.morph_toast(pending.toast_id, "Finished \"" + pending.label + "\"", "Completed (exit 0)", false, true, false);
            }
        }
        server_start_toasts.erase(toast_it);
    } else if (hooks.morph_toast
               && std::chrono::steady_clock::now() - pending.started_at >= std::chrono::milliseconds(5800)) {
        hooks.morph_toast(pending.toast_id, "Started \"" + pending.label + "\"", "Running in background", false, false, false);
        server_start_toasts.erase(toast_it);
    }
}
void WorkspaceController::update() {
    bool cards_changed = metadata_dirty->exchange(false);
    { std::lock_guard lock(pending_git_mutex);
      for (const auto& [path, status] : pending_git) {
          if (std::any_of(projects.get_all_projects().begin(), projects.get_all_projects().end(),
              [&](const auto& p) { return Win32Utils::same_path(p.wpath, path); })) git_view[path] = status;
      }
      pending_git.clear(); }
    for (const auto& [id, path] : run_projects) {
        const auto snapshot = processes->snapshot(id, false);
        const auto marker = std::make_pair(snapshot.state, snapshot.process_id);
        if (!snapshot.active() && observed[id] != marker) { git->request(path, true); stopping_actions.erase(id); }
        observed[id] = marker;
        check_server_toast(id, snapshot);
        sync_server_inbox(id, path, snapshot);
        const auto url = snapshot.preferred_url();
        const auto signature = std::to_string(static_cast<int>(snapshot.state)) + ":" + (url ? url->url : "");
        if (card_states[id] != signature) { card_states[id] = signature; cards_changed = true; }
    }
    if (cards_changed) hooks.refresh();
    refresh_running_processes();
    refresh_panel();
    if (app->get_customize_modal_open()) {
        refresh_customize_image(Win32Utils::normalize_path(Win32Utils::to_wstring(str(app->get_customize_project_path()))));
    }
}
void WorkspaceController::sync_server_inbox(const std::string& action_key, const std::wstring& path, const ActionSnapshot& snapshot) {
    if (!hooks.notify_inbox) return;
    const auto sep = action_key.rfind(':');
    if (sep == std::string::npos || sep + 1 >= action_key.size()) return;
    const std::string action_id = action_key.substr(sep + 1);
    const auto* action = find_action(path, action_id);
    std::string proj_name = Win32Utils::to_utf8(std::filesystem::path(path).filename().wstring());
    for (const auto& p : projects.get_all_projects()) {
        if (Win32Utils::same_path(p.wpath, path)) { proj_name = p.name; break; }
    }
    const std::string script_name = action ? action->name : action_id;

    if (snapshot.active()) {
        notified_server_failures.erase(action_key);
        const auto url = snapshot.preferred_url();
        if (url && notified_server_urls[action_key] != url->url) {
            notified_server_urls[action_key] = url->url;
            if (hooks.remove_inbox) hooks.remove_inbox("server-err:" + action_key);
            const std::string live_url = url->url;
            hooks.notify_inbox(
                "server-ready:" + action_key, "success",
                "Server ready \xC2\xB7 " + proj_name,
                live_url, true,
                "Open", [this, guard = alive, live_url] {
                    if (guard->load() && hooks.open_url) hooks.open_url(Win32Utils::to_wstring(live_url));
                },
                "Logs", [this, guard = alive, path, action_id] {
                    if (guard->load()) open_project_action(path, action_id);
                });
        }
    } else {
        if (notified_server_urls.erase(action_key) > 0 && hooks.remove_inbox) {
            hooks.remove_inbox("server-ready:" + action_key);
        }
        if (snapshot.state == ActionState::Failed && !stopping_actions.contains(action_key)
            && notified_server_failures.insert(action_key).second) {
            const std::string err = snapshot.error.empty()
                ? (script_name + " \xC2\xB7 exit " + std::to_string(snapshot.exit_code))
                : (script_name + " \xC2\xB7 " + snapshot.error);
            hooks.notify_inbox(
                "server-err:" + action_key, "error",
                "Server failed \xC2\xB7 " + proj_name,
                err, true,
                "View logs", [this, guard = alive, path, action_id] {
                    if (guard->load()) open_project_action(path, action_id);
                },
                "Restart", [this, guard = alive, path, action_id] {
                    if (guard->load()) restart_project_action(path, action_id);
                });
        }
    }
}
void WorkspaceController::refresh_running_processes() {
    std::vector<RunningProcessItem> items;
    for (const auto& project : projects.get_all_projects()) {
        for (const auto& action : all_actions(project.wpath)) {
            const auto snapshot = state(project.wpath, action);
            if (!snapshot.active() || !action.managed) continue;
            RunningProcessItem row{};
            row.project_path = project.path.c_str();
            row.project_name = project.name.c_str();
            row.action_id = action.id.c_str();
            row.script_name = action.name.c_str();
            row.command = Win32Utils::to_utf8(action.command).c_str();
            if (snapshot.process_id) row.pid_label = ("PID " + std::to_string(snapshot.process_id)).c_str();
            const auto url = snapshot.preferred_url();
            const auto manual = action.manual_url.empty() ? std::optional<LocalUrl>{} : LocalUrlDetector::validate(action.manual_url);
            row.url = url ? url->url.c_str() : (manual ? manual->url.c_str() : "");
            items.push_back(std::move(row));
        }
    }
    app->set_running_processes(std::make_shared<slint::VectorModel<RunningProcessItem>>(items));
}
std::wstring WorkspaceController::project_path() const { return Win32Utils::normalize_path(Win32Utils::to_wstring(str(app->get_workspace_path()))); }
std::vector<QuickAction> WorkspaceController::detect_project_scripts(const std::wstring& path) const {
    return ActionDetector::detect(path);
}
const QuickAction* WorkspaceController::primary_action(const std::vector<QuickAction>& list) {
    return ActionDetector::primary_action(list);
}
std::vector<QuickAction> WorkspaceController::all_actions(const std::wstring& path) const {
    std::vector<QuickAction> combined;
    const auto custom_it = association(config.project_actions, path);
    if (custom_it != config.project_actions.end()) {
        combined = custom_it->second;
    }
    const auto normalized = Win32Utils::normalize_path(path);
    std::vector<QuickAction> det;
    if (const auto cached = detected_actions_cache.find(normalized); cached != detected_actions_cache.end()) {
        det = cached->second;
    } else {
        det = detect_project_scripts(normalized);
        detected_actions_cache[normalized] = det;
    }
    for (auto& script : det) {
        if (std::none_of(combined.begin(), combined.end(), [&](const auto& c) { return c.id == script.id; })) {
            combined.push_back(std::move(script));
        }
    }
    return combined;
}
const QuickAction* WorkspaceController::find_action(const std::wstring& path, const std::string& id, bool* is_detected) const {
    const auto custom_it = association(config.project_actions, path);
    if (custom_it != config.project_actions.end()) {
        for (const auto& a : custom_it->second) {
            if (a.id == id) { if (is_detected) *is_detected = false; return &a; }
        }
    }
    const auto normalized = Win32Utils::normalize_path(path);
    const auto det_it = detected_actions_cache.find(normalized);
    if (det_it != detected_actions_cache.end()) {
        for (const auto& a : det_it->second) {
            if (a.id == id) { if (is_detected) *is_detected = true; return &a; }
        }
    }
    return nullptr;
}
std::string WorkspaceController::key(const std::wstring& path, const std::string& id) {
    auto normalized = Win32Utils::normalize_path(path);
    CharUpperBuffW(normalized.data(), static_cast<DWORD>(normalized.size()));
    return Win32Utils::to_utf8(normalized) + ":" + id;
}
ActionSnapshot WorkspaceController::state(const std::wstring& path, const QuickAction& action, bool include_output) const {
    const auto id = key(path, action.id);
    if (action.managed) return processes->snapshot(id, include_output);
    const auto found = terminal_states.find(id);
    return found == terminal_states.end() ? ActionSnapshot{} : found->second;
}
std::string WorkspaceController::status_label(const ActionSnapshot& value, bool managed) {
    switch (value.state) {
    case ActionState::Starting: return "Starting…";
    case ActionState::Running: return "Running";
    case ActionState::Completed: return managed ? "Completed · exit 0" : "Opened in terminal";
    case ActionState::Failed: return value.exit_code < 0 ? "Failed to start" : "Failed · exit " + std::to_string(value.exit_code);
    default: return value.forced_stop ? "Stopped · forced fallback used" : "Stopped";
    }
}
slint::Image WorkspaceController::icon_image(const std::wstring& metadata, bool& available) {
    available = false;
    if (const auto image = image_cache.find(metadata); image != image_cache.end()) { available = true; return image->second; }
    if (failed_icons.contains(metadata)) return {};
    const auto decoded = icons->cached(metadata);
    if (!decoded) { icons->request(metadata); return {}; }
    if (!decoded->pixels) { failed_icons.insert(metadata); return {}; }
    available = true;
    const auto& pixels = *decoded->pixels;
    static_assert(sizeof(slint::Rgba8Pixel) == 4);
    slint::Image image(slint::SharedPixelBuffer<slint::Rgba8Pixel>(pixels.width, pixels.height,
        reinterpret_cast<const slint::Rgba8Pixel*>(pixels.rgba.data())));
    // Images used by registered projects remain reusable even if the bounded
    // raw-pixel cache evicts them. No strong duplicate RGBA buffer is retained.
    image_cache[metadata] = image;
    return image;
}
GitStatus WorkspaceController::git_status(const std::wstring& project) {
    const auto path = Win32Utils::normalize_path(project);
    if (const auto found = git_view.find(path); found != git_view.end()) return found->second;
    const auto status = git->snapshot(path);
    if (status.state == GitState::Unchecked) {
        if (git_requested.insert(path).second) git->request(path);
    } else if (status.state != GitState::Pending) git_view[path] = status;
    return status;
}
void WorkspaceController::projects_changed() {
    std::set<std::wstring> paths, assigned;
    detected_actions_cache.clear();
    repo_icons_cache.clear();
    for (const auto& project : projects.get_all_projects()) {
        const auto norm = Win32Utils::normalize_path(project.wpath);
        paths.insert(project.wpath);
        const auto icon = association(config.project_icons, project.wpath);
        if (icon != config.project_icons.end()) assigned.insert(icon->second);
        const auto repo_icon = ProjectIconManager::find_repo_icon(std::filesystem::path(project.wpath));
        if (!repo_icon.empty()) {
            repo_icons_cache[norm] = repo_icon;
            assigned.insert(L"repo:" + norm);
        }
        detected_actions_cache[norm] = detect_project_scripts(project.wpath);
    }
    std::erase_if(git_view, [&](const auto& item) { return !paths.contains(item.first); });
    std::erase_if(git_requested, [&](const auto& item) { return !paths.contains(item); });
    std::erase_if(image_cache, [&](const auto& item) { return !assigned.contains(item.first); });
    std::erase_if(failed_icons, [&](const auto& item) { return !assigned.contains(item); });
    if ((app->get_workspace_open() || str(app->get_active_section()) == "servers") && !paths.contains(project_path())) {
        app->set_workspace_open(false);
        app->set_workspace_path("");
    }
}
slint::Image WorkspaceController::resolve_project_icon(const std::wstring& path, bool& has_icon, std::string& icon_source) {
    has_icon = false;
    icon_source.clear();
    const auto norm = Win32Utils::normalize_path(path);
    const auto assigned = association(config.project_icons, norm);
    if (assigned != config.project_icons.end()) {
        icon_source = "custom";
        return icon_image(assigned->second, has_icon);
    }
    std::filesystem::path repo_file;
    if (const auto it = repo_icons_cache.find(norm); it != repo_icons_cache.end()) {
        repo_file = it->second;
    } else {
        repo_file = ProjectIconManager::find_repo_icon(std::filesystem::path(norm));
        if (!repo_file.empty()) repo_icons_cache[norm] = repo_file;
    }
    if (repo_file.empty()) return {};
    const std::wstring key = L"repo:" + norm;
    if (const auto img = image_cache.find(key); img != image_cache.end()) {
        has_icon = true;
        icon_source = "auto";
        return img->second;
    }
    if (failed_icons.contains(key)) return {};
    const auto decoded = icons->cached(key);
    if (!decoded) {
        icons->request_external(key, repo_file);
        return {};
    }
    if (!decoded->pixels) {
        failed_icons.insert(key);
        return {};
    }
    const auto& pixels = *decoded->pixels;
    static_assert(sizeof(slint::Rgba8Pixel) == 4);
    slint::Image image(slint::SharedPixelBuffer<slint::Rgba8Pixel>(pixels.width, pixels.height,
        reinterpret_cast<const slint::Rgba8Pixel*>(pixels.rgba.data())));
    image_cache[key] = image;
    has_icon = true;
    icon_source = "auto";
    return image;
}
std::vector<ToolChipData> WorkspaceController::build_tool_chips(const ProjectItem& project) const {
    std::vector<ToolChipData> chips;
    std::vector<std::string> seen_urls;
    for (const auto& t : project.tools) {
        chips.push_back(ToolChipData{t.name.c_str(), t.url.c_str(), false});
        if (!t.url.empty()) seen_urls.push_back(t.url);
    }
    for (const auto& lnk : config.get_project_links(project.wpath)) {
        if (lnk.url.empty()) continue;
        if (std::find(seen_urls.begin(), seen_urls.end(), lnk.url) != seen_urls.end()) continue;
        seen_urls.push_back(lnk.url);
        chips.push_back(ToolChipData{lnk.label.c_str(), lnk.url.c_str(), true});
    }
    return chips;
}
void WorkspaceController::refresh_customize_image(const std::wstring& path) {
    if (!Win32Utils::same_path(path, Win32Utils::to_wstring(str(app->get_customize_project_path())))) return;
    bool has_icon = false;
    std::string source;
    const auto img = resolve_project_icon(path, has_icon, source);
    app->set_customize_custom_image(img);
    app->set_customize_has_image(has_icon);
    app->set_customize_icon_source(source.c_str());
}
void WorkspaceController::fill(ProjectData& data, const ProjectItem& project) {
    data.running = false; data.has_icon = false; data.run_label = ""; data.running_url = ""; data.running_action_id = "";
    data.short_path = project.short_path.c_str();
    data.description = project.description.c_str();
    data.stacks_label = project.stacks_label.c_str();
    data.primary_stack = (!project.stacks.empty() ? project.stacks[0] : project.type).c_str();
    data.secondary_stack = (project.stacks.size() > 1 ? project.stacks[1] : "").c_str();
    const auto preset = association(config.project_presets, project.wpath);
    if (preset != config.project_presets.end()) {
        data.preset_icon = preset->second.icon.c_str();
        if (!preset->second.color.empty()) data.color = parse_hex_color(preset->second.color);
    }
    if (Win32Utils::same_path(project.wpath, project_path())) {
        app->set_workspace_name(project.name.c_str()); app->set_workspace_folder(project.folder.c_str());
        app->set_workspace_type(project.type.c_str()); app->set_workspace_color(data.color);
        app->set_workspace_initial(project.initial.c_str()); app->set_workspace_preset_icon(data.preset_icon);
        app->set_workspace_tools(std::make_shared<slint::VectorModel<ToolChipData>>(build_tool_chips(project)));
    }
    const auto status = git_status(project.wpath);
    data.git_label = status.label().c_str();
    data.git_is_repo = (status.state == GitState::Repository);
    data.git_branch = status.branch.c_str();
    data.git_changed_count = status.changed;
    data.git_changed = status.changed != 0;
    data.git_dirty_text = status.state == GitState::Repository
        ? (status.changed ? (std::to_string(status.changed) + (status.changed == 1 ? " uncommitted change" : " uncommitted changes")).c_str() : "Clean working tree")
        : "";
    data.git_remote_url = status.remote_url.c_str();
    data.git_remote_label = status.remote_label.c_str();
    const auto assigned = association(config.project_icons, project.wpath);
    if (assigned != config.project_icons.end()) data.custom_icon = icon_image(assigned->second, data.has_icon);
    const auto list = all_actions(project.wpath);
    if (const auto* primary = primary_action(list)) data.default_action_name = primary->name.c_str();
    for (const auto& action : list) {
        const auto snapshot = state(project.wpath, action);
        if (!snapshot.active() || !action.managed) continue;
        data.running = true;
        data.running_action_id = action.id.c_str();
        if (const auto url = snapshot.preferred_url()) {
            data.running_url = url->url.c_str();
            data.run_label = url->url.substr(url->url.find("://") + 3).c_str();
        } else if (const auto manual = action.manual_url.empty() ? std::optional<LocalUrl>{} : LocalUrlDetector::validate(action.manual_url)) {
            data.running_url = manual->url.c_str();
            data.run_label = manual->url.substr(manual->url.find("://") + 3).c_str();
        } else {
            data.running_url = "";
            data.run_label = (action.name + " running").c_str();
        }
        break;
    }
}
void WorkspaceController::interact(const std::wstring& path) { git->request(path, true); }
void WorkspaceController::refresh_git_all() { for (const auto& project : projects.get_all_projects()) git->request(project.wpath, true); }
void WorkspaceController::open_workspace(const std::wstring& path, bool open_drawer) {
    const auto found = std::find_if(projects.get_all_projects().begin(), projects.get_all_projects().end(),
        [&](const auto& p) { return Win32Utils::same_path(p.wpath, path); });
    if (found == projects.get_all_projects().end()) { hooks.toast("This project is no longer available. Refresh the list.", true); return; }
    app->set_workspace_path(found->path.c_str());
    app->set_workspace_name(found->name.c_str()); app->set_workspace_folder(found->folder.c_str());
    app->set_workspace_type(found->type.c_str());
    const auto preset = association(config.project_presets, found->wpath);
    app->set_workspace_color(parse_hex_color(preset != config.project_presets.end() && !preset->second.color.empty() ? preset->second.color : found->color));
    app->set_workspace_initial(found->initial.c_str());
    app->set_workspace_preset_icon(preset != config.project_presets.end() ? preset->second.icon.c_str() : "");
    app->set_workspace_tools(std::make_shared<slint::VectorModel<ToolChipData>>(build_tool_chips(*found)));
    app->set_selected_action_id(""); app->set_action_editor_open(false);
    app->set_selected_action_url("");
    interact(found->wpath);
    const auto list = all_actions(found->wpath);
    std::string initial_action;
    for (const auto& a : list) {
        if (state(found->wpath, a).active()) { initial_action = a.id; break; }
    }
    if (initial_action.empty()) {
        if (const auto* primary = primary_action(list)) initial_action = primary->id;
    }
    if (!initial_action.empty()) app->set_selected_action_id(initial_action.c_str());
    refresh_panel(true);
    app->set_workspace_open(open_drawer);
}
void WorkspaceController::open_project_action(const std::wstring& path, const std::string& action_id) {
    open_workspace(path, true);
    if (!action_id.empty()) select_action(action_id);
}
void WorkspaceController::restart_project_action(const std::wstring& path, const std::string& action_id) {
    open_workspace(path, true);
    if (!action_id.empty()) run_action(path, action_id);
}
void WorkspaceController::refresh_panel(bool force) {
    const bool viewing_servers = str(app->get_active_section()) == "servers";
    if (!force && !app->get_workspace_open() && !viewing_servers) return;
    const auto path = project_path();
    if (path.empty()) return;
    const auto status = git_status(path);
    app->set_workspace_git(status.label().c_str()); app->set_workspace_git_error(status.error.c_str());
    app->set_workspace_git_remote_url(status.remote_url.c_str());
    app->set_workspace_git_remote_label(status.remote_label.c_str());
    const auto assigned = association(config.project_icons, path);
    bool has_icon = false;
    std::string icon_source;
    app->set_workspace_icon(resolve_project_icon(path, has_icon, icon_source));
    app->set_workspace_has_icon(has_icon);
    app->set_workspace_icon_assigned(assigned != config.project_icons.end());
    std::string icon_note;
    if (assigned != config.project_icons.end()) {
        if (failed_icons.contains(assigned->second))
            icon_note = "Custom icon unavailable. Choose another image or reset to the folder icon.";
    }
    app->set_workspace_icon_note(icon_note.c_str());
    std::vector<ActionData> rows;
    const auto custom_it = association(config.project_actions, path);
    const auto list = all_actions(path);
    for (const auto& action : list) {
        const bool is_custom = custom_it != config.project_actions.end() &&
            std::any_of(custom_it->second.begin(), custom_it->second.end(), [&](const auto& c) { return c.id == action.id; });
        const auto snapshot = state(path, action);
        ActionData row{}; row.id = action.id.c_str(); row.name = action.name.c_str();
        row.command = Win32Utils::to_utf8(action.command).c_str();
        row.active = snapshot.active(); row.managed = action.managed;
        row.stopping = stopping_actions.contains(key(path, action.id));
        row.detected = !is_custom;
        row.status = status_label(snapshot, action.managed).c_str();
        if (const auto url = snapshot.preferred_url()) row.url = url->url.c_str();
        rows.push_back(std::move(row));
    }
    const auto old_rows = app->get_workspace_actions();
    bool rows_changed = !old_rows || old_rows->row_count() != rows.size();
    for (size_t i = 0; !rows_changed && i < rows.size(); ++i) {
        const auto previous = old_rows->row_data(i);
        const auto& row = rows[i];
        rows_changed = !previous || previous->id != row.id || previous->name != row.name || previous->command != row.command
            || previous->status != row.status || previous->active != row.active || previous->managed != row.managed
            || previous->stopping != row.stopping || previous->detected != row.detected || previous->url != row.url;
    }
    if (rows_changed) app->set_workspace_actions(std::make_shared<slint::VectorModel<ActionData>>(rows));
    const auto selected = find_action(path, str(app->get_selected_action_id()));
    if (!selected) {
        app->set_selected_action_id(""); app->set_selected_action_name(""); app->set_selected_action_command("");
        app->set_selected_action_status(""); app->set_selected_action_active(false);
        app->set_selected_action_output(""); app->set_selected_action_note("");
        app->set_action_urls(std::make_shared<slint::VectorModel<slint::SharedString>>());
        app->set_action_url_index(-1); app->set_selected_action_url("");
        return;
    }
    const auto snapshot = state(path, *selected, true);
    app->set_selected_action_name(selected->name.c_str());
    app->set_selected_action_command(Win32Utils::to_utf8(selected->command).c_str());
    app->set_selected_action_status(status_label(snapshot, selected->managed).c_str());
    app->set_selected_action_active(snapshot.active());
    const auto action_key = key(path, selected->id);
    check_server_toast(action_key, snapshot);
    const size_t offset = cleared_output_offsets.contains(action_key) && cleared_output_offsets[action_key] <= snapshot.output.size()
        ? cleared_output_offsets[action_key] : 0;
    const auto readable_output = Win32Utils::to_utf8(Win32Utils::to_wstring(snapshot.output.substr(offset)));
    app->set_selected_action_output(readable_output.c_str());
    auto note = snapshot.error;
    if (!selected->managed) note = "This action belongs to its terminal window. Stop it there; output is not captured.";
    else if (snapshot.forced_stop) note = snapshot.state == ActionState::Stopped
        ? "The command did not stop gracefully. Its owned process tree was force-stopped."
        : "The command exited. Remaining child processes in its owned job were stopped.";
    app->set_selected_action_note(note.c_str());
    const auto previous_url = str(app->get_selected_action_url());
    selected_urls = snapshot.urls;
    if (selected_urls.empty() && !selected->manual_url.empty()) {
        if (const auto url = LocalUrlDetector::validate(selected->manual_url)) selected_urls.push_back(*url);
    }
    std::vector<slint::SharedString> labels;
    int index = -1;
    for (size_t i = 0; i < selected_urls.size(); ++i) {
        const auto& url = selected_urls[i];
        labels.emplace_back(((url.local ? "Local · " : "Network / configured · ") + url.url).c_str());
        if (url.url == previous_url) index = static_cast<int>(i);
    }
    if (index < 0 && !selected_urls.empty()) {
        index = 0;
        for (size_t i = 0; i < selected_urls.size(); ++i) if (selected_urls[i].local) { index = static_cast<int>(i); break; }
    }
    const auto old_urls = app->get_action_urls();
    bool urls_changed = !old_urls || old_urls->row_count() != labels.size();
    for (size_t i = 0; !urls_changed && i < labels.size(); ++i) urls_changed = old_urls->row_data(i) != labels[i];
    if (urls_changed) app->set_action_urls(std::make_shared<slint::VectorModel<slint::SharedString>>(labels));
    app->set_action_url_index(index);
    app->set_selected_action_url(index < 0 ? "" : selected_urls[index].url.c_str());
}
void WorkspaceController::select_action(const std::string& id) {
    if (str(app->get_selected_action_id()) != id) app->set_selected_action_url("");
    app->set_selected_action_id(id.c_str()); refresh_panel();
}
