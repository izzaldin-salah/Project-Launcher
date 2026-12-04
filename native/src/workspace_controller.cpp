#include "workspace_controller.hpp"
#include "win32_utils.hpp"
#include <algorithm>

namespace {
std::string str(const slint::SharedString& value) { return std::string(value.data(), value.size()); }
template<class Map> auto association(Map& map, const std::wstring& path) {
    const auto exact = map.find(path);
    if (exact != map.end()) return exact;
    return std::find_if(map.begin(), map.end(), [&](const auto& entry) { return Win32Utils::same_path(entry.first, path); });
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
    app->set_terminal_executable(Win32Utils::to_utf8(config.terminal_executable).c_str());
    app->set_terminal_arguments(Win32Utils::to_utf8(config.terminal_arguments).c_str());
    wire();
}
WorkspaceController::~WorkspaceController() {
    alive->store(false); update_timer.stop();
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
        const auto url = snapshot.preferred_url();
        const auto signature = std::to_string(static_cast<int>(snapshot.state)) + ":" + (url ? url->url : "");
        if (card_states[id] != signature) { card_states[id] = signature; cards_changed = true; }
    }
    if (cards_changed) hooks.refresh();
    update_active_server();
    refresh_panel();
}
void WorkspaceController::update_active_server() {
    bool any_running = false;
    for (const auto& project : projects.get_all_projects()) {
        const auto& list = actions(project.wpath);
        for (const auto& action : list) {
            const auto snapshot = state(project.wpath, action);
            if (!snapshot.active() || !action.managed) continue;
            any_running = true;
            const bool stopping = stopping_actions.contains(key(project.wpath, action.id));
            app->set_active_server_running(true);
            app->set_active_server_stopping(stopping);
            app->set_active_server_project_name(project.name.c_str());
            app->set_active_server_project_folder(project.folder.c_str());
            const auto status = git_status(project.wpath);
            app->set_active_server_git(status.label().c_str());
            app->set_active_server_action_name(action.name.c_str());
            app->set_active_server_command(Win32Utils::to_utf8(action.command).c_str());
            const auto url = snapshot.preferred_url();
            const auto manual = action.manual_url.empty() ? std::optional<LocalUrl>{} : LocalUrlDetector::validate(action.manual_url);
            app->set_active_server_url(url ? url->url.c_str() : (manual ? manual->url.c_str() : ""));
            app->set_active_server_status(stopping ? "Stopping…" : status_label(snapshot, action.managed).c_str());
            app->set_active_server_path(project.path.c_str());
            app->set_active_server_action_id(action.id.c_str());
            break;
        }
        if (any_running) break;
    }
    if (!any_running) {
        app->set_active_server_running(false);
        app->set_active_server_stopping(false);
        app->set_active_server_url("");
        app->set_active_server_status("");
        app->set_active_server_path("");
        app->set_active_server_action_id("");
    }
}
std::wstring WorkspaceController::project_path() const { return Win32Utils::normalize_path(Win32Utils::to_wstring(str(app->get_workspace_path()))); }
const std::vector<QuickAction>& WorkspaceController::actions(const std::wstring& path) const {
    const auto found = association(config.project_actions, path);
    static const std::vector<QuickAction> empty;
    return found == config.project_actions.end() ? empty : found->second;
}
const QuickAction* WorkspaceController::find_action(const std::wstring& path, const std::string& id) const {
    const auto& list = actions(path);
    const auto item = std::find_if(list.begin(), list.end(), [&](const auto& a) { return a.id == id; });
    return item == list.end() ? nullptr : &*item;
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
    for (const auto& project : projects.get_all_projects()) {
        paths.insert(project.wpath);
        const auto icon = association(config.project_icons, project.wpath);
        if (icon != config.project_icons.end()) assigned.insert(icon->second);
    }
    std::erase_if(git_view, [&](const auto& item) { return !paths.contains(item.first); });
    std::erase_if(git_requested, [&](const auto& item) { return !paths.contains(item); });
    std::erase_if(image_cache, [&](const auto& item) { return !assigned.contains(item.first); });
    std::erase_if(failed_icons, [&](const auto& item) { return !assigned.contains(item); });
    if (app->get_workspace_open() && !paths.contains(project_path())) app->set_workspace_open(false);
}
void WorkspaceController::fill(ProjectData& data, const ProjectItem& project) {
    data.running = false; data.has_icon = false;
    if (app->get_workspace_open() && Win32Utils::same_path(project.wpath, project_path())) {
        app->set_workspace_name(project.name.c_str()); app->set_workspace_folder(project.folder.c_str());
    }
    const auto status = git_status(project.wpath);
    data.git_label = status.label().c_str();
    data.git_is_repo = (status.state == GitState::Repository);
    data.git_changed = status.changed != 0;
    const auto assigned = association(config.project_icons, project.wpath);
    if (assigned != config.project_icons.end()) data.custom_icon = icon_image(assigned->second, data.has_icon);
    const auto& list = actions(project.wpath);
    if (!list.empty()) data.default_action_name = list.front().name.c_str();
    for (const auto& action : list) {
        const auto snapshot = state(project.wpath, action);
        if (!snapshot.active() || !action.managed) continue;
        data.running = true;
        auto label = std::string(snapshot.state == ActionState::Starting ? "Starting" : "Running");
        if (const auto url = snapshot.preferred_url()) {
            auto host_port = url->url.substr(url->url.find("://") + 3);
            for (const char* loop : {"localhost:", "127.0.0.1:", "[::1]:"}) {
                const auto prefix = std::string_view(loop);
                if (host_port.rfind(prefix, 0) == 0) {
                    host_port = ":" + host_port.substr(prefix.size());
                    break;
                }
            }
            label += " " + host_port;
        }
        else label += " · " + action.name;
        data.run_label = label.c_str(); break;
    }
}
void WorkspaceController::interact(const std::wstring& path) { git->request(path, true); }
void WorkspaceController::refresh_git_all() { for (const auto& project : projects.get_all_projects()) git->request(project.wpath, true); }
void WorkspaceController::open_workspace(const std::wstring& path) {
    const auto found = std::find_if(projects.get_all_projects().begin(), projects.get_all_projects().end(),
        [&](const auto& p) { return Win32Utils::same_path(p.wpath, path); });
    if (found == projects.get_all_projects().end()) { hooks.toast("This project is no longer available. Refresh the list.", true); return; }
    app->set_workspace_path(found->path.c_str());
    app->set_workspace_name(found->name.c_str()); app->set_workspace_folder(found->folder.c_str());
    app->set_selected_action_id(""); app->set_action_editor_open(false);
    app->set_selected_action_url("");
    app->set_settings_open(false); app->set_workspace_open(true);
    interact(found->wpath);
    if (!actions(found->wpath).empty()) app->set_selected_action_id(actions(found->wpath).front().id.c_str());
    refresh_panel();
}
void WorkspaceController::refresh_panel() {
    if (!app->get_workspace_open()) return;
    const auto path = project_path();
    const auto status = git_status(path);
    app->set_workspace_git(status.label().c_str()); app->set_workspace_git_error(status.error.c_str());
    const auto assigned = association(config.project_icons, path);
    bool has_icon = false;
    app->set_workspace_icon(assigned == config.project_icons.end() ? slint::Image{} : icon_image(assigned->second, has_icon));
    app->set_workspace_has_icon(has_icon);
    app->set_workspace_icon_assigned(assigned != config.project_icons.end());
    std::string icon_note;
    if (assigned != config.project_icons.end()) {
        if (failed_icons.contains(assigned->second))
            icon_note = "Custom icon unavailable. Choose another image or reset to the folder icon.";
    }
    app->set_workspace_icon_note(icon_note.c_str());
    std::vector<ActionData> rows;
    for (const auto& action : actions(path)) {
        const auto snapshot = state(path, action);
        ActionData row{}; row.id = action.id.c_str(); row.name = action.name.c_str(); row.command = Win32Utils::to_utf8(action.command).c_str();
        row.active = snapshot.active(); row.managed = action.managed; row.stopping = stopping_actions.contains(key(path, action.id));
        row.status = status_label(snapshot, action.managed).c_str(); rows.push_back(std::move(row));
    }
    const auto old_rows = app->get_workspace_actions();
    bool rows_changed = !old_rows || old_rows->row_count() != rows.size();
    for (size_t i = 0; !rows_changed && i < rows.size(); ++i) {
        const auto previous = old_rows->row_data(i);
        const auto& row = rows[i];
        rows_changed = !previous || previous->id != row.id || previous->name != row.name || previous->command != row.command
            || previous->status != row.status || previous->active != row.active || previous->managed != row.managed || previous->stopping != row.stopping;
    }
    if (rows_changed) app->set_workspace_actions(std::make_shared<slint::VectorModel<ActionData>>(rows));
    const auto selected = find_action(path, str(app->get_selected_action_id()));
    if (!selected) { app->set_selected_action_id(""); app->set_selected_action_command(""); return; }
    const auto snapshot = state(path, *selected, true);
    app->set_selected_action_name(selected->name.c_str());
    app->set_selected_action_command(Win32Utils::to_utf8(selected->command).c_str());
    app->set_selected_action_status(status_label(snapshot, selected->managed).c_str());
    const auto readable_output = Win32Utils::to_utf8(Win32Utils::to_wstring(snapshot.output));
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
