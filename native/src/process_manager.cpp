#include "process_manager.hpp"
#include "native_process.hpp"
#include <algorithm>
#include <filesystem>
#include <thread>

std::optional<LocalUrl> ActionSnapshot::preferred_url() const {
    const auto found = std::find_if(urls.begin(), urls.end(), [](const auto& u) { return u.local; });
    if (found != urls.end()) return *found;
    if (!urls.empty()) return urls.front();
    return {};
}
struct ProcessManager::Run {
    mutable std::mutex mutex;
    ActionSnapshot state{ActionState::Starting, -1, 0, {}, {}, {}, false};
    LocalUrlDetector detector;
    NativeProcess::Handle stop_event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::thread worker;
};
ProcessManager::ProcessManager(Changed callback, std::wstring helper)
    : changed(std::move(callback)), signal_helper(std::move(helper)) {
    if (signal_helper.empty()) {
        wchar_t path[32768]{}; GetModuleFileNameW(nullptr, path, 32768); signal_helper = path;
    }
}
ProcessManager::~ProcessManager() {
    std::vector<std::shared_ptr<Run>> remaining;
    {
        std::lock_guard lock(mutex); exiting = true;
        for (const auto& [key, run] : runs) { SetEvent(run->stop_event.get()); remaining.push_back(run); }
    }
    for (auto& run : remaining) if (run->worker.joinable()) run->worker.join();
}
bool ProcessManager::start(const std::string& key, const std::wstring& project, const QuickAction& action, std::string& error) {
    error.clear();
    if (!action.valid() || !action.managed) { error = "Enter a valid managed action name and command."; return false; }
    if (!action.manual_url.empty() && !LocalUrlDetector::validate(action.manual_url)) { error = "Enter a valid HTTP or HTTPS URL."; return false; }
    std::vector<std::shared_ptr<Run>> retired;
    {
        std::lock_guard lock(mutex);
        if (exiting) { error = "The launcher is closing."; return false; }
        size_t active = 0;
        for (const auto& [id, run] : runs) { std::lock_guard guard(run->mutex); if (run->state.active()) ++active; }
        if (active >= 16) { error = "Stop an action before starting more than 16 managed actions."; return false; }
        if (const auto old = runs.find(key); old != runs.end()) {
            std::lock_guard guard(old->second->mutex);
            if (old->second->state.active()) { error = "This action is already starting or running."; return false; }
            retired.push_back(old->second);
        }
        std::string evict;
        if (runs.size() >= 256 && !runs.contains(key)) {
            for (const auto& [id, run] : runs) {
                std::lock_guard guard(run->mutex);
                if (!run->state.active()) { evict = id; retired.push_back(run); break; }
            }
        }
        auto run = std::make_shared<Run>();
        if (!run->stop_event) { error = "Windows could not create the action stop event."; return false; }
        const auto old = runs.find(key);
        const auto previous = old == runs.end() ? std::shared_ptr<Run>{} : old->second;
        runs[key] = run;
        try {
            run->worker = std::thread([this, key, run, project, action, retired] {
                try { execute(key, run, project, action, retired); }
                catch (const std::exception&) {
                    { std::lock_guard guard(run->mutex); run->state.state = ActionState::Failed; run->state.error = "The action worker could not start."; }
                    if (changed) { try { changed(key); } catch (...) {} }
                }
            });
        } catch (const std::exception&) {
            if (previous) runs[key] = previous; else runs.erase(key);
            error = "Windows could not start an action worker."; return false;
        }
        if (!evict.empty()) runs.erase(evict);
    }
    if (changed) { try { changed(key); } catch (...) {} }
    return true;
}
void ProcessManager::stop(const std::string& key) {
    std::lock_guard lock(mutex);
    if (const auto found = runs.find(key); found != runs.end()) SetEvent(found->second->stop_event.get());
}
ActionSnapshot ProcessManager::snapshot(const std::string& key, bool include_output) const {
    std::lock_guard lock(mutex);
    const auto found = runs.find(key);
    if (found == runs.end()) return {};
    std::lock_guard guard(found->second->mutex);
    const auto& value = found->second->state;
    if (include_output) return value;
    return {value.state, value.exit_code, value.process_id, {}, value.error, value.urls, value.forced_stop};
}
size_t ProcessManager::active_count() const {
    std::lock_guard lock(mutex);
    size_t count = 0;
    for (const auto& [key, run] : runs) { std::lock_guard guard(run->mutex); if (run->state.active()) ++count; }
    return count;
}
void ProcessManager::execute(const std::string& key, std::shared_ptr<Run> run, std::wstring project,
    QuickAction action, std::vector<std::shared_ptr<Run>> retired) {
    // Reap replaced/evicted workers here, never on the Slint UI thread.
    for (auto& old : retired) if (old->worker.joinable()) old->worker.join();
    retired.clear();
    auto notify = [&] { if (changed) { try { changed(key); } catch (...) {} } };
    if (WaitForSingleObject(run->stop_event.get(), 0) == WAIT_OBJECT_0) {
        { std::lock_guard lock(run->mutex); run->state.state = ActionState::Stopped; }
        notify(); return;
    }
    ProcessCommand command;
    command.executable = ProcessRunner::shell_executable(); command.shell_command = action.command;
    auto directory = std::filesystem::path(action.working_directory);
    if (directory.empty()) directory = project;
    else if (directory.is_relative()) directory = std::filesystem::path(project) / directory;
    command.directory = directory.lexically_normal().wstring();
    NativeProcess::Child child;
    std::string error;
    if (!NativeProcess::spawn(command, true, child, error)) {
        { std::lock_guard lock(run->mutex); run->state.state = ActionState::Failed; run->state.error = error; }
        notify(); return;
    }
    auto update_urls = [&] {
        run->state.urls = action.server ? run->detector.urls() : std::vector<LocalUrl>{};
        if (!action.manual_url.empty()) {
            const auto manual = *LocalUrlDetector::validate(action.manual_url);
            if (std::none_of(run->state.urls.begin(), run->state.urls.end(), [&](const auto& u) { return u.url == manual.url; }))
                run->state.urls.push_back(manual);
        }
    };
    {
        std::lock_guard lock(run->mutex);
        run->state.state = ActionState::Running; run->state.process_id = child.pid;
        update_urls();
    }
    notify();
    std::thread reader([&] {
        char buffer[4096]; DWORD count = 0;
        while (ReadFile(child.output.get(), buffer, sizeof(buffer), &count, nullptr) && count) {
            {
                std::lock_guard lock(run->mutex);
                run->detector.append(std::string_view(buffer, count));
                run->state.output = run->detector.output(); update_urls();
            }
            notify();
        }
    });
    HANDLE waits[] = {child.process.get(), run->stop_event.get()};
    const auto waited = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
    const bool stopped = waited == WAIT_OBJECT_0 + 1;
    bool forced = false;
    if (stopped) {
        forced = NativeProcess::stop_tree(child, signal_helper);
    } else if (NativeProcess::has_processes(child.job.get())) {
        forced = true; TerminateJobObject(child.job.get(), 1);
    }
    DWORD code = 1; GetExitCodeProcess(child.process.get(), &code);
    child.job.reset();
    reader.join();
    {
        std::lock_guard lock(run->mutex);
        run->detector.flush(); run->state.output = run->detector.output(); update_urls();
        run->state.exit_code = code; run->state.forced_stop = forced;
        run->state.state = stopped ? ActionState::Stopped : (code == 0 ? ActionState::Completed : ActionState::Failed);
        if (!stopped && code != 0) run->state.error = "Command exited with code " + std::to_string(code) + ".";
    }
    notify();
}
