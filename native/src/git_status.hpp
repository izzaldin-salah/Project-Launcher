#pragma once
#include "process_manager.hpp"
#include <condition_variable>
#include <deque>
#include <set>
#include <thread>

enum class GitState { Unchecked, Pending, Repository, NotRepository, Unavailable, Error };
struct GitStatus {
    GitState state = GitState::Unchecked;
    std::string branch, error;
    int changed = 0;
    bool detached = false;
    std::string label() const;
};
class GitStatusService {
public:
    using Completion = std::function<void(const std::wstring&, const GitStatus&)>;
    explicit GitStatusService(Completion, std::wstring executable = {});
    ~GitStatusService();
    void request(const std::wstring& project, bool force = false);
    GitStatus snapshot(const std::wstring&) const;
    static GitStatus inspect(const std::wstring& project, const std::wstring& executable, HANDLE cancel = nullptr);
private:
    Completion completion;
    std::wstring executable;
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::map<std::wstring, GitStatus> cache;
    std::deque<std::wstring> pending;
    std::set<std::wstring> queued;
    std::set<std::wstring> rerun;
    std::wstring in_flight;
    HANDLE cancel = nullptr;
    bool stopping = false;
    std::thread worker;
    void run();
};
