#pragma once
#include "project_manager.hpp"
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

// One sleeping worker owns all filesystem discovery. Requests replace pending
// work; the UI discards results older than its latest generation.
class ProjectScanner {
public:
    using Completion = std::function<void(uint64_t, std::vector<ProjectItem>, std::string)>;
    explicit ProjectScanner(Completion completion);
    ~ProjectScanner();
    void request(uint64_t generation, const LauncherConfig& config);
private:
    struct Request { uint64_t generation; LauncherConfig config; };
    Completion completion;
    std::mutex mutex;
    std::condition_variable changed;
    std::optional<Request> pending;
    bool stopping = false;
    std::thread worker;
    void run();
};
