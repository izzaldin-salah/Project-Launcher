#include "git_status.hpp"
#include "win32_utils.hpp"
#include <algorithm>
#include <filesystem>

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
      if (!cache.contains(path)) cache[path] = {GitState::Pending, {}, {}, 0, false};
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
