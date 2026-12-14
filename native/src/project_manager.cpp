#include "project_manager.hpp"
#include "win32_utils.hpp"
#include <nlohmann/json.hpp>
#include <windows.h>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <cwctype>

namespace {
std::string stack_color_for(const std::string& stack, size_t hash_val) {
    if (stack == "React") return "#2563EB";
    if (stack == "Next.js") return "#1A1D1F";
    if (stack == "Rust") return "#D97706";
    if (stack == "Go") return "#0891B2";
    if (stack == "Python") return "#16A34A";
    if (stack == "C++") return "#7C3AED";
    if (stack == "Flutter") return "#0284C7";
    if (stack == "TypeScript") return "#3B82F6";
    if (stack == "Node.js") return "#15803D";
    if (stack == "Vue") return "#3F9F79";
    if (stack == "Astro") return "#D5678B";
    if (stack == "Angular") return "#DC2626";
    if (stack == "Svelte") return "#EA580C";
    if (stack == "Vite") return "#7C3AED";
    if (stack == "Electron") return "#0891B2";
    if (stack == "JavaScript") return "#CA8A04";
    if (stack == "Dart") return "#0284C7";
    if (stack == "Java") return "#EA580C";
    if (stack == "Kotlin") return "#7C3AED";
    if (stack == ".NET" || stack == "F#") return "#6D28D9";
    if (stack == "Swift") return "#EA580C";
    if (stack == "PHP") return "#4F46E5";
    if (stack == "Ruby") return "#DC2626";
    if (stack == "Zig") return "#D97706";
    if (stack == "Elixir") return "#7C3AED";
    if (stack == "HTML") return "#EA580C";
    if (stack == "CSS") return "#2563EB";
    if (stack == "C") return "#475569";
    if (stack == "Shell") return "#0F766E";
    if (stack == "Solidity") return "#374151";
    static const std::vector<std::string> palette = {
        "#1A2423", "#2563EB", "#D97706", "#0891B2", "#16A34A", "#7C3AED", "#0F766E"
    };
    return palette[hash_val % palette.size()];
}

size_t hash_str(const std::string& str) {
    size_t h = 5381;
    for (char c : str) h = ((h << 5) + h) + static_cast<unsigned char>(c);
    return h;
}

std::string two_char_monogram(const std::string& utf8_name) {
    const std::wstring wide = Win32Utils::to_wstring(utf8_name);
    std::wstring out;
    for (wchar_t ch : wide) {
        if (out.size() >= 2) break;
        if (iswalnum(ch)) out += static_cast<wchar_t>(towupper(ch));
    }
    if (out.empty()) return Win32Utils::first_character(utf8_name);
    return Win32Utils::to_utf8(out);
}

std::string make_short_path(const std::filesystem::path& p, size_t max_len = 34) {
    const auto utf8 = Win32Utils::to_utf8(p.wstring());
    if (utf8.size() <= max_len) return utf8;
    const auto folder = p.filename().wstring();
    const auto parent = p.parent_path().filename().wstring();
    if (parent.empty() || folder.empty()) return utf8;
    const wchar_t* profile = _wgetenv(L"USERPROFILE");
    if (profile && *profile) {
        std::wstring norm_p = Win32Utils::normalize_path(p.wstring());
        std::wstring norm_home = Win32Utils::normalize_path(profile);
        if (norm_p.size() > norm_home.size()
            && _wcsnicmp(norm_p.c_str(), norm_home.c_str(), norm_home.size()) == 0
            && (norm_p[norm_home.size()] == L'\\' || norm_p[norm_home.size()] == L'/')) {
            return "~/" + Win32Utils::to_utf8(parent) + "/" + Win32Utils::to_utf8(folder);
        }
    }
    return "\xE2\x80\xA6/" + Win32Utils::to_utf8(parent) + "/" + Win32Utils::to_utf8(folder);
}

std::string read_text_head(const std::filesystem::path& file_path, size_t limit = 64 * 1024) {
    std::ifstream in(file_path, std::ios::binary);
    if (!in) return {};
    std::string content(limit, '\0');
    in.read(content.data(), static_cast<std::streamsize>(content.size()));
    content.resize(static_cast<size_t>(in.gcount()));
    return content;
}

std::string extract_manifest_description(const std::filesystem::path& dir_path, const nlohmann::json* pkg) {
    std::error_code ec;
    if (pkg && pkg->contains("description") && (*pkg)["description"].is_string()) {
        const auto desc = (*pkg)["description"].get<std::string>();
        if (!desc.empty()) return desc;
    }
    const auto launchdeck = dir_path / ".launchdeck.json";
    if (std::filesystem::is_regular_file(launchdeck, ec)) {
        try {
            const auto j = nlohmann::json::parse(read_text_head(launchdeck));
            if (j.is_object() && j.contains("description") && j["description"].is_string()) {
                const auto desc = j["description"].get<std::string>();
                if (!desc.empty()) return desc;
            }
        } catch (...) {}
    }
    for (const char* name : {"Cargo.toml", "pyproject.toml", "pubspec.yaml"}) {
        const auto manifest = dir_path / name;
        if (!std::filesystem::is_regular_file(manifest, ec)) continue;
        const auto raw = read_text_head(manifest, 16 * 1024);
        size_t pos = 0;
        while (pos < raw.size()) {
            const size_t eol = raw.find('\n', pos);
            std::string line = raw.substr(pos, eol == std::string::npos ? eol : eol - pos);
            pos = eol == std::string::npos ? raw.size() : eol + 1;
            const auto first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos) continue;
            line.erase(0, first);
            if (line.rfind("description", 0) != 0) continue;
            const auto sep = line.find_first_of(":=", 11);
            if (sep == std::string::npos) continue;
            std::string val = line.substr(sep + 1);
            const auto s = val.find_first_not_of(" \t\"'");
            const auto e = val.find_last_not_of(" \t\r\n\"'");
            if (s != std::string::npos && e >= s) return val.substr(s, e - s + 1);
        }
    }
    return "";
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
        item.short_path = make_short_path(item.wpath);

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
        item.initial = two_char_monogram(item.name);
        item.pinned = config.is_working_now(item.wpath);
    }
}

void ProjectManager::analyze_project(ProjectItem& item, const std::filesystem::path& dir_path) {
    std::error_code ec;
    item.initial = two_char_monogram(item.name);
    item.stacks.clear();
    item.type = "Folder";
    item.tag = "DIR";

    nlohmann::json parsed_pkg;
    const nlohmann::json* pkg_ptr = nullptr;
    auto add_stack = [&](const std::string& s) {
        if (std::find(item.stacks.begin(), item.stacks.end(), s) == item.stacks.end()) item.stacks.push_back(s);
    };

    if (std::filesystem::exists(dir_path / "package.json", ec)) {
        std::string content = read_text_head(dir_path / "package.json", 128 * 1024);
        try {
            parsed_pkg = nlohmann::json::parse(content);
            if (parsed_pkg.is_object()) pkg_ptr = &parsed_pkg;
        } catch (...) {}

        auto has_dep = [&](const std::string& name) {
            if (pkg_ptr) {
                for (const char* sec : {"dependencies", "devDependencies"}) {
                    if (pkg_ptr->contains(sec) && (*pkg_ptr)[sec].is_object() && (*pkg_ptr)[sec].contains(name)) return true;
                }
            }
            return content.find("\"" + name + "\"") != std::string::npos;
        };

        const bool has_next = has_dep("next") || std::filesystem::exists(dir_path / "next.config.js", ec)
            || std::filesystem::exists(dir_path / "next.config.mjs", ec) || std::filesystem::exists(dir_path / "next.config.ts", ec);
        const bool has_react = has_dep("react") || has_dep("react-dom");
        const bool has_ts = std::filesystem::exists(dir_path / "tsconfig.json", ec) || has_dep("typescript");

        if (has_next) add_stack("Next.js");
        if (has_dep("react-native")) add_stack("React Native");
        if (has_react) add_stack("React");
        if (has_dep("vue")) add_stack("Vue");
        if (has_dep("svelte") || std::filesystem::exists(dir_path / "svelte.config.js", ec)
            || std::filesystem::exists(dir_path / "svelte.config.ts", ec)) add_stack("Svelte");
        if (has_dep("astro")) add_stack("Astro");
        if (content.find("\"@angular") != std::string::npos) add_stack("Angular");
        if (has_dep("electron")) add_stack("Electron");
        if (has_ts) add_stack("TypeScript");
        if (!has_next && !has_react) add_stack("Node.js");

        item.type = "Node.js";
        item.tag = has_ts ? "TS" : "JS";
        if (has_next) item.type = "Next.js";
        else if (has_dep("react-native")) item.type = "React Native";
        else if (has_react) item.type = "React";
        else if (has_dep("vue")) { item.type = "Vue"; item.tag = "V"; }
        else if (has_dep("svelte") || std::filesystem::exists(dir_path / "svelte.config.js", ec)
            || std::filesystem::exists(dir_path / "svelte.config.ts", ec)) { item.type = "Svelte"; item.tag = "SV"; }
        else if (has_dep("astro")) { item.type = "Astro"; item.tag = "MD"; }
        else if (content.find("\"@angular") != std::string::npos) { item.type = "Angular"; item.tag = "NG"; }
        else if (has_dep("vite")) { item.type = "Vite"; add_stack("Vite"); }
        else if (has_dep("electron")) item.type = "Electron";
    }
    if (std::filesystem::exists(dir_path / "Cargo.toml", ec)) {
        add_stack("Rust");
        if (item.type == "Folder") { item.type = "Rust"; item.tag = "RS"; }
    }
    if (std::filesystem::exists(dir_path / "go.mod", ec)) {
        add_stack("Go");
        if (item.type == "Folder") { item.type = "Go"; item.tag = "GO"; }
    }
    if (std::filesystem::exists(dir_path / "requirements.txt", ec) ||
        std::filesystem::exists(dir_path / "pyproject.toml", ec)) {
        add_stack("Python");
        if (item.type == "Folder") { item.type = "Python"; item.tag = "PY"; }
    }
    if (std::filesystem::exists(dir_path / "CMakeLists.txt", ec)) {
        add_stack("C++");
        if (item.type == "Folder") { item.type = "C++"; item.tag = "C++"; }
    }
    if (std::filesystem::exists(dir_path / "pubspec.yaml", ec)) {
        add_stack("Flutter");
        if (item.type == "Folder") { item.type = "Flutter"; item.tag = "Dart"; }
    }
    if (std::filesystem::exists(dir_path / "composer.json", ec)) {
        add_stack("PHP");
        if (item.type == "Folder") { item.type = "PHP"; item.tag = "PHP"; }
    }
    if (std::filesystem::exists(dir_path / "Gemfile", ec)) {
        add_stack("Ruby");
        if (item.type == "Folder") { item.type = "Ruby"; item.tag = "RB"; }
    }
    if (std::filesystem::exists(dir_path / "Package.swift", ec)) {
        add_stack("Swift");
        if (item.type == "Folder") { item.type = "Swift"; item.tag = "SW"; }
    }
    if (std::filesystem::exists(dir_path / "build.zig", ec)) {
        add_stack("Zig");
        if (item.type == "Folder") { item.type = "Zig"; item.tag = "ZIG"; }
    }
    if (std::filesystem::exists(dir_path / "mix.exs", ec)) {
        add_stack("Elixir");
        if (item.type == "Folder") { item.type = "Elixir"; item.tag = "EX"; }
    }
    if (std::filesystem::exists(dir_path / "build.sbt", ec)) {
        add_stack("Scala");
        if (item.type == "Folder") { item.type = "Scala"; item.tag = "SC"; }
    }
    if (std::filesystem::exists(dir_path / "build.gradle.kts", ec)) {
        add_stack("Kotlin");
        if (item.type == "Folder") { item.type = "Kotlin"; item.tag = "KT"; }
    } else if (std::filesystem::exists(dir_path / "pom.xml", ec) || std::filesystem::exists(dir_path / "build.gradle", ec)) {
        add_stack("Java");
        if (item.type == "Folder") { item.type = "Java"; item.tag = "JV"; }
    }
    if (std::filesystem::exists(dir_path / "foundry.toml", ec) || std::filesystem::exists(dir_path / "hardhat.config.js", ec)
        || std::filesystem::exists(dir_path / "hardhat.config.ts", ec)) {
        add_stack("Solidity");
        if (item.type == "Folder") { item.type = "Solidity"; item.tag = "SOL"; }
    }
    if (std::filesystem::exists(dir_path / "project.clj", ec) || std::filesystem::exists(dir_path / "deps.edn", ec)) {
        add_stack("Clojure");
        if (item.type == "Folder") { item.type = "Clojure"; item.tag = "CLJ"; }
    }
    if (std::filesystem::exists(dir_path / "dune-project", ec)) {
        add_stack("OCaml");
        if (item.type == "Folder") { item.type = "OCaml"; item.tag = "ML"; }
    }
    if (std::filesystem::exists(dir_path / "stack.yaml", ec)) {
        add_stack("Haskell");
        if (item.type == "Folder") { item.type = "Haskell"; item.tag = "HS"; }
    }
    if (item.type == "Folder") {
        std::filesystem::directory_iterator dit(dir_path, ec), dend;
        int checked = 0;
        while (!ec && dit != dend && checked < 64) {
            if (dit->is_regular_file(ec)) {
                auto ext = dit->path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                auto set_fallback = [&](const char* type, const char* tag) {
                    add_stack(type);
                    if (item.type == "Folder") { item.type = type; item.tag = tag; }
                };
                if (ext == ".csproj" || ext == ".sln") set_fallback(".NET", ".NET");
                else if (ext == ".fsproj") set_fallback("F#", "F#");
                else if (ext == ".cabal") set_fallback("Haskell", "HS");
                else if (ext == ".py") set_fallback("Python", "PY");
                else if (ext == ".ts" || ext == ".tsx") set_fallback("TypeScript", "TS");
                else if (ext == ".js" || ext == ".jsx" || ext == ".mjs") set_fallback("JavaScript", "JS");
                else if (ext == ".html" || ext == ".htm") set_fallback("HTML", "HTM");
                else if (ext == ".cpp" || ext == ".cc" || ext == ".cxx") set_fallback("C++", "C++");
                else if (ext == ".c") set_fallback("C", "C");
                else if (ext == ".kt" || ext == ".kts") set_fallback("Kotlin", "KT");
                else if (ext == ".java") set_fallback("Java", "JV");
                else if (ext == ".dart") set_fallback("Dart", "DT");
                else if (ext == ".swift") set_fallback("Swift", "SW");
                else if (ext == ".php") set_fallback("PHP", "PHP");
                else if (ext == ".rb") set_fallback("Ruby", "RB");
                else if (ext == ".lua") set_fallback("Lua", "LUA");
                else if (ext == ".sol") set_fallback("Solidity", "SOL");
                else if (ext == ".zig") set_fallback("Zig", "ZIG");
                else if (ext == ".sh" || ext == ".bash") set_fallback("Shell", "SH");
                else if (ext == ".r") set_fallback("R", "R");
                else if (ext == ".jl") set_fallback("Julia", "JL");
                else if (ext == ".pl") set_fallback("Perl", "PL");
                else if (ext == ".nim") set_fallback("Nim", "NIM");
                else if (ext == ".erl") set_fallback("Erlang", "ERL");
                else if (ext == ".f90" || ext == ".f95") set_fallback("Fortran", "F90");
                else if (ext == ".groovy") set_fallback("Groovy", "GRV");
                else if (ext == ".wat" || ext == ".wasm") set_fallback("WebAssembly", "WASM");
                else if (ext == ".graphql" || ext == ".gql") set_fallback("GraphQL", "GQL");
                if (item.type != "Folder") break;
            }
            ++checked;
            dit.increment(ec);
        }
    }

    if (item.stacks.empty()) {
        item.stacks_label = item.type;
    } else {
        item.stacks_label = item.stacks[0];
        if (item.stacks.size() > 1) item.stacks_label += " / " + item.stacks[1];
    }
    item.color = stack_color_for(item.type, hash_str(item.folder));
    item.description = extract_manifest_description(dir_path, pkg_ptr);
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

std::vector<ProjectItem> ProjectManager::filter(const std::string& query, const std::string& section, const std::string& stack_filter) const {
    std::string q = query;
    const auto first = q.find_first_not_of(" \t\r\n"), last = q.find_last_not_of(" \t\r\n");
    q = first == std::string::npos ? "" : q.substr(first, last - first + 1);
    std::vector<ProjectItem> result;

    for (const auto& item : projects) {
        if ((section == "pinned" || section == "working") && !item.pinned) continue;
        if (section == "recent") {
            bool is_recent = false;
            for (const auto& rp : config.recent_projects) {
                if (Win32Utils::same_path(rp, item.wpath)) { is_recent = true; break; }
            }
            if (!is_recent) continue;
        }
        if (!stack_filter.empty() && stack_filter != "All" && stack_filter != "Dirty") {
            const bool matches_stack = item.type == stack_filter
                || std::find(item.stacks.begin(), item.stacks.end(), stack_filter) != item.stacks.end();
            if (!matches_stack) continue;
        }

        if (!q.empty()) {
            const bool match = Win32Utils::contains_ignore_case(item.name, q)
                || Win32Utils::contains_ignore_case(item.folder, q)
                || Win32Utils::contains_ignore_case(item.type, q)
                || Win32Utils::contains_ignore_case(item.stacks_label, q)
                || Win32Utils::contains_ignore_case(item.description, q)
                || Win32Utils::contains_ignore_case(item.path, q);
            if (!match) continue;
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
        std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
            if (a.pinned != b.pinned) return a.pinned > b.pinned;
            const auto wa = Win32Utils::to_wstring(a.name), wb = Win32Utils::to_wstring(b.name);
            return CompareStringOrdinal(wa.c_str(), -1, wb.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        });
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
                item.initial = two_char_monogram(item.name);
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
