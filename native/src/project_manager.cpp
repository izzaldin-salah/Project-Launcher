#include "project_manager.hpp"
#include "win32_utils.hpp"
#include <fstream>
#include <algorithm>
#include <cctype>

namespace {
    const std::vector<std::string> PALETTE = {
        "#7c6cf2", "#1ba78a", "#e68b42", "#3f9f79",
        "#3f8bd8", "#d5678b", "#9b65ce", "#e05638",
        "#2a9d8f", "#d97706", "#2563eb", "#7c3aed"
    };

    size_t hash_str(const std::string& str) {
        size_t h = 5381;
        for (char c : str) h = ((h << 5) + h) + static_cast<unsigned char>(c);
        return h;
    }
}

ProjectManager::ProjectManager(LauncherConfig& cfg, bool scan_immediately) : config(cfg) {
    if (scan_immediately) scan_projects();
}

void ProjectManager::scan_projects() {
    projects.clear();
    last_error.clear();
    next_id = 1;

    std::filesystem::path root_path(config.projects_root);
    std::error_code ec;
    auto add_project = [&](const std::filesystem::path& p) {
        if (!std::filesystem::is_directory(p, ec)) return;
        std::wstring folder_wname = p.filename().wstring();
        if (folder_wname.empty()) folder_wname = p.root_name().wstring();

        ProjectItem item;
        item.id = next_id++;
        item.folder = Win32Utils::to_utf8(folder_wname);
        const auto canonical = std::filesystem::weakly_canonical(p, ec);
        item.wpath = Win32Utils::normalize_path(ec ? p.wstring() : canonical.wstring());
        if (std::any_of(projects.begin(), projects.end(), [&](const auto& existing) {
            return Win32Utils::same_path(existing.wpath, item.wpath);
        })) return;
        item.path = Win32Utils::to_utf8(item.wpath);

        // Nickname check
        std::wstring nick = config.get_nickname(item.wpath);
        if (!nick.empty()) {
            item.name = Win32Utils::to_utf8(nick);
        } else {
            item.name = item.folder;
        }

        // Pinned check
        item.pinned = config.is_working_now(item.wpath);

        // Last write time
        item.last_write_time = std::filesystem::last_write_time(p, ec);
        item.updated = ec ? "Unavailable" : determine_relative_time(item.last_write_time);

        // Analyze tech type, badge tag, color, initial
        analyze_project(item, p);

        projects.push_back(std::move(item));
    };
    std::filesystem::directory_iterator entries(root_path, ec), end;
    if (ec) last_error = "Projects directory is missing or inaccessible. Choose another folder or refresh.";
    while (entries != end) {
        add_project(entries->path());
        entries.increment(ec);
        if (ec) { last_error = "Some folders could not be read. Refresh to retry."; break; }
    }
    for (const auto& path : config.added_projects) add_project(std::filesystem::path(path));

    // Sort: pinned first, then alphabetical by name
    std::sort(projects.begin(), projects.end(), [](const ProjectItem& a, const ProjectItem& b) {
        if (a.pinned != b.pinned) return a.pinned > b.pinned;
        return a.name < b.name;
    });
}

void ProjectManager::replace_projects(std::vector<ProjectItem> items) {
    projects = std::move(items);
    for (auto& item : projects) {
        const auto nick = config.get_nickname(item.wpath);
        item.name = nick.empty() ? item.folder : Win32Utils::to_utf8(nick);
        item.initial = Win32Utils::first_character(item.name);
        item.pinned = config.is_working_now(item.wpath);
    }
}

void ProjectManager::analyze_project(ProjectItem& item, const std::filesystem::path& dir_path) {
    std::error_code ec;

    // Initial
    item.initial = Win32Utils::first_character(item.name);

    // Color
    size_t idx = hash_str(item.folder) % PALETTE.size();
    item.color = PALETTE[idx];

    // Default tag and type
    item.type = "Folder";
    item.tag = "DIR";

    // Check project markers
    if (std::filesystem::exists(dir_path / "package.json", ec)) {
        item.type = "Node.js";
        item.tag = "JS";

        if (std::filesystem::exists(dir_path / "tsconfig.json", ec)) {
            item.tag = "TS";
        }

        // Scan package.json for known frameworks
        std::ifstream f(dir_path / "package.json");
        if (f.is_open()) {
            std::string content(128 * 1024, '\0');
            f.read(content.data(), static_cast<std::streamsize>(content.size()));
            content.resize(static_cast<size_t>(f.gcount()));
            if (content.find("\"next\"") != std::string::npos) item.type = "Next.js";
            else if (content.find("\"react-native\"") != std::string::npos) item.type = "React Native";
            else if (content.find("\"react\"") != std::string::npos) item.type = "React";
            else if (content.find("\"vue\"") != std::string::npos) { item.type = "Vue"; item.tag = "V"; }
            else if (content.find("\"astro\"") != std::string::npos) { item.type = "Astro"; item.tag = "MD"; }
            else if (content.find("\"@angular") != std::string::npos) { item.type = "Angular"; item.tag = "NG"; }
            else if (content.find("\"vite\"") != std::string::npos) item.type = "Vite";
            else if (content.find("\"electron\"") != std::string::npos) item.type = "Electron";
        }
    } else if (std::filesystem::exists(dir_path / "CMakeLists.txt", ec)) {
        item.type = "C++";
        item.tag = "C++";
    } else if (std::filesystem::exists(dir_path / "Cargo.toml", ec)) {
        item.type = "Rust";
        item.tag = "RS";
    } else if (std::filesystem::exists(dir_path / "go.mod", ec)) {
        item.type = "Go";
        item.tag = "GO";
    } else if (std::filesystem::exists(dir_path / "requirements.txt", ec) ||
               std::filesystem::exists(dir_path / "pyproject.toml", ec)) {
        item.type = "Python";
        item.tag = "PY";
    } else if (std::filesystem::exists(dir_path / "pubspec.yaml", ec)) {
        item.type = "Flutter";
        item.tag = "Dart";
    }
}

std::string ProjectManager::determine_relative_time(std::filesystem::file_time_type ftime) {
    try {
        auto now = std::chrono::file_clock::now();
        auto diff = std::chrono::duration_cast<std::chrono::seconds>(now - ftime).count();

        if (diff < 60) return "Just now";
        if (diff < 3600) {
            long long mins = diff / 60;
            return std::to_string(mins) + (mins == 1 ? " min ago" : " mins ago");
        }
        if (diff < 86400) {
            long long hours = diff / 3600;
            return std::to_string(hours) + (hours == 1 ? " hour ago" : " hours ago");
        }
        if (diff < 172800) return "Yesterday";
        if (diff < 604800) {
            long long days = diff / 86400;
            return std::to_string(days) + " days ago";
        }
        if (diff < 2419200) {
            long long weeks = diff / 604800;
            return std::to_string(weeks) + (weeks == 1 ? " week ago" : " weeks ago");
        }
        long long months = diff / 2592000;
        return std::to_string(months) + (months <= 1 ? " month ago" : " months ago");
    } catch (...) {
        return "Recently";
    }
}

std::vector<ProjectItem> ProjectManager::filter(const std::string& query, const std::string& section) const {
    std::string q = query;
    const auto first = q.find_first_not_of(" \t\r\n"), last = q.find_last_not_of(" \t\r\n");
    q = first == std::string::npos ? "" : q.substr(first, last - first + 1);
    std::vector<ProjectItem> result;

    for (const auto& item : projects) {
        // Section check
        if (section == "pinned" && !item.pinned) continue;
        if (section == "recent") {
            // Check if in config.recent_projects
            bool is_recent = false;
            for (const auto& rp : config.recent_projects) {
                if (Win32Utils::same_path(rp, item.wpath)) {
                    is_recent = true;
                    break;
                }
            }
            if (!is_recent) continue;
        }

        // Search query check
        if (!q.empty()) {
            if (!Win32Utils::contains_ignore_case(item.name, q)
                && !Win32Utils::contains_ignore_case(item.folder, q)
                && !Win32Utils::contains_ignore_case(item.type, q)) {
                continue;
            }
        }

        result.push_back(item);
    }

    if (section == "recent") {
        auto rank = [&](const ProjectItem& item) {
            return std::find_if(config.recent_projects.begin(), config.recent_projects.end(), [&](const auto& p) {
                return Win32Utils::same_path(p, item.wpath);
            }) - config.recent_projects.begin();
        };
        std::stable_sort(result.begin(), result.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
    } else {
        std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    }
    return result;
}

bool ProjectManager::toggle_pin(const std::string& path_utf8) {
    last_error.clear();
    std::wstring wpath = Win32Utils::to_wstring(path_utf8);
    for (auto& item : projects) {
        if (_wcsicmp(item.wpath.c_str(), wpath.c_str()) == 0) {
            if (!config.set_working_now(item.wpath, !item.pinned)) {
                last_error = "Could not save the pinned project.";
                return item.pinned;
            }
            item.pinned = !item.pinned;
            return item.pinned;
        }
    }
    return false;
}

bool ProjectManager::set_nickname(const std::string& path_utf8, const std::string& nickname_utf8) {
    std::wstring wpath = Win32Utils::to_wstring(path_utf8);
    std::wstring wnick = Win32Utils::to_wstring(nickname_utf8);
    if (!config.set_nickname(wpath, wnick)) return false;

    for (auto& item : projects) {
        if (_wcsicmp(item.wpath.c_str(), wpath.c_str()) == 0) {
            item.name = nickname_utf8.empty() ? item.folder : nickname_utf8;
            if (!item.name.empty()) {
                item.initial = Win32Utils::first_character(item.name);
            }
            break;
        }
    }
    return true;
}

std::string ProjectManager::get_nickname(const std::string& path_utf8) const {
    std::wstring wpath = Win32Utils::to_wstring(path_utf8);
    return Win32Utils::to_utf8(config.get_nickname(wpath));
}

bool ProjectManager::record_launch(const std::string& path_utf8) {
    std::wstring wpath = Win32Utils::to_wstring(path_utf8);
    return config.add_recent(wpath);
}

size_t ProjectManager::get_pinned_count() const {
    size_t count = 0;
    for (const auto& item : projects) {
        if (item.pinned) count++;
    }
    return count;
}
