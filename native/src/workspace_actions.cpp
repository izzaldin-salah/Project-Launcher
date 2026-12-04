#include "workspace_controller.hpp"
#include "win32_utils.hpp"
#include <algorithm>
#include <objbase.h>

namespace {
std::string str(const slint::SharedString& value) { return std::string(value.data(), value.size()); }
template<class Map> auto association(Map& map, const std::wstring& path) {
    return std::find_if(map.begin(), map.end(), [&](const auto& entry) { return Win32Utils::same_path(entry.first, path); });
}
std::string new_id() {
    GUID id{}; wchar_t text[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, text, 40)) return {};
    return Win32Utils::to_utf8(std::wstring(text + 1, 36));
}
}
void WorkspaceController::launch_terminal(const std::wstring& project, const QuickAction* action) {
    auto directory = std::filesystem::path(action ? action->working_directory : L"");
    if (directory.empty()) directory = project;
    else if (directory.is_relative()) directory = std::filesystem::path(project) / directory;
    const auto id = action ? key(project, action->id) : std::string{};
    if (action) { terminal_states[id] = {}; terminal_states[id].state = ActionState::Starting; }
    const bool queued = terminals->launch(directory.lexically_normal().wstring(), config.terminal_executable,
        config.terminal_arguments, action ? action->command : L"", [this, guard = alive, project, id](bool success, std::string error) {
            if (!guard->load()) return;
            slint::invoke_from_event_loop([this, guard, project, id, success, error = std::move(error)] {
                if (!guard->load()) return;
                if (!id.empty()) {
                    auto& snapshot = terminal_states[id];
                    snapshot.state = success ? ActionState::Completed : ActionState::Failed;
                    snapshot.error = error;
                }
                hooks.toast(success ? "Opened in terminal" : error, !success);
                git->request(project, true); update();
            });
        });
    if (!queued) {
        if (!id.empty()) { terminal_states[id].state = ActionState::Failed; terminal_states[id].error = "The terminal queue is busy."; }
        hooks.toast("The terminal queue is busy. Try again.", true);
    }
    interact(project); hooks.refresh(); refresh_panel();
}
void WorkspaceController::run_action(const std::wstring& project, const std::string& id) {
    const auto action = find_action(project, id);
    if (!action) { hooks.toast("This action no longer exists.", true); return; }
    if (state(project, *action).active()) { hooks.toast("This action is already starting or running.", true); return; }
    if (!action->managed) { launch_terminal(project, action); return; }
    std::string error;
    const auto action_key = key(project, id);
    run_projects[action_key] = project;
    stopping_actions.erase(action_key);
    if (!processes->start(action_key, project, *action, error)) { hooks.toast(error, true); return; }
    if (Win32Utils::same_path(project, project_path())) app->set_selected_action_id(id.c_str());
    update_active_server(); hooks.refresh(); refresh_panel();
}
void WorkspaceController::stop_action(const std::wstring& path, const std::string& id) {
    const auto action = find_action(path, id);
    if (!action || !action->managed || !state(path, *action).active()) return;
    const auto action_key = key(path, id);
    stopping_actions.insert(action_key);
    processes->stop(action_key);
    update_active_server(); hooks.refresh(); refresh_panel();
}
void WorkspaceController::edit_action(const std::string& id) {
    const auto action = id.empty() ? nullptr : find_action(project_path(), id);
    if (!id.empty() && !action) return;
    if (action && state(project_path(), *action).active()) { hooks.toast("Stop this action before editing it.", true); return; }
    app->set_draft_id(id.c_str()); app->set_draft_name(action ? action->name.c_str() : "");
    app->set_draft_command(action ? Win32Utils::to_utf8(action->command).c_str() : "");
    app->set_draft_directory(action ? Win32Utils::to_utf8(action->working_directory).c_str() : "");
    app->set_draft_url(action ? action->manual_url.c_str() : "");
    app->set_draft_managed(action ? action->managed : true); app->set_draft_server(action ? action->server : true);
    app->set_action_editor_open(true);
    if (action) select_action(id);
}
void WorkspaceController::save_action() {
    const auto path = project_path();
    auto id = str(app->get_draft_id());
    const auto previous = find_action(path, id);
    if (!id.empty() && !previous) { hooks.toast("This action was removed. Add a new action.", true); return; }
    if (previous && state(path, *previous).active()) { hooks.toast("Stop this action before editing it.", true); return; }
    if (id.empty()) id = new_id();
    QuickAction action{id, str(app->get_draft_name()), Win32Utils::to_wstring(str(app->get_draft_command())),
        Win32Utils::to_wstring(str(app->get_draft_directory())), app->get_draft_managed(), app->get_draft_server(), str(app->get_draft_url())};
    if (!action.valid()) { hooks.toast("Enter an action name and command (up to 200 and 16000 characters).", true); return; }
    if (!action.manual_url.empty() && !LocalUrlDetector::validate(action.manual_url)) { hooks.toast("Enter a valid HTTP or HTTPS URL, or leave it empty.", true); return; }
    auto candidate = config;
    const auto old = association(candidate.project_actions, path);
    auto& list = candidate.project_actions[old == candidate.project_actions.end() ? path : old->first];
    const auto found = std::find_if(list.begin(), list.end(), [&](const auto& value) { return value.id == id; });
    if (found == list.end()) {
        if (list.size() >= 64) { hooks.toast("This project already has 64 actions. Remove one first.", true); return; }
        list.push_back(action);
    } else *found = action;
    if (!hooks.save(std::move(candidate))) return;
    app->set_action_editor_open(false); app->set_selected_action_id(id.c_str());
    hooks.toast("Action saved", false); hooks.refresh(); refresh_panel();
}
void WorkspaceController::delete_action(const std::string& id) {
    const auto path = project_path();
    const auto action = find_action(path, id);
    if (!action) return;
    if (state(path, *action).active()) { hooks.toast("Stop this action before deleting it.", true); return; }
    auto candidate = config;
    const auto found = association(candidate.project_actions, path);
    if (found == candidate.project_actions.end()) return;
    std::erase_if(found->second, [&](const auto& a) { return a.id == id; });
    if (!hooks.save(std::move(candidate))) return;
    const auto removed_key = key(path, id);
    run_projects.erase(removed_key); observed.erase(removed_key); card_states.erase(removed_key); terminal_states.erase(removed_key);
    if (str(app->get_selected_action_id()) == id) app->set_selected_action_id("");
    if (str(app->get_draft_id()) == id) app->set_action_editor_open(false);
    hooks.toast("Action removed", false); hooks.refresh(); refresh_panel();
}
void WorkspaceController::remove_unused_icon(const std::wstring& metadata) {
    if (metadata.empty()) return;
    if (std::none_of(config.project_icons.begin(), config.project_icons.end(), [&](const auto& entry) {
        return _wcsicmp(entry.second.c_str(), metadata.c_str()) == 0;
    })) { image_cache.erase(metadata); failed_icons.erase(metadata); icons->remove_managed(metadata); }
}
void WorkspaceController::change_icon() {
    const auto path = project_path();
    std::wstring source;
    if (!hooks.pick_image(source)) return;
    const auto generation = ++icon_generations[path];
    icons->import_file(source, [this, guard = alive, path, generation](const IconResult& result) {
        if (!guard->load()) return;
        slint::invoke_from_event_loop([this, guard, path, generation, result] {
            if (!guard->load()) return;
            if (icon_generations[path] != generation) { remove_unused_icon(result.metadata); return; }
            if (!result.pixels) { hooks.toast(result.error, true); return; }
            auto candidate = config;
            auto old = association(candidate.project_icons, path);
            std::wstring previous;
            if (old != candidate.project_icons.end()) { previous = old->second; candidate.project_icons.erase(old); }
            candidate.project_icons[path] = result.metadata;
            if (!hooks.save(std::move(candidate))) { remove_unused_icon(result.metadata); return; }
            remove_unused_icon(previous); hooks.toast("Project icon updated", false); hooks.refresh(); refresh_panel();
        });
    });
}
void WorkspaceController::reset_icon() {
    const auto path = project_path();
    ++icon_generations[path];
    auto candidate = config;
    const auto found = association(candidate.project_icons, path);
    if (found == candidate.project_icons.end()) return;
    const auto previous = found->second; candidate.project_icons.erase(found);
    if (!hooks.save(std::move(candidate))) return;
    remove_unused_icon(previous); hooks.toast("Default folder icon restored", false); hooks.refresh(); refresh_panel();
}
void WorkspaceController::wire() {
    app->on_open_terminal([this](slint::SharedString path) { launch_terminal(Win32Utils::to_wstring(str(path))); });
    app->on_open_workspace([this](slint::SharedString path) { open_workspace(Win32Utils::to_wstring(str(path))); });
    app->on_run_default_action([this](slint::SharedString value) {
        const auto path = Win32Utils::to_wstring(str(value));
        const auto& list = actions(path);
        if (list.empty()) { open_workspace(path); edit_action(""); return; }
        if (std::any_of(list.begin(), list.end(), [&](const auto& action) { return state(path, action).active(); })) { open_workspace(path); return; }
        run_action(path, list.front().id);
    });
    app->on_new_action([this] { edit_action(""); });
    app->on_edit_action([this](slint::SharedString id) { edit_action(str(id)); });
    app->on_select_action([this](slint::SharedString id) { select_action(str(id)); });
    app->on_save_action([this] { save_action(); });
    app->on_delete_action([this](slint::SharedString id) { delete_action(str(id)); });
    app->on_run_action([this](slint::SharedString id) { run_action(project_path(), str(id)); });
    app->on_stop_action([this](slint::SharedString value) {
        const auto id = str(value);
        auto path = project_path();
        if (!app->get_workspace_open() || !find_action(path, id)) {
            const auto fallback = Win32Utils::normalize_path(Win32Utils::to_wstring(str(app->get_active_server_path())));
            if (!fallback.empty() && find_action(fallback, id)) path = fallback;
        }
        stop_action(path, id);
    });
    app->on_stop_project_action([this](slint::SharedString project, slint::SharedString id) {
        stop_action(Win32Utils::normalize_path(Win32Utils::to_wstring(str(project))), str(id));
    });
    app->on_open_external_url([this](slint::SharedString value) {
        const auto url = LocalUrlDetector::validate(str(value));
        if (!url || !hooks.open_url(Win32Utils::to_wstring(url->url))) hooks.toast("The selected URL could not be opened.", true);
    });
    app->on_copy_external_url([this](slint::SharedString value) {
        const auto url = LocalUrlDetector::validate(str(value));
        if (!url || !hooks.copy(Win32Utils::to_wstring(url->url))) hooks.toast("The URL could not be copied.", true);
        else hooks.toast("URL copied", false);
    });
    app->on_browse_action_directory([this] { std::wstring path; if (hooks.pick_folder(path)) app->set_draft_directory(Win32Utils::to_utf8(path).c_str()); });
    app->on_change_project_icon([this] { change_icon(); }); app->on_reset_project_icon([this] { reset_icon(); });
    app->on_refresh_project_git([this] { interact(project_path()); });
    app->on_select_action_url([this](int index) {
        if (index < 0 || static_cast<size_t>(index) >= selected_urls.size()) return;
        app->set_action_url_index(index); app->set_selected_action_url(selected_urls[index].url.c_str());
    });
    app->on_open_action_url([this] {
        const auto url_str = str(app->get_selected_action_url());
        if (app->get_workspace_open() && !find_action(project_path(), str(app->get_selected_action_id()))) return;
        if (!app->get_workspace_open() && url_str.empty()) return;
        const auto url = LocalUrlDetector::validate(url_str);
        if (!url || !hooks.open_url(Win32Utils::to_wstring(url->url))) hooks.toast("The selected URL could not be opened.", true);
    });
    app->on_copy_action_url([this] {
        const auto url_str = str(app->get_selected_action_url());
        if (app->get_workspace_open() && !find_action(project_path(), str(app->get_selected_action_id()))) return;
        if (!app->get_workspace_open() && url_str.empty()) return;
        const auto url = LocalUrlDetector::validate(url_str);
        if (!url || !hooks.copy(Win32Utils::to_wstring(url->url))) hooks.toast("The URL could not be copied.", true);
        else hooks.toast("URL copied", false);
    });
    app->on_browse_terminal([this] { std::wstring path; if (hooks.pick_executable(path)) app->set_terminal_executable(Win32Utils::to_utf8(path).c_str()); });
    app->on_save_terminal([this] {
        auto candidate = config;
        candidate.terminal_executable = Win32Utils::to_wstring(str(app->get_terminal_executable()));
        candidate.terminal_arguments = Win32Utils::to_wstring(str(app->get_terminal_arguments()));
        // Existence is checked on the terminal worker at launch; paths can be configured before installation.
        if (hooks.save(std::move(candidate))) hooks.toast("Terminal preference saved", false);
    });
    app->on_reset_terminal([this] {
        auto candidate = config; candidate.terminal_executable.clear(); candidate.terminal_arguments.clear();
        if (!hooks.save(std::move(candidate))) return;
        app->set_terminal_executable(""); app->set_terminal_arguments(""); hooks.toast("Automatic terminal selection restored", false);
    });
}
