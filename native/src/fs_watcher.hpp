#pragma once

#include <string>
#include <functional>
#include <thread>
#include <atomic>
#include <windows.h>

class FsWatcher {
public:
    using ChangeCallback = std::function<void()>;
    using StatusCallback = std::function<void(bool, const std::string&)>;

    explicit FsWatcher(ChangeCallback callback, StatusCallback status = {});
    ~FsWatcher();

    void start(const std::wstring& directory_path);
    void stop();

private:
    ChangeCallback on_change;
    StatusCallback on_status;
    std::wstring watch_path;
    std::atomic<bool> is_running{false};
    std::thread watcher_thread;
    HANDLE stop_event = NULL;

    void watch_loop();
};
