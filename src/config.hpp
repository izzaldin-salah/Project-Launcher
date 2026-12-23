#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
#include <filesystem>
#include <memory>

struct CustomEditor {
    std::string name;
    std::wstring executable;
    std::wstring arguments;
};

struct CustomPresetIcon {
    std::string icon;
    std::string color;
};

struct ProjectLink {
    std::string label;
    std::string url;
};

struct QuickAction {
    std::string id;
    std::string name;
    std::wstring command;
    std::wstring working_directory; // Empty means the project directory.
    bool managed = true;
    bool server = true;
    std::string manual_url;
    bool valid() const;
};

struct LauncherConfig {
    // Optional explicit file for isolated tests/portable profiles. Never serialized.
    std::filesystem::path settings_file;
    std::wstring projects_root;
    std::string default_ide = "Visual Studio Code";
    std::wstring custom_ide_path;
    std::wstring custom_ide_args;
    std::vector<CustomEditor> custom_editors;
    std::vector<std::wstring> added_projects;
    std::unordered_map<std::wstring, std::wstring> nicknames; // normalized_path -> nickname
    std::vector<std::wstring> working_now;                    // list of normalized paths
    std::vector<std::wstring> recent_projects;                // list of normalized paths
    std::string view_mode = "grid";                           // "grid" or "list"
    std::string sort_mode = "name";                           // "recent", "name", or "dirty"
    bool startup = false;
    bool global_shortcut = true;
    std::string global_shortcut_keys = "Ctrl+Shift+P";
    bool minimize_to_tray = true;
    bool animations_enabled = true;
    bool colored_sidebar_icons = false;
    bool colored_project_icons = false;
    bool auto_check_updates = true;
    std::int64_t last_update_check = 0;
    bool onboarding_completed = false;
    std::string terminal_shell = "powershell"; // "powershell" or "cmd"
    std::wstring terminal_executable;
    std::wstring terminal_arguments;
    std::unordered_map<std::wstring, std::wstring> project_icons;
    std::unordered_map<std::wstring, CustomPresetIcon> project_presets;
    std::unordered_map<std::wstring, std::string> project_editors; // normalized_path -> editor name (empty = global default)
    std::unordered_map<std::wstring, std::vector<ProjectLink>> project_links; // normalized_path -> custom bookmarks
    std::unordered_map<std::wstring, std::vector<QuickAction>> project_actions;

    // Helper functions
    static std::filesystem::path get_config_dir();
    static std::filesystem::path get_config_file_path();
    static LauncherConfig load(const std::filesystem::path& file = {});
    std::string dump_json() const;
    bool save() const;

    // Project state helpers
    bool is_working_now(const std::wstring& path) const;
    bool set_working_now(const std::wstring& path, bool pin);
    std::wstring get_nickname(const std::wstring& path) const;
    bool set_nickname(const std::wstring& path, const std::wstring& nickname);
    bool set_project_preset(const std::wstring& path, const CustomPresetIcon& preset, bool clear = false);
    std::string get_project_editor(const std::wstring& path) const;
    bool set_project_editor(const std::wstring& path, const std::string& editor);
    std::vector<ProjectLink> get_project_links(const std::wstring& path) const;
    bool set_project_links(const std::wstring& path, const std::vector<ProjectLink>& links);
    bool remove_added_project(const std::wstring& path);
    bool add_recent(const std::wstring& path);
};
