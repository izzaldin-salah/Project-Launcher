#pragma once
#include "config.hpp"
#include "local_url.hpp"
#include <windows.h>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct ProcessCommand {
    std::wstring executable;
    std::vector<std::wstring> arguments;
    std::wstring directory;
    std::vector<std::pair<std::wstring, std::wstring>> environment; // Empty values remove inherited variables.
    std::wstring shell_command; // Intentional user-authored cmd source; never includes an inserted project path.
    bool shell_keep_open = false; // When true, run cmd.exe with /K instead of /C.
};
struct ProcessResult {
    std::string output, error;
    int64_t exit_code = -1;
    bool timed_out = false;
    bool truncated = false;
};
class ProcessRunner {
public:
    static std::wstring find_executable(const wchar_t* name);
    static std::wstring shell_executable();
    static ProcessResult capture(const ProcessCommand&, std::chrono::milliseconds timeout, HANDLE cancel = nullptr);
    // Short-lived helper mode: attach to this owned process's console and send
    // Ctrl+Break. Main calls this before creating Slint or acquiring its mutex.
    static int signal_group(DWORD process_id);
};

enum class ActionState { Stopped, Starting, Running, Completed, Failed };
struct ActionSnapshot {
    ActionState state = ActionState::Stopped;
    int64_t exit_code = -1;
    DWORD process_id = 0;
    std::string output, error;
    std::vector<LocalUrl> urls;
    bool forced_stop = false;
    bool active() const { return state == ActionState::Starting || state == ActionState::Running; }
    std::optional<LocalUrl> preferred_url() const;
};

class ProcessManager {
public:
    using Changed = std::function<void(const std::string&)>;
    explicit ProcessManager(Changed changed, std::wstring signal_helper = {});
    ~ProcessManager();
    ProcessManager(const ProcessManager&) = delete;
    bool start(const std::string& key, const std::wstring& project, const QuickAction&, std::string& error);
    void stop(const std::string& key);
    ActionSnapshot snapshot(const std::string& key, bool include_output = true) const;
    size_t active_count() const;
private:
    struct Run;
    Changed changed;
    std::wstring signal_helper;
    mutable std::mutex mutex;
    std::map<std::string, std::shared_ptr<Run>> runs;
    bool exiting = false;
    void execute(const std::string&, std::shared_ptr<Run>, std::wstring, QuickAction,
        std::vector<std::shared_ptr<Run>> retired);
};
