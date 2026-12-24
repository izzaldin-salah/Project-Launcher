#include "config.hpp"
#include "win32_utils.hpp"
#include <nlohmann/json.hpp>
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <fstream>
#include <atomic>

using json = nlohmann::json;

namespace {
std::filesystem::path known_folder(REFKNOWNFOLDERID id) {
    PWSTR value = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &value))) return {};
    std::filesystem::path result(value);
    CoTaskMemFree(value);
    return result;
}
void read_paths(const json& j, const char* key, std::vector<std::wstring>& paths) {
    if (!j.contains(key) || !j[key].is_array()) return;
    for (const auto& value : j[key]) {
        if (!value.is_string()) continue;
        auto path = Win32Utils::normalize_path(Win32Utils::to_wstring(value.get<std::string>()));
        if (!path.empty() && std::none_of(paths.begin(), paths.end(), [&](const auto& p) {
                return Win32Utils::same_path(p, path);
            })) paths.push_back(std::move(path));
    }
}
}
std::filesystem::path LauncherConfig::get_config_dir() {
    auto dir = known_folder(FOLDERID_LocalAppData);
    if (dir.empty()) {
        if (const auto value = _wgetenv(L"LOCALAPPDATA")) dir = value;
        else dir = std::filesystem::temp_directory_path();
    }
    return dir / "ProjectLauncher";
}
std::filesystem::path LauncherConfig::get_config_file_path() {
    return get_config_dir() / "settings.json";
}
LauncherConfig LauncherConfig::load(const std::filesystem::path& file) {
    LauncherConfig config;
    config.settings_file = file;
    auto documents = known_folder(FOLDERID_Documents);
    if (documents.empty()) {
        if (const auto profile = _wgetenv(L"USERPROFILE")) documents = std::filesystem::path(profile) / "Documents";
    }
    config.projects_root = (documents / "PROJECTS").wstring();
    try {
        std::ifstream stream(file.empty() ? get_config_file_path() : file);
        if (!stream) return config;
        const auto j = json::parse(stream);
        if (!j.is_object()) return config;
        auto string_value = [&](const char* key, const std::string& fallback = "") {
            return j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : fallback;
        };
        auto root = Win32Utils::to_wstring(string_value("projects_root"));
        if (!root.empty()) config.projects_root = Win32Utils::normalize_path(root);
        config.default_ide = string_value("default_ide", config.default_ide);
        if (config.default_ide == "Antigravity") config.default_ide = "Antigravity IDE";
        config.custom_ide_path = Win32Utils::to_wstring(string_value("custom_ide_path"));
        config.custom_ide_args = Win32Utils::to_wstring(string_value("custom_ide_args"));
        config.view_mode = string_value("view_mode") == "list" ? "list" : "grid";
        {
            const auto sm = string_value("sort_mode");
            config.sort_mode = (sm == "recent" || sm == "dirty") ? sm : "name";
        }
        auto boolean = [&](const char* key, bool fallback) {
            return j.contains(key) && j[key].is_boolean() ? j[key].get<bool>() : fallback;
        };
        config.startup = boolean("startup", config.startup);
        config.global_shortcut = boolean("global_shortcut", config.global_shortcut);
        {
            const auto raw_shortcut = string_value("global_shortcut_keys");
            Win32Utils::GlobalHotkey parsed;
            if (!raw_shortcut.empty() && Win32Utils::parse_global_hotkey(raw_shortcut, parsed)) {
                config.global_shortcut_keys = parsed.canonical;
            }
        }
        config.minimize_to_tray = boolean("minimize_to_tray", config.minimize_to_tray);
        config.animations_enabled = boolean("animations_enabled", config.animations_enabled);
        const bool has_legacy_icon_color = j.contains("colored_stack_icons") && j["colored_stack_icons"].is_boolean();
        const bool legacy_icon_color = has_legacy_icon_color ? j["colored_stack_icons"].get<bool>() : false;
        config.colored_sidebar_icons = boolean("colored_sidebar_icons", has_legacy_icon_color ? legacy_icon_color : false);
        config.colored_project_icons = boolean("colored_project_icons", has_legacy_icon_color ? legacy_icon_color : true);
        config.auto_check_updates = boolean("auto_check_updates", config.auto_check_updates);
        if (j.contains("last_update_check") && j["last_update_check"].is_number_integer()) {
            config.last_update_check = std::max<std::int64_t>(0, j["last_update_check"].get<std::int64_t>());
        }
        config.onboarding_completed = boolean("onboarding_completed", true);
        config.terminal_shell = string_value("terminal_shell") == "cmd" ? "cmd" : "powershell";
        config.terminal_executable = Win32Utils::to_wstring(string_value("terminal_executable"));
        config.terminal_arguments = Win32Utils::to_wstring(string_value("terminal_arguments"));
        if (j.contains("project_icons") && j["project_icons"].is_object()) {
            for (const auto& [key, value] : j["project_icons"].items()) {
                if (!value.is_string()) continue;
                const auto path = Win32Utils::normalize_path(Win32Utils::to_wstring(key));
                if (!path.empty()) config.project_icons[path] = Win32Utils::to_wstring(value.get<std::string>());
            }
        }
        if (j.contains("project_presets") && j["project_presets"].is_object()) {
            for (const auto& [key, value] : j["project_presets"].items()) {
                if (!value.is_object()) continue;
                const auto path = Win32Utils::normalize_path(Win32Utils::to_wstring(key));
                if (path.empty()) continue;
                CustomPresetIcon preset{
                    value.contains("icon") && value["icon"].is_string() ? value["icon"].get<std::string>() : "folder",
                    value.contains("color") && value["color"].is_string() ? value["color"].get<std::string>() : "#1A2423"
                };
                config.project_presets[path] = std::move(preset);
            }
        }
        if (j.contains("project_editors") && j["project_editors"].is_object()) {
            for (const auto& [key, value] : j["project_editors"].items()) {
                if (!value.is_string()) continue;
                const auto path = Win32Utils::normalize_path(Win32Utils::to_wstring(key));
                std::string ed = value.get<std::string>();
                if (ed == "Antigravity") ed = "Antigravity IDE";
                if (!path.empty() && !ed.empty()) config.project_editors[path] = std::move(ed);
            }
        }
        if (j.contains("project_links") && j["project_links"].is_object()) {
            for (const auto& [key, values] : j["project_links"].items()) {
                if (!values.is_array()) continue;
                const auto path = Win32Utils::normalize_path(Win32Utils::to_wstring(key));
                if (path.empty()) continue;
                auto& links = config.project_links[path];
                for (const auto& value : values) {
                    if (!value.is_object() || links.size() >= 8) continue;
                    std::string label = value.contains("label") && value["label"].is_string() ? value["label"].get<std::string>() : "";
                    std::string url = value.contains("url") && value["url"].is_string() ? value["url"].get<std::string>() : "";
                    if (url.empty() || url.size() > 2048) continue;
                    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) continue;
                    if (label.empty()) label = "Link";
                    if (label.size() > 64) label.resize(64);
                    links.push_back({ std::move(label), std::move(url) });
                }
                if (links.empty()) config.project_links.erase(path);
            }
        }
        if (j.contains("project_actions") && j["project_actions"].is_object()) {
            for (const auto& [key, values] : j["project_actions"].items()) {
                if (!values.is_array()) continue;
                const auto path = Win32Utils::normalize_path(Win32Utils::to_wstring(key));
                if (path.empty()) continue;
                auto& actions = config.project_actions[path];
                for (const auto& value : values) {
                    if (!value.is_object() || actions.size() >= 64) continue;
                    auto str = [&](const char* field) { return value.contains(field) && value[field].is_string()
                        ? value[field].get<std::string>() : std::string{}; };
                    QuickAction action{str("id"), str("name"), Win32Utils::to_wstring(str("command")),
                        Win32Utils::to_wstring(str("working_directory")), true, true, str("manual_url")};
                    if (value.contains("managed") && value["managed"].is_boolean()) action.managed = value["managed"].get<bool>();
                    if (value.contains("server") && value["server"].is_boolean()) action.server = value["server"].get<bool>();
                    if (action.valid() && std::none_of(actions.begin(), actions.end(), [&](const auto& a) { return a.id == action.id; }))
                        actions.push_back(std::move(action));
                }
            }
        }
        if (j.contains("nicknames") && j["nicknames"].is_object()) {
            for (const auto& [key, value] : j["nicknames"].items()) {
                if (value.is_string()) {
                    auto path = Win32Utils::normalize_path(Win32Utils::to_wstring(key));
                    if (!path.empty()) config.nicknames[path] = Win32Utils::to_wstring(value.get<std::string>());
                }
            }
        }
        read_paths(j, "working_now", config.working_now);
        read_paths(j, "recent_projects", config.recent_projects);
        read_paths(j, "added_projects", config.added_projects);
        if (config.recent_projects.size() > 20) config.recent_projects.resize(20);
        if (j.contains("custom_editors") && j["custom_editors"].is_array()) {
            for (const auto& editor : j["custom_editors"]) {
                if (!editor.is_object() || !editor.contains("name") || !editor["name"].is_string()
                    || !editor.contains("executable") || !editor["executable"].is_string()) continue;
                CustomEditor item { editor["name"].get<std::string>(),
                    Win32Utils::to_wstring(editor["executable"].get<std::string>()), L"" };
                if (editor.contains("arguments") && editor["arguments"].is_string())
                    item.arguments = Win32Utils::to_wstring(editor["arguments"].get<std::string>());
                if (!item.name.empty() && !item.executable.empty()) config.custom_editors.push_back(std::move(item));
            }
        }
        if (config.custom_editors.empty() && !config.custom_ide_path.empty()) {
            const bool builtin = config.default_ide == "Visual Studio Code"
                || config.default_ide == "Antigravity IDE" || config.default_ide == "Cursor"
                || config.default_ide == "Zed" || config.default_ide == "System default";
            config.custom_editors.push_back({builtin ? "Custom editor" : config.default_ide,
                config.custom_ide_path, config.custom_ide_args});
        }
    } catch (...) {
        // Missing, inaccessible or malformed settings leave a usable default profile.
    }
    return config;
}
std::string LauncherConfig::dump_json() const {
    json j = {{"projects_root", Win32Utils::to_utf8(projects_root)}, {"default_ide", default_ide},
        {"custom_ide_path", Win32Utils::to_utf8(custom_ide_path)}, {"custom_ide_args", Win32Utils::to_utf8(custom_ide_args)},
        {"view_mode", view_mode}, {"sort_mode", sort_mode}, {"startup", startup}, {"global_shortcut", global_shortcut},
        {"global_shortcut_keys", global_shortcut_keys},
        {"minimize_to_tray", minimize_to_tray}, {"animations_enabled", animations_enabled},
        {"colored_sidebar_icons", colored_sidebar_icons}, {"colored_project_icons", colored_project_icons},
        {"auto_check_updates", auto_check_updates}, {"last_update_check", last_update_check},
        {"onboarding_completed", onboarding_completed},
        {"terminal_shell", terminal_shell},
        {"terminal_executable", Win32Utils::to_utf8(terminal_executable)},
        {"terminal_arguments", Win32Utils::to_utf8(terminal_arguments)}};
    j["project_icons"] = json::object();
    for (const auto& [path, icon] : project_icons) j["project_icons"][Win32Utils::to_utf8(path)] = Win32Utils::to_utf8(icon);
    j["project_presets"] = json::object();
    for (const auto& [path, preset] : project_presets) {
        j["project_presets"][Win32Utils::to_utf8(path)] = {{"icon", preset.icon}, {"color", preset.color}};
    }
    j["project_editors"] = json::object();
    for (const auto& [path, ed] : project_editors) {
        if (!ed.empty()) j["project_editors"][Win32Utils::to_utf8(path)] = ed;
    }
    j["project_links"] = json::object();
    for (const auto& [path, links] : project_links) {
        if (links.empty()) continue;
        auto& arr = j["project_links"][Win32Utils::to_utf8(path)];
        arr = json::array();
        for (const auto& l : links) {
            if (l.url.empty()) continue;
            arr.push_back({{"label", l.label.empty() ? "Link" : l.label}, {"url", l.url}});
        }
    }
    j["project_actions"] = json::object();
    for (const auto& [path, actions] : project_actions) {
        auto& values = j["project_actions"][Win32Utils::to_utf8(path)];
        values = json::array();
        if (actions.size() > 64) return {};
        for (const auto& action : actions) {
            if (!action.valid()) return {};
            values.push_back({{"id", action.id}, {"name", action.name}, {"command", Win32Utils::to_utf8(action.command)},
                {"working_directory", Win32Utils::to_utf8(action.working_directory)}, {"managed", action.managed},
                {"server", action.server}, {"manual_url", action.manual_url}});
        }
    }
    j["nicknames"] = json::object();
    for (const auto& [path, name] : nicknames) j["nicknames"][Win32Utils::to_utf8(path)] = Win32Utils::to_utf8(name);
    auto write_paths = [&](const char* key, const auto& paths) {
        j[key] = json::array();
        for (const auto& path : paths) j[key].push_back(Win32Utils::to_utf8(path));
    };
    write_paths("working_now", working_now);
    write_paths("recent_projects", recent_projects);
    write_paths("added_projects", added_projects);
    j["custom_editors"] = json::array();
    for (const auto& editor : custom_editors) j["custom_editors"].push_back({{"name", editor.name},
        {"executable", Win32Utils::to_utf8(editor.executable)}, {"arguments", Win32Utils::to_utf8(editor.arguments)}});
    return j.dump(2);
}
bool LauncherConfig::save() const {
    std::filesystem::path temporary;
    try {
        const auto destination = settings_file.empty() ? get_config_file_path() : settings_file;
        std::error_code ec;
        if (!destination.parent_path().empty()) std::filesystem::create_directories(destination.parent_path(), ec);
        if (ec) return false;
        const auto bytes = dump_json();
        if (bytes.empty()) return false;
        temporary = destination;
        static std::atomic<unsigned long> sequence{0};
        temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-"
            + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(sequence.fetch_add(1));
        HANDLE output = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (output == INVALID_HANDLE_VALUE) return false;
        DWORD written = 0;
        const bool saved = WriteFile(output, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
            && written == bytes.size() && FlushFileBuffers(output);
        CloseHandle(output);
        if (saved) {
            // Sync/antivirus readers can briefly deny delete sharing on settings.
            // Retry only transient replacement conflicts, for at most 150ms.
            for (int attempt = 0; attempt < 5; ++attempt) {
                if (MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
                const auto error = GetLastError();
                if (attempt == 4 || (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION
                    && error != ERROR_ACCESS_DENIED)) break;
                Sleep(10u << attempt);
            }
        }
        DeleteFileW(temporary.c_str());
    } catch (...) {
        if (!temporary.empty()) DeleteFileW(temporary.c_str());
    }
    return false;
}
bool LauncherConfig::is_working_now(const std::wstring& path) const {
    return std::any_of(working_now.begin(), working_now.end(), [&](const auto& p) { return Win32Utils::same_path(p, path); });
}
bool LauncherConfig::set_working_now(const std::wstring& path, bool pin) {
    const auto previous = working_now;
    if (pin && !is_working_now(path)) working_now.push_back(Win32Utils::normalize_path(path));
    if (!pin) std::erase_if(working_now, [&](const auto& p) { return Win32Utils::same_path(p, path); });
    if (save()) return true;
    working_now = previous;
    return false;
}
std::wstring LauncherConfig::get_nickname(const std::wstring& path) const {
    for (const auto& [key, value] : nicknames) if (Win32Utils::same_path(key, path)) return value;
    return {};
}
bool LauncherConfig::set_nickname(const std::wstring& path, const std::wstring& nickname) {
    const auto previous = nicknames;
    std::erase_if(nicknames, [&](const auto& entry) { return Win32Utils::same_path(entry.first, path); });
    if (!nickname.empty()) nicknames[Win32Utils::normalize_path(path)] = nickname;
    if (save()) return true;
    nicknames = previous;
    return false;
}
bool LauncherConfig::set_project_preset(const std::wstring& path, const CustomPresetIcon& preset, bool clear) {
    const auto previous = project_presets;
    std::erase_if(project_presets, [&](const auto& entry) { return Win32Utils::same_path(entry.first, path); });
    if (!clear && !preset.icon.empty()) project_presets[Win32Utils::normalize_path(path)] = preset;
    if (save()) return true;
    project_presets = previous;
    return false;
}
std::string LauncherConfig::get_project_editor(const std::wstring& path) const {
    for (const auto& [key, value] : project_editors) if (Win32Utils::same_path(key, path)) return value;
    return {};
}
bool LauncherConfig::set_project_editor(const std::wstring& path, const std::string& editor) {
    const auto previous = project_editors;
    std::erase_if(project_editors, [&](const auto& entry) { return Win32Utils::same_path(entry.first, path); });
    if (!editor.empty()) project_editors[Win32Utils::normalize_path(path)] = editor;
    if (save()) return true;
    project_editors = previous;
    return false;
}
std::vector<ProjectLink> LauncherConfig::get_project_links(const std::wstring& path) const {
    for (const auto& [key, value] : project_links) if (Win32Utils::same_path(key, path)) return value;
    return {};
}
bool LauncherConfig::set_project_links(const std::wstring& path, const std::vector<ProjectLink>& links) {
    const auto previous = project_links;
    std::erase_if(project_links, [&](const auto& entry) { return Win32Utils::same_path(entry.first, path); });
    std::vector<ProjectLink> clean;
    for (const auto& l : links) {
        if (clean.size() >= 8) break;
        if (l.url.empty() || l.url.size() > 2048) continue;
        if (l.url.rfind("http://", 0) != 0 && l.url.rfind("https://", 0) != 0) continue;
        std::string lbl = l.label.empty() ? "Link" : l.label;
        if (lbl.size() > 64) lbl.resize(64);
        clean.push_back({ std::move(lbl), l.url });
    }
    if (!clean.empty()) project_links[Win32Utils::normalize_path(path)] = std::move(clean);
    if (save()) return true;
    project_links = previous;
    return false;
}
bool LauncherConfig::remove_added_project(const std::wstring& path) {
    const auto previous = added_projects;
    std::erase_if(added_projects, [&](const auto& entry) { return Win32Utils::same_path(entry, path); });
    if (save()) return true;
    added_projects = previous;
    return false;
}
bool LauncherConfig::add_recent(const std::wstring& path) {
    const auto previous = recent_projects;
    std::erase_if(recent_projects, [&](const auto& p) { return Win32Utils::same_path(p, path); });
    recent_projects.insert(recent_projects.begin(), Win32Utils::normalize_path(path));
    if (recent_projects.size() > 20) recent_projects.resize(20);
    if (save()) return true;
    recent_projects = previous;
    return false;
}

bool QuickAction::valid() const {
    const auto wide_name = Win32Utils::to_wstring(name);
    return !id.empty() && id.size() <= 64 && std::all_of(id.begin(), id.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    }) && !wide_name.empty() && wide_name.size() <= 200 && name.find('\0') == std::string::npos
        && name.find_first_not_of(" \t\r\n") != std::string::npos
        && command.size() <= 16000 && command.find_first_not_of(L" \t\r\n") != std::wstring::npos
        && command.find(L'\0') == std::wstring::npos && working_directory.size() <= 32700
        && working_directory.find(L'\0') == std::wstring::npos && manual_url.size() <= 2048;
}
