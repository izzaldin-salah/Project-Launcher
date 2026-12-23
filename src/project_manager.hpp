#pragma once

#include "config.hpp"
#include <string>
#include <vector>
#include <memory>
#include <chrono>

struct ProjectTool {
    std::string name; // e.g. "Supabase", "Firebase", "Vercel", "Tailwind CSS", "Live Site"
    std::string url;  // Validated https:// project dashboard/live URL, or empty for plain non-clickable chip
};

struct ProjectItem {
    int id = 0;
    std::string name;         // Display name (nickname if available, else folder name)
    std::string folder;       // Original folder name
    std::string path;         // Normalized full path (UTF-8)
    std::string short_path;   // Compact display path (…/parent/folder)
    std::wstring wpath;       // Normalized full path (UTF-16)
    std::string type;         // Primary stack type (e.g. "React", "C++", etc.)
    std::string stacks_label; // Multi-stack summary ("Next.js / React")
    std::vector<std::string> stacks;
    std::vector<ProjectTool> tools; // Companion tools & project dashboard links (Actions drawer)
    std::string description;  // Extracted manifest/package description
    std::string color;        // Hex color code
    std::string initial;      // Monogram initials ("AU", "CO")
    bool pinned = false;      // Working Now
    std::string updated;      // Formatted relative time
    std::string tag;          // Short tag badge ("TS", "JS", "C++", etc.)
    std::filesystem::file_time_type last_write_time;
};

class ProjectManager {
public:
    explicit ProjectManager(LauncherConfig& config, bool scan_immediately = true);

    void scan_projects();
    void replace_projects(std::vector<ProjectItem> items);
    std::string last_error;
    const std::vector<ProjectItem>& get_all_projects() const { return projects; }

    std::vector<ProjectItem> filter(const std::string& query, const std::string& section, const std::string& stack_filter = "All") const;

    bool toggle_pin(const std::string& path_utf8);
    bool set_nickname(const std::string& path_utf8, const std::string& nickname_utf8);
    std::string get_nickname(const std::string& path_utf8) const;
    bool record_launch(const std::string& path_utf8);

    size_t get_total_count() const { return projects.size(); }
    size_t get_pinned_count() const;

private:
    LauncherConfig& config;
    std::vector<ProjectItem> projects;
    int next_id = 1;

    void analyze_project(ProjectItem& item, const std::filesystem::path& dir_path);
    std::string determine_relative_time(std::filesystem::file_time_type ftime);
};
