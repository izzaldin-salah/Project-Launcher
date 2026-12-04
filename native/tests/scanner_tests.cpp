#include "project_scanner.hpp"
#include <windows.h>
#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <mutex>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << "\n"; return 1; } } while (0)
int main() {
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        ("scanner-" + std::to_string(GetCurrentProcessId()));
    CHECK(!std::filesystem::exists(root));
    std::filesystem::create_directories(root / "first" / "Old");
    std::filesystem::create_directories(root / "latest" / "Latest");
    std::mutex mutex;
    std::condition_variable changed;
    bool entered = false, release = false, complete = false, on_worker = false;
    std::vector<uint64_t> generations;
    std::string folder;
    const auto ui_thread = std::this_thread::get_id();
    {
        ProjectScanner scanner([&](uint64_t generation, auto items, auto) {
            std::unique_lock lock(mutex);
            on_worker = std::this_thread::get_id() != ui_thread;
            generations.push_back(generation);
            if (generation == 1) {
                entered = true; changed.notify_all();
                changed.wait(lock, [&] { return release; });
            }
            if (generation == 3) {
                folder = items.empty() ? "" : items.front().folder;
                complete = true; changed.notify_all();
            }
        });
        LauncherConfig config;
        config.projects_root = (root / "first").wstring();
        scanner.request(1, config);
        bool ready;
        { std::unique_lock lock(mutex); ready = changed.wait_for(lock, std::chrono::seconds(3), [&] { return entered; }); }
        // Always release the callback before checking an assertion or destroying it.
        config.projects_root = (root / "latest").wstring();
        scanner.request(2, config); scanner.request(3, config);
        { std::lock_guard lock(mutex); release = true; }
        changed.notify_all();
        CHECK(ready);
        { std::unique_lock lock(mutex); CHECK(changed.wait_for(lock, std::chrono::seconds(3), [&] { return complete; })); }
    }
    CHECK(on_worker && generations == std::vector<uint64_t>({1, 3}) && folder == "Latest");
    std::filesystem::remove_all(root);
    std::cout << "PASS: discovery runs on one worker and coalesces pending root changes\n";
}
