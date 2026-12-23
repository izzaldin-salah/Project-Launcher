#include "git_status.hpp"
#include "win32_utils.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

namespace {
std::string trim_ascii(std::string s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string extract_host(const std::string& url) {
    const auto scheme = url.find("://");
    if (scheme == std::string::npos) return {};
    const size_t start = scheme + 3;
    const size_t slash = url.find('/', start);
    std::string authority = slash == std::string::npos ? url.substr(start) : url.substr(start, slash - start);
    if (const auto at = authority.rfind('@'); at != std::string::npos) authority.erase(0, at + 1);
    if (const auto colon = authority.find(':'); colon != std::string::npos) authority.resize(colon);
    return to_lower_ascii(authority);
}

std::filesystem::path resolve_git_config_path(const std::filesystem::path& project) {
    std::error_code ec;
    const auto dot_git = project / L".git";
    if (std::filesystem::is_directory(dot_git, ec)) {
        return dot_git / L"config";
    }
    if (std::filesystem::is_regular_file(dot_git, ec)) {
        std::ifstream in(dot_git, std::ios::binary);
        std::string line;
        if (std::getline(in, line)) {
            line = trim_ascii(line);
            const std::string prefix = "gitdir:";
            if (line.size() > prefix.size() && to_lower_ascii(line.substr(0, prefix.size())) == prefix) {
                const auto raw_dir = trim_ascii(line.substr(prefix.size()));
                std::filesystem::path gitdir(Win32Utils::to_wstring(raw_dir));
                if (gitdir.is_relative()) gitdir = project / gitdir;
                const auto commondir_file = gitdir / L"commondir";
                if (std::filesystem::is_regular_file(commondir_file, ec)) {
                    std::ifstream cin(commondir_file, std::ios::binary);
                    std::string rel;
                    if (std::getline(cin, rel)) {
                        rel = trim_ascii(rel);
                        if (!rel.empty()) {
                            std::filesystem::path common(Win32Utils::to_wstring(rel));
                            if (common.is_relative()) common = gitdir / common;
                            if (std::filesystem::is_regular_file(common / L"config", ec)) return common / L"config";
                        }
                    }
                }
                return gitdir / L"config";
            }
        }
    }
    return {};
}
}

std::string GitStatusService::normalize_remote_url(const std::string& raw) {
    std::string url = trim_ascii(raw);
    if (url.size() >= 2 && ((url.front() == '"' && url.back() == '"') || (url.front() == '\'' && url.back() == '\''))) {
        url = trim_ascii(url.substr(1, url.size() - 2));
    }
    if (url.empty() || url.find_first_of(" \t\r\n\"'<>") != std::string::npos) return {};

    const std::string lower = to_lower_ascii(url);
    if (lower.rfind("https://", 0) == 0 || lower.rfind("http://", 0) == 0) {
        const size_t scheme_end = url.find("://") + 3;
        const size_t slash = url.find('/', scheme_end);
        const size_t at = url.find('@', scheme_end);
        if (at != std::string::npos && (slash == std::string::npos || at < slash)) {
            url.erase(scheme_end, at - scheme_end + 1);
        }
    } else if (lower.rfind("ssh://", 0) == 0) {
        std::string rest = url.substr(6);
        const size_t slash = rest.find('/');
        if (slash == std::string::npos) return {};
        std::string auth = rest.substr(0, slash);
        std::string path = rest.substr(slash);
        if (const auto at = auth.rfind('@'); at != std::string::npos) auth.erase(0, at + 1);
        if (auth.size() > 3 && auth.compare(auth.size() - 3, 3, ":22") == 0) auth.resize(auth.size() - 3);
        if (auth.empty()) return {};
        url = "https://" + auth + path;
    } else if (lower.rfind("git://", 0) == 0) {
        url = "https://" + url.substr(6);
    } else {
        // SCP-like SSH remote: git@github.com:owner/repo.git
        const size_t at = url.find('@');
        const size_t colon = at == std::string::npos ? std::string::npos : url.find(':', at + 1);
        const size_t slash = url.find('/');
        if (at == std::string::npos || colon == std::string::npos || (slash != std::string::npos && slash < colon)) {
            return {};
        }
        const std::string host = url.substr(at + 1, colon - at - 1);
        std::string path = url.substr(colon + 1);
        while (!path.empty() && path.front() == '/') path.erase(path.begin());
        if (host.empty() || path.empty()) return {};
        url = "https://" + host + "/" + path;
    }

    while (!url.empty() && url.back() == '/') url.pop_back();
    if (url.size() > 4 && to_lower_ascii(url.substr(url.size() - 4)) == ".git") {
        url.resize(url.size() - 4);
    }
    while (!url.empty() && url.back() == '/') url.pop_back();

    const std::string host = extract_host(url);
    if (host.empty() || (host.find('.') == std::string::npos && host != "localhost")) return {};
    if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) return {};
    return url;
}

std::string GitStatusService::remote_host_label(const std::string& url) {
    const std::string host = extract_host(url);
    if (host == "github.com" || (host.size() > 11 && host.compare(host.size() - 11, 11, ".github.com") == 0)) return "GitHub";
    if (host == "gitlab.com" || host.find("gitlab") != std::string::npos) return "GitLab";
    if (host == "bitbucket.org" || host.find("bitbucket") != std::string::npos) return "Bitbucket";
    if (host == "codeberg.org") return "Codeberg";
    if (host == "dev.azure.com" || host.find("visualstudio.com") != std::string::npos) return "Azure DevOps";
    return "Remote";
}

std::string GitStatusService::read_remote_url(const std::wstring& project) {
    std::error_code ec;
    const auto cfg = resolve_git_config_path(std::filesystem::path(project));
    if (cfg.empty() || !std::filesystem::is_regular_file(cfg, ec)) return {};
    std::ifstream in(cfg, std::ios::binary);
    if (!in) return {};
    std::string content(64 * 1024, '\0');
    in.read(content.data(), static_cast<std::streamsize>(content.size()));
    content.resize(static_cast<size_t>(in.gcount()));

    std::string current_remote;
    std::string origin_url, fallback_url;
    size_t pos = 0;
    while (pos < content.size()) {
        const size_t eol = content.find('\n', pos);
        std::string line = content.substr(pos, eol == std::string::npos ? eol : eol - pos);
        pos = eol == std::string::npos ? content.size() : eol + 1;
        line = trim_ascii(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            current_remote.clear();
            const std::string inside = trim_ascii(line.substr(1, line.size() - 2));
            const std::string inside_lower = to_lower_ascii(inside);
            if (inside_lower.rfind("remote", 0) == 0) {
                const size_t q1 = inside.find('"');
                const size_t q2 = q1 == std::string::npos ? std::string::npos : inside.find('"', q1 + 1);
                if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1) {
                    current_remote = inside.substr(q1 + 1, q2 - q1 - 1);
                }
            }
            continue;
        }
        if (current_remote.empty()) continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = to_lower_ascii(trim_ascii(line.substr(0, eq)));
        if (key != "url") continue;
        const std::string normalized = normalize_remote_url(line.substr(eq + 1));
        if (normalized.empty()) continue;
        if (to_lower_ascii(current_remote) == "origin") {
            origin_url = normalized;
            break;
        }
        if (fallback_url.empty()) fallback_url = normalized;
    }
    return !origin_url.empty() ? origin_url : fallback_url;
}

std::string GitStatus::label() const {
    switch (state) {
    case GitState::Repository: return branch + (changed ? " · " + std::to_string(changed) + " modified" : " · Clean");
    case GitState::Pending: return "Checking Git…";
    case GitState::NotRepository: return "Not a Git repository";
    case GitState::Unavailable: return "Git unavailable";
    case GitState::Error: return "Git status unavailable";
    default: return "Git not checked";
    }
}
GitStatusService::GitStatusService(Completion callback, std::wstring tool)
    : completion(std::move(callback)), executable(std::move(tool)), cancel(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
      worker([this] { run(); }) {}
GitStatusService::~GitStatusService() {
    { std::lock_guard lock(mutex); stopping = true; pending.clear(); }
    SetEvent(cancel); changed.notify_one(); worker.join();
    if (cancel) CloseHandle(cancel);
}
void GitStatusService::request(const std::wstring& project, bool force) {
    const auto path = Win32Utils::normalize_path(project);
    if (path.empty()) return;
    { std::lock_guard lock(mutex);
      if (stopping) return;
      if (queued.contains(path)) {
          if (force) {
              if (in_flight == path) rerun.insert(path);
              else { std::erase(pending, path); pending.push_front(path); }
          }
          return;
      }
      if (!force && cache.contains(path)) return;
      if (!cache.contains(path)) cache[path] = {GitState::Pending, {}, {}, {}, {}, 0, false};
      queued.insert(path);
      if (force) pending.push_front(path); else pending.push_back(path); }
    changed.notify_one();
}
GitStatus GitStatusService::snapshot(const std::wstring& project) const {
    std::lock_guard lock(mutex);
    const auto found = cache.find(Win32Utils::normalize_path(project));
    return found == cache.end() ? GitStatus{} : found->second;
}
GitStatus GitStatusService::inspect(const std::wstring& project, const std::wstring& tool, HANDLE cancel) {
    GitStatus status;
    std::error_code ec;
    if (!std::filesystem::is_directory(project, ec)) {
        status.state = GitState::Error; status.error = "Project directory is missing or inaccessible."; return status;
    }
    if (!std::filesystem::exists(std::filesystem::path(project) / L".git", ec)) {
        status.state = ec ? GitState::Error : GitState::NotRepository;
        if (ec) status.error = "Git metadata could not be read.";
        return status;
    }
    status.remote_url = read_remote_url(project);
    if (!status.remote_url.empty()) status.remote_label = remote_host_label(status.remote_url);
    if (tool.empty() || !std::filesystem::is_regular_file(tool, ec)) { status.state = GitState::Unavailable; return status; }
    ProcessCommand command{tool, {L"--no-optional-locks", L"-c", L"core.fsmonitor=false", L"-C", project,
        L"status", L"--porcelain=v1", L"--branch", L"-z", L"--untracked-files=normal"}, project,
        {{L"GIT_TERMINAL_PROMPT", L"0"}, {L"GIT_OPTIONAL_LOCKS", L"0"},
         {L"GIT_DIR", L""}, {L"GIT_WORK_TREE", L""}, {L"GIT_COMMON_DIR", L""}, {L"GIT_INDEX_FILE", L""},
         {L"GIT_OBJECT_DIRECTORY", L""}, {L"GIT_ALTERNATE_OBJECT_DIRECTORIES", L""},
         {L"GIT_CONFIG_COUNT", L""}, {L"GIT_CONFIG_PARAMETERS", L""}, {L"GIT_NAMESPACE", L""},
         {L"GIT_CEILING_DIRECTORIES", L""}, {L"GIT_DISCOVERY_ACROSS_FILESYSTEM", L""}}, {}};
    const auto result = ProcessRunner::capture(command, std::chrono::seconds(5), cancel);
    if (result.exit_code != 0 || result.truncated || !result.error.empty()) {
        status.state = GitState::Error;
        status.error = result.truncated ? "Git output exceeded the size limit; refresh this repository directly."
            : (!result.error.empty() ? result.error : result.output.substr(0, 512));
        return status;
    }
    status.state = GitState::Repository;
    for (size_t offset = 0; offset < result.output.size();) {
        const auto end = result.output.find('\0', offset);
        const auto entry = result.output.substr(offset, end == std::string::npos ? end : end - offset);
        offset = end == std::string::npos ? result.output.size() : end + 1;
        if (entry.rfind("## ", 0) == 0) {
            status.branch = entry.substr(3);
            for (const std::string prefix : {"No commits yet on ", "Initial commit on "})
                if (status.branch.rfind(prefix, 0) == 0) status.branch.erase(0, prefix.size());
            if (status.branch.rfind("HEAD (", 0) == 0) { status.detached = true; status.branch = "Detached HEAD"; }
            else if (const auto upstream = status.branch.find("..."); upstream != std::string::npos) status.branch.resize(upstream);
        } else if (entry.size() >= 3) {
            ++status.changed;
            if (entry[0] == 'R' || entry[0] == 'C' || entry[1] == 'R' || entry[1] == 'C') {
                const auto renamed = result.output.find('\0', offset);
                offset = renamed == std::string::npos ? result.output.size() : renamed + 1;
            }
        }
    }
    if (status.branch.empty()) { status.state = GitState::Error; status.error = "Git did not return a branch state."; }
    return status;
}
void GitStatusService::run() {
    if (executable.empty()) executable = ProcessRunner::find_executable(L"git.exe");
    for (;;) {
        std::wstring path;
        { std::unique_lock lock(mutex); changed.wait(lock, [&] { return stopping || !pending.empty(); });
          if (stopping) return;
          path = std::move(pending.front()); pending.pop_front(); in_flight = path; }
        GitStatus status;
        try { status = inspect(path, executable, cancel); }
        catch (...) { status.state = GitState::Error; status.error = "Git status could not be read; refresh to retry."; }
        { std::lock_guard lock(mutex);
          in_flight.clear();
          if (rerun.erase(path)) pending.push_front(path); else queued.erase(path);
          if (stopping) return;
          cache[path] = status;
          while (cache.size() > 2048) {
              auto item = cache.begin();
              while (item != cache.end() && (item->first == path || queued.contains(item->first))) ++item;
              if (item == cache.end()) break;
              cache.erase(item);
          } }
        if (completion) { try { completion(path, status); } catch (...) {} }
    }
}
