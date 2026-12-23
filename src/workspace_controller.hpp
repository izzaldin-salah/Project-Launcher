#pragma once
#include "app_window.h"
#include "project_manager.hpp"
#include "process_manager.hpp"
#include "terminal_launcher.hpp"
#include "git_status.hpp"
#include "project_icons.hpp"
#include <atomic>
#include <set>

// UI orchestration for the expansion. Core services have no Slint callbacks;
// all their results cross this guarded/coalesced event-loop boundary.
class WorkspaceController {
public:
    struct Hooks {
        std::function<bool(LauncherConfig)> save;
        std::function<void(std::string, bool)> toast;
        std::function<int(std::string, std::string, bool, bool)> toast_rich;
        std::function<int(std::string, std::string, bool)> toast_loading;
        std::function<void(int, std::string, std::string, bool, bool, bool)> morph_toast;
        std::function<void(std::string, std::string, std::string, std::function<void()>)> toast_action;
        std::function<void(std::string, std::string)> event;
        std::function<void(std::string, std::string, std::string, std::string, bool,
                           std::string, std::function<void()>,
                           std::string, std::function<void()>)> notify_inbox;
        std::function<void(std::string)> remove_inbox;
        std::function<void()> refresh;
        std::function<bool(std::wstring&)> pick_folder, pick_executable, pick_image;
        std::function<bool(const std::wstring&)> copy, open_url;
    };
    WorkspaceController(slint::ComponentHandle<AppWindow>, LauncherConfig&, ProjectManager&, Hooks, std::wstring signal_helper = {});
    ~WorkspaceController();
    void fill(ProjectData&, const ProjectItem&);
    void refresh_running_processes();
    void refresh_git_all();
    void projects_changed();
    void interact(const std::wstring& path);
    void refresh_customize_image(const std::wstring& path);
    void open_workspace(const std::wstring&, bool open_drawer = true);
    void open_project_action(const std::wstring& path, const std::string& action_id);
    void restart_project_action(const std::wstring& path, const std::string& action_id);
    void reset_icon_for(const std::wstring&);
private:
    slint::ComponentHandle<AppWindow> app;
    LauncherConfig& config;
    ProjectManager& projects;
    Hooks hooks;
    std::shared_ptr<std::atomic_bool> alive = std::make_shared<std::atomic_bool>(true);
    std::shared_ptr<std::atomic_bool> update_pending = std::make_shared<std::atomic_bool>(false);
    std::shared_ptr<std::atomic_bool> metadata_dirty = std::make_shared<std::atomic_bool>(false);
    slint::Timer update_timer;
    std::unique_ptr<ProcessManager> processes;
    std::unique_ptr<TerminalLauncher> terminals;
    std::unique_ptr<GitStatusService> git;
    std::unique_ptr<ProjectIconManager> icons;
    std::map<std::wstring, slint::Image> image_cache;
    std::set<std::wstring> failed_icons, git_requested;
    std::map<std::wstring, GitStatus> git_view;
    std::mutex pending_git_mutex;
    std::map<std::wstring, GitStatus> pending_git;
    std::map<std::string, ActionSnapshot> terminal_states;
    std::map<std::string, std::wstring> run_projects;
    std::map<std::string, std::pair<ActionState, DWORD>> observed;
    struct PendingServerToast {
        int toast_id = 0;
        std::string label;
        std::chrono::steady_clock::time_point started_at{};
    };
    slint::Timer server_toast_timer;
    std::map<std::string, std::string> card_states;
    std::map<std::string, PendingServerToast> server_start_toasts;
    std::map<std::wstring, uint64_t> icon_generations;
    std::map<std::wstring, std::filesystem::path> repo_icons_cache;
    std::map<std::string, std::string> notified_server_urls;
    std::set<std::string> notified_server_failures;
    std::set<std::string> stopping_actions;
    std::map<std::string, size_t> cleared_output_offsets;
    mutable std::map<std::wstring, std::vector<QuickAction>> detected_actions_cache;
    std::vector<LocalUrl> selected_urls;
    void schedule_update(bool metadata_changed = true);
    void update();
    void check_server_toast(const std::string& id, const ActionSnapshot& snapshot);
    void sync_server_inbox(const std::string& action_key, const std::wstring& path, const ActionSnapshot& snapshot);
    void wire();
    void refresh_panel(bool force = false);
    void select_action(const std::string& id);
    void launch_terminal(const std::wstring&, const QuickAction* action = nullptr);
    void run_action(const std::wstring&, const std::string&);
    void stop_action(const std::wstring&, const std::string&);
    void edit_action(const std::string&);
    void save_action();
    void delete_action(const std::string&);
    void change_icon_for(const std::wstring&);
    void remove_unused_icon(const std::wstring&);
    std::vector<ToolChipData> build_tool_chips(const ProjectItem& project) const;
    slint::Image resolve_project_icon(const std::wstring& path, bool& has_icon, std::string& icon_source);
    std::wstring project_path() const;
    std::vector<QuickAction> all_actions(const std::wstring&) const;
    std::vector<QuickAction> detect_project_scripts(const std::wstring&) const;
    static const QuickAction* primary_action(const std::vector<QuickAction>& list);
    const QuickAction* find_action(const std::wstring&, const std::string&, bool* is_detected = nullptr) const;
    ActionSnapshot state(const std::wstring&, const QuickAction&, bool include_output = false) const;
    GitStatus git_status(const std::wstring&);
    static std::string key(const std::wstring&, const std::string&);
    static std::string status_label(const ActionSnapshot&, bool managed);
    slint::Image icon_image(const std::wstring&, bool& available);
};
