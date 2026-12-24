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
std::string extract_url_port(const std::string& url) {
    const size_t scheme = url.find("://");
    if (scheme == std::string::npos) return {};
    const size_t host_start = scheme + 3;
    const size_t slash = url.find('/', host_start);
    const std::string authority = slash == std::string::npos ? url.substr(host_start) : url.substr(host_start, slash - host_start);
    const size_t colon = authority.rfind(':');
    if (colon == std::string::npos || colon + 1 >= authority.size()) return {};
    const std::string port = authority.substr(colon + 1);
    if (port.empty() || !std::all_of(port.begin(), port.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) return {};
    return port;
}
std::string display_action_label(const QuickAction& action) {
    const std::string cmd = Win32Utils::to_utf8(action.command);
    if (!cmd.empty() && cmd.size() <= 36 && cmd.find('\\') == std::string::npos) return cmd;
    return action.name;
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
                if (!success) hooks.toast(error, true);
                git->request(project, true); update();
            });
        }, config.terminal_shell);
    if (!queued) {
        if (!id.empty()) { terminal_states[id].state = ActionState::Failed; terminal_states[id].error = "The terminal queue is busy."; }
        hooks.toast("The terminal queue is busy. Try again.", true);
    } else {
        projects.record_launch(Win32Utils::to_utf8(project));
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
    notified_server_failures.erase(action_key);
    notified_server_urls.erase(action_key);
    if (hooks.remove_inbox) hooks.remove_inbox("server-err:" + action_key);
    cleared_output_offsets.erase(action_key);
    if (!processes->start(action_key, project, *action, error)) {
        hooks.toast(error, true);
        if (hooks.notify_inbox) {
            std::string proj_name = Win32Utils::to_utf8(std::filesystem::path(project).filename().wstring());
            for (const auto& p : projects.get_all_projects()) {
                if (Win32Utils::same_path(p.wpath, project)) { proj_name = p.name; break; }
            }
            hooks.notify_inbox(
                "server-err:" + action_key, "error",
                "Failed to start \xC2\xB7 " + proj_name,
                action->name + " \xC2\xB7 " + error, false,
                "View logs", [this, guard = alive, project, id] {
                    if (guard->load()) open_project_action(project, id);
                },
                "Retry", [this, guard = alive, project, id] {
                    if (guard->load()) restart_project_action(project, id);
                });
        }
        return;
    }
    if (Win32Utils::same_path(project, project_path())) app->set_selected_action_id(id.c_str());
    projects.record_launch(Win32Utils::to_utf8(project));
    const std::string cmd_utf8 = Win32Utils::to_utf8(action->command);
    const std::string label = display_action_label(*action);
    if (hooks.event) hooks.event("Started \"" + label + "\"", cmd_utf8);
    const auto manual = action->manual_url.empty() ? std::optional<LocalUrl>{} : LocalUrlDetector::validate(action->manual_url);
    if (manual) {
        server_start_toasts.erase(action_key);
        if (hooks.toast_rich) hooks.toast_rich("Started \"" + label + "\"", "Listening on " + manual->url, false, true);
        else hooks.toast("Started \"" + label + "\"", false);
        if (hooks.notify_inbox) {
            std::string proj_name = Win32Utils::to_utf8(std::filesystem::path(project).filename().wstring());
            for (const auto& p : projects.get_all_projects()) {
                if (Win32Utils::same_path(p.wpath, project)) { proj_name = p.name; break; }
            }
            const std::string live_url = manual->url;
            notified_server_urls[action_key] = live_url;
            hooks.notify_inbox(
                "server-ready:" + action_key, "success",
                "Server ready \xC2\xB7 " + proj_name,
                live_url, true,
                "Open", [this, guard = alive, live_url] {
                    if (guard->load() && hooks.open_url) hooks.open_url(Win32Utils::to_wstring(live_url));
                },
                "Logs", [this, guard = alive, project, id] {
                    if (guard->load()) open_project_action(project, id);
                });
        }
    } else if (hooks.toast_loading && hooks.morph_toast) {
        const int tid = hooks.toast_loading("Starting \"" + label + "\"\xE2\x80\xA6", "Waiting for local server\xE2\x80\xA6", true);
        server_start_toasts[action_key] = PendingServerToast{ tid, label, std::chrono::steady_clock::now() };
        server_toast_timer.start(slint::TimerMode::SingleShot, std::chrono::milliseconds(6000), [this, guard = alive] {
            if (guard->load()) update();
        });
    } else if (hooks.toast_rich) {
        hooks.toast_rich("Started \"" + label + "\"", cmd_utf8, false, true);
    } else {
        hooks.toast("Started \"" + label + "\"", false);
    }
    refresh_running_processes(); hooks.refresh(); refresh_panel();
}
void WorkspaceController::stop_action(const std::wstring& path, const std::string& id) {
    const auto action = find_action(path, id);
    if (!action || !action->managed) return;
    const auto snap = state(path, *action);
    if (!snap.active()) return;
    const auto action_key = key(path, id);
    int pending_tid = 0;
    if (const auto pit = server_start_toasts.find(action_key); pit != server_start_toasts.end()) {
        pending_tid = pit->second.toast_id;
        server_start_toasts.erase(pit);
    }
    stopping_actions.insert(action_key);
    notified_server_urls.erase(action_key);
    if (hooks.remove_inbox) hooks.remove_inbox("server-ready:" + action_key);
    processes->stop(action_key);
    const std::string label = display_action_label(*action);
    if (hooks.event) hooks.event("Stopped \"" + label + "\"", Win32Utils::to_utf8(path));
    std::string stop_detail = label;
    const auto detected_url = snap.preferred_url();
    const auto manual_url = action->manual_url.empty() ? std::optional<LocalUrl>{} : LocalUrlDetector::validate(action->manual_url);
    const std::string active_url = detected_url ? detected_url->url : (manual_url ? manual_url->url : "");
    const std::string port = extract_url_port(active_url);
    if (!port.empty()) stop_detail += " (port " + port + ")";
    if (pending_tid > 0 && hooks.morph_toast) {
        hooks.morph_toast(pending_tid, "Server process stopped cleanly", stop_detail, false, true, true);
    } else if (hooks.toast_rich) {
        hooks.toast_rich("Server process stopped cleanly", stop_detail, false, true);
    } else {
        hooks.toast("Server process stopped cleanly", false);
    }
    refresh_running_processes(); hooks.refresh(); refresh_panel();
}
void WorkspaceController::edit_action(const std::string& id) {
    bool is_detected = false;
    const auto action = id.empty() ? nullptr : find_action(project_path(), id, &is_detected);
    if (!id.empty() && (!action || is_detected)) return;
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
    bool is_detected = false;
    const auto previous = find_action(path, id, &is_detected);
    if (!id.empty() && (!previous || is_detected)) { hooks.toast("This action was removed or is read-only. Add a new action.", true); return; }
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
    hooks.refresh(); refresh_panel();
}
void WorkspaceController::delete_action(const std::string& id) {
    const auto path = project_path();
    bool is_detected = false;
    const auto action = find_action(path, id, &is_detected);
    if (!action || is_detected) return;
    if (state(path, *action).active()) { hooks.toast("Stop this action before deleting it.", true); return; }
    const QuickAction removed_action = *action;
    auto candidate = config;
    const auto found = association(candidate.project_actions, path);
    if (found == candidate.project_actions.end()) return;
    std::erase_if(found->second, [&](const auto& a) { return a.id == id; });
    if (!hooks.save(std::move(candidate))) return;
    const auto removed_key = key(path, id);
    run_projects.erase(removed_key); observed.erase(removed_key); card_states.erase(removed_key);
    terminal_states.erase(removed_key); cleared_output_offsets.erase(removed_key);
    if (str(app->get_selected_action_id()) == id) app->set_selected_action_id("");
    if (str(app->get_draft_id()) == id) app->set_action_editor_open(false);
    hooks.refresh(); refresh_panel();
    if (hooks.toast_action) {
        hooks.toast_action("Action removed", removed_action.name, "Undo", [this, guard = alive, path, removed_action] {
            if (!guard->load()) return;
            auto next = config;
            const auto existing = association(next.project_actions, path);
            auto& list = next.project_actions[existing == next.project_actions.end() ? path : existing->first];
            if (std::none_of(list.begin(), list.end(), [&](const auto& a) { return a.id == removed_action.id; })) {
                list.push_back(removed_action);
            }
            if (!hooks.save(std::move(next))) return;
            if (Win32Utils::same_path(path, project_path())) app->set_selected_action_id(removed_action.id.c_str());
            hooks.refresh(); refresh_panel();
        });
    }
}
void WorkspaceController::remove_unused_icon(const std::wstring& metadata) {
    if (metadata.empty()) return;
    if (std::none_of(config.project_icons.begin(), config.project_icons.end(), [&](const auto& entry) {
        return _wcsicmp(entry.second.c_str(), metadata.c_str()) == 0;
    })) { image_cache.erase(metadata); failed_icons.erase(metadata); icons->remove_managed(metadata); }
}
void WorkspaceController::change_icon_for(const std::wstring& target_path) {
    const auto path = Win32Utils::normalize_path(target_path);
    if (path.empty()) return;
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
            remove_unused_icon(previous);
            hooks.refresh(); refresh_panel(); refresh_customize_image(path);
        });
    });
}
void WorkspaceController::reset_icon_for(const std::wstring& target_path) {
    const auto path = Win32Utils::normalize_path(target_path);
    if (path.empty()) return;
    ++icon_generations[path];
    auto candidate = config;
    const auto found = association(candidate.project_icons, path);
    if (found == candidate.project_icons.end()) return;
    const auto previous = found->second; candidate.project_icons.erase(found);
    if (!hooks.save(std::move(candidate))) return;
    remove_unused_icon(previous);
    hooks.refresh(); refresh_panel(); refresh_customize_image(path);
}
void WorkspaceController::wire() {
    app->on_open_terminal([this](slint::SharedString path) { launch_terminal(Win32Utils::to_wstring(str(path))); });
    app->on_open_workspace([this](slint::SharedString path) { open_workspace(Win32Utils::to_wstring(str(path)), true); });
    app->on_close_workspace([this] { app->set_workspace_open(false); });
    app->on_select_server_project([this](slint::SharedString path) { open_workspace(Win32Utils::to_wstring(str(path)), false); });
    app->on_start_primary_script([this](slint::SharedString value) {
        const auto path = Win32Utils::normalize_path(Win32Utils::to_wstring(str(value)));
        const auto list = all_actions(path);
        const auto* primary = primary_action(list);
        if (!primary) { open_workspace(path, true); edit_action(""); return; }
        open_workspace(path, true);
        if (!state(path, *primary).active()) run_action(path, primary->id);
    });
    app->on_new_action([this] {
        if (app->get_action_editor_open()) app->set_action_editor_open(false);
        else edit_action("");
    });
    app->on_edit_action([this](slint::SharedString id) { edit_action(str(id)); });
    app->on_select_action([this](slint::SharedString id) { select_action(str(id)); });
    app->on_save_action([this] { save_action(); });
    app->on_delete_action([this](slint::SharedString id) { delete_action(str(id)); });
    app->on_run_action([this](slint::SharedString id) { run_action(project_path(), str(id)); });
    app->on_stop_action([this](slint::SharedString value) {
        stop_action(project_path(), str(value));
    });
    app->on_stop_project_action([this](slint::SharedString project, slint::SharedString id) {
        stop_action(Win32Utils::normalize_path(Win32Utils::to_wstring(str(project))), str(id));
    });
    app->on_copy_action_logs([this] {
        const auto output = str(app->get_selected_action_output());
        if (output.empty()) return;
        if (!hooks.copy(Win32Utils::to_wstring(output))) {
            hooks.toast("Could not copy console logs. Try again.", true);
        } else if (hooks.toast_rich) {
            hooks.toast_rich("Console logs copied", str(app->get_selected_action_name()), false, false);
        } else {
            hooks.toast("Console logs copied", false);
        }
    });
    app->on_clear_action_logs([this] {
        const auto path = project_path();
        const auto id = str(app->get_selected_action_id());
        const auto selected = find_action(path, id);
        if (!selected) return;
        const auto snap = state(path, *selected, true);
        cleared_output_offsets[key(path, id)] = snap.output.size();
        refresh_panel();
    });
    app->on_open_external_url([this](slint::SharedString value) {
        const auto url = LocalUrlDetector::validate(str(value));
        if (!url || !hooks.open_url(Win32Utils::to_wstring(url->url))) hooks.toast("The selected URL could not be opened.", true);
    });
    app->on_copy_external_url([this](slint::SharedString value) {
        const auto url = LocalUrlDetector::validate(str(value));
        if (!url || !hooks.copy(Win32Utils::to_wstring(url->url))) hooks.toast("The URL could not be copied.", true);
        else if (hooks.toast_rich) hooks.toast_rich("URL copied", url->url, false, true);
        else hooks.toast("URL copied", false);
    });
    app->on_browse_action_directory([this] { std::wstring path; if (hooks.pick_folder(path)) app->set_draft_directory(Win32Utils::to_utf8(path).c_str()); });
    app->on_choose_project_icon_for([this](slint::SharedString p) { change_icon_for(Win32Utils::to_wstring(str(p))); });
    app->on_reset_project_icon_for([this](slint::SharedString p) { reset_icon_for(Win32Utils::to_wstring(str(p))); });
    app->on_refresh_project_git([this] { interact(project_path()); });
    app->on_select_action_url([this](int index) {
        if (index < 0 || static_cast<size_t>(index) >= selected_urls.size()) return;
        app->set_action_url_index(index); app->set_selected_action_url(selected_urls[index].url.c_str());
    });
    app->on_terminal_shell_changed([this](slint::SharedString value) {
        const std::string shell = str(value) == "cmd" ? "cmd" : "powershell";
        auto candidate = config;
        candidate.terminal_shell = shell;
        candidate.terminal_executable.clear();
        candidate.terminal_arguments.clear();
        if (!hooks.save(std::move(candidate))) {
            app->set_terminal_shell(config.terminal_shell.c_str());
            app->set_custom_terminal_saved(!config.terminal_executable.empty());
            return;
        }
        app->set_terminal_shell(config.terminal_shell.c_str());
        app->set_terminal_executable("");
        app->set_terminal_arguments("");
        app->set_custom_terminal_saved(false);
    });
    app->on_browse_terminal([this] { std::wstring path; if (hooks.pick_executable(path)) app->set_terminal_executable(Win32Utils::to_utf8(path).c_str()); });
    app->on_save_terminal([this] {
        auto candidate = config;
        candidate.terminal_executable = Win32Utils::to_wstring(str(app->get_terminal_executable()));
        candidate.terminal_arguments = Win32Utils::to_wstring(str(app->get_terminal_arguments()));
        if (hooks.save(std::move(candidate))) {
            app->set_custom_terminal_saved(!config.terminal_executable.empty());
        }
    });
    app->on_reset_terminal([this] {
        auto candidate = config; candidate.terminal_executable.clear(); candidate.terminal_arguments.clear();
        if (!hooks.save(std::move(candidate))) return;
        app->set_terminal_executable(""); app->set_terminal_arguments("");
        app->set_custom_terminal_saved(false);
    });
}
