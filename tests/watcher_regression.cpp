#include "fs_watcher.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>
#include <windows.h>
#include <condition_variable>
#include <fstream>
#include <mutex>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)

int main() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const auto missing = std::filesystem::current_path() / ".audit" / "missing-root";
    if (std::filesystem::exists(missing)) return 2;
    FsWatcher watcher([] {});
    // Failed asynchronous opens must remain safe to stop, restart and destroy.
    for (int i = 0; i < 3; ++i) {
        watcher.start(missing.wstring());
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        watcher.stop();
    }
    // Cancel an active overlapped read repeatedly to exercise its lifetime.
    for (int i = 0; i < 10; ++i) {
        watcher.start(std::filesystem::current_path().wstring());
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        watcher.stop();
    }
    const auto fixture = std::filesystem::current_path() / ".test-fixtures" /
        ("watcher-" + std::to_string(GetCurrentProcessId()));
    CHECK(!std::filesystem::exists(fixture));
    std::filesystem::create_directories(fixture);
    const auto target = fixture / "missing" / "leaf";
    std::mutex mutex;
    std::condition_variable changed;
    int events = 0, statuses = 0;
    bool active = false;
    auto await = [&](auto condition) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, std::chrono::seconds(3), condition);
    };
    {
        FsWatcher monitor([&] {
            { std::lock_guard lock(mutex); ++events; }
            changed.notify_all();
        }, [&](bool watching, const std::string&) {
            { std::lock_guard lock(mutex); active = watching; ++statuses; }
            changed.notify_all();
        });
        monitor.start(target.wstring());
        CHECK(await([&] { return statuses >= 1 && !active; }));
        std::filesystem::create_directory(target.parent_path());
        CHECK(await([&] { return statuses >= 2; }));
        std::filesystem::create_directory(target);
        CHECK(await([&] { return active; }));
        int before;
        { std::lock_guard lock(mutex); before = events; }
        { std::ofstream file(target / "build-output.txt"); file << "file writes should not rescan"; }
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        { std::lock_guard lock(mutex); CHECK(events == before); }
        std::filesystem::create_directory(target / "new-project");
        CHECK(await([&] { return events > before; }));
        { std::lock_guard lock(mutex); before = events; }
        std::filesystem::rename(target / "new-project", target / "renamed-project");
        CHECK(await([&] { return events > before; }));
        { std::lock_guard lock(mutex); before = events; }
        std::filesystem::remove(target / "renamed-project");
        CHECK(await([&] { return events > before; }));
        std::filesystem::remove(target / "build-output.txt");
        std::filesystem::remove(target);
        CHECK(await([&] { return !active; }));
        std::filesystem::create_directory(target);
        CHECK(await([&] { return active; }));
        monitor.stop();
    }
    std::filesystem::remove_all(fixture);
    std::cout << "PASS: watcher shutdown, ancestor recovery, create/rename/delete and ignoring file writes\n";
}
