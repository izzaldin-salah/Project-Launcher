#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

struct UpdateReleaseInfo {
    std::string version;        // Normalized semver without leading 'v', e.g. "1.5.0"
    std::string tag_name;       // Original tag, e.g. "v1.5.0"
    std::string release_url;    // https://github.com/.../releases/tag/v1.5.0
    std::string installer_url;  // https://github.com/.../Launchdeck-Setup-Windows-x64.exe
    std::string checksums_url;  // https://github.com/.../SHA256SUMS.txt
    std::string portable_url;   // https://github.com/.../ProjectLauncher-Windows-x64.zip
    std::string notes;          // Short release notes
    std::uint64_t installer_size = 0;
};

struct UpdateCheckResult {
    bool ok = false;
    bool update_available = false;
    UpdateReleaseInfo release;
    std::string error;
};

struct UpdateDownloadResult {
    bool ok = false;
    bool cancelled = false;
    std::filesystem::path installer_path;
    std::string sha256;
    std::string error;
};

namespace AppUpdater {
    struct SemVer {
        int major = 0;
        int minor = 0;
        int patch = 0;
        bool prerelease = false;
    };

    using ProgressCallback = std::function<void(std::uint64_t downloaded, std::uint64_t total, int percent)>;

    // Optional hooks used by automated tests to keep CTest 100% offline and deterministic.
    struct Hooks {
        std::function<bool(const std::string& url, std::string& out_body, std::string& out_error)> http_get_text;
        std::function<bool(const std::string& url, const std::filesystem::path& dest,
                           const ProgressCallback& progress, const std::atomic_bool& cancel,
                           std::string& out_error)> http_download_file;
        std::function<bool(const std::filesystem::path& installer, bool silent_relaunch, std::string& out_error)> launch_installer;
        std::function<bool()> is_installed_app;
    };

    // Build-time metadata
    std::string current_version();
    std::string github_repo();
    std::string latest_release_api_url();
    std::string releases_page_url();

    // Pure helpers (unit-tested directly)
    bool parse_version(std::string_view raw, SemVer& out);
    bool is_newer_version(std::string_view latest, std::string_view current);
    bool is_trusted_github_url(const std::string& url);
    bool parse_release_json(const std::string& json_body, UpdateReleaseInfo& out, std::string& out_error);
    bool parse_sha256sums(const std::string& content, std::string_view target_filename, std::string& out_hex);
    bool compute_file_sha256(const std::filesystem::path& file_path, std::string& out_hex, std::string& out_error);

    // Environment & storage helpers
    bool is_installed_via_installer();
    std::filesystem::path updates_dir(const std::filesystem::path& config_dir);
    void cleanup_old_updates(const std::filesystem::path& config_dir, const std::filesystem::path& keep_file = {});

    // End-to-end network + verification + launch operations (blocking; call on worker thread)
    UpdateCheckResult check_latest_release(const std::string& current_ver = current_version(),
                                           const Hooks* hooks = nullptr);
    UpdateDownloadResult download_and_verify_installer(const UpdateReleaseInfo& release,
                                                       const std::filesystem::path& config_dir,
                                                       const ProgressCallback& progress,
                                                       const std::atomic_bool& cancel,
                                                       const Hooks* hooks = nullptr);
    bool launch_installer(const std::filesystem::path& installer_path,
                          bool silent_relaunch,
                          std::string& out_error,
                          const Hooks* hooks = nullptr);
}
