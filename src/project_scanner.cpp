#include "project_scanner.hpp"

ProjectScanner::ProjectScanner(Completion callback)
    : completion(std::move(callback)), worker([this] { run(); }) {}
ProjectScanner::~ProjectScanner() {
    { std::lock_guard lock(mutex); stopping = true; pending.reset(); }
    changed.notify_one();
    worker.join();
}
void ProjectScanner::request(uint64_t generation, const LauncherConfig& config) {
    // Discovery needs only folder/name/pin metadata, not commands or icon maps.
    LauncherConfig snapshot;
    snapshot.projects_root = config.projects_root;
    snapshot.added_projects = config.added_projects;
    snapshot.nicknames = config.nicknames;
    snapshot.working_now = config.working_now;
    { std::lock_guard lock(mutex); pending = Request{generation, std::move(snapshot)}; }
    changed.notify_one();
}
void ProjectScanner::run() {
    for (;;) {
        std::optional<Request> request;
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return stopping || pending.has_value(); });
            if (stopping) return;
            request = std::move(pending);
            pending.reset();
        }
        std::vector<ProjectItem> projects;
        std::string error;
        try {
            ProjectManager manager(request->config);
            projects = manager.get_all_projects();
            error = manager.last_error;
        } catch (...) { error = "Project discovery failed. Check the directory and refresh to retry."; }
        { std::lock_guard lock(mutex); if (stopping) return; }
        completion(request->generation, std::move(projects), std::move(error));
    }
}
