#include "fs_watcher.hpp"
#include <filesystem>
#include <vector>

FsWatcher::FsWatcher(ChangeCallback callback, StatusCallback status)
    : on_change(std::move(callback)), on_status(std::move(status)) {
    stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}
FsWatcher::~FsWatcher() {
    stop();
    if (stop_event) CloseHandle(stop_event);
}
void FsWatcher::start(const std::wstring& directory_path) {
    stop();
    watch_path = directory_path;
    if (!stop_event) {
        if (on_status) on_status(false, "Windows could not create a directory monitor.");
        return;
    }
    ResetEvent(stop_event);
    is_running = true;
    watcher_thread = std::thread(&FsWatcher::watch_loop, this);
}
void FsWatcher::stop() {
    is_running = false;
    if (stop_event) SetEvent(stop_event);
    if (watcher_thread.joinable()) watcher_thread.join();
}
void FsWatcher::watch_loop() {
    try {
        const auto target = std::filesystem::path(watch_path).lexically_normal();
        while (is_running) {
            std::error_code ec;
            auto directory = target;
            while (!directory.empty() && !std::filesystem::is_directory(directory, ec)) {
                const auto parent = directory.parent_path();
                if (parent == directory) { directory.clear(); break; }
                directory = parent;
            }
            HANDLE handle = CreateFileW(directory.c_str(), FILE_LIST_DIRECTORY,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
            if (handle == INVALID_HANDLE_VALUE) {
                if (on_status) on_status(false, "Directory monitor unavailable. Check the path and refresh to retry.");
                break;
            }
            const bool watching_target = directory == target;
            OVERLAPPED operation = {};
            operation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!operation.hEvent) {
                CloseHandle(handle);
                if (on_status) on_status(false, "Directory monitor could not be initialized.");
                break;
            }
            // DWORD alignment is required for FILE_NOTIFY_INFORMATION buffers.
            std::vector<DWORD> buffer(2048);
            bool reopen = false;
            bool reported = false;
            while (is_running && !reopen) {
                ResetEvent(operation.hEvent);
                if (!ReadDirectoryChangesW(handle, buffer.data(), static_cast<DWORD>(buffer.size() * sizeof(DWORD)),
                    FALSE, FILE_NOTIFY_CHANGE_DIR_NAME, nullptr, &operation, nullptr)) {
                    reopen = !std::filesystem::is_directory(directory, ec);
                    if (!reopen) {
                        if (on_status) on_status(false, "Windows could not monitor this folder. Refresh to retry.");
                        is_running = false;
                    }
                    break;
                }
                if (!reported) {
                    reported = true;
                    if (on_status) on_status(watching_target, watching_target ? "" : "Waiting for the projects directory to appear.");
                }
                HANDLE signals[] = {stop_event, operation.hEvent};
                const auto result = WaitForMultipleObjects(2, signals, FALSE, INFINITE);
                if (result != WAIT_OBJECT_0 + 1) break;
                DWORD transferred = 0;
                if (!GetOverlappedResult(handle, &operation, &transferred, FALSE)) {
                    reopen = !std::filesystem::is_directory(directory, ec);
                    if (!reopen) {
                        is_running = false;
                        if (on_status) on_status(false, "Directory monitoring stopped. Refresh to retry.");
                    }
                    break;
                }
                // Keep a read outstanding while coalescing additional root events.
                // No sleeps or filesystem polling are needed: scan requests coalesce.
                if (is_running && on_change) on_change();
                if (!watching_target) {
                    auto nearest = target;
                    while (!nearest.empty() && !std::filesystem::is_directory(nearest, ec)) {
                        const auto parent = nearest.parent_path();
                        if (parent == nearest) break;
                        nearest = parent;
                    }
                    reopen = nearest != directory;
                }
            }
            CancelIoEx(handle, &operation);
            DWORD transferred = 0;
            GetOverlappedResult(handle, &operation, &transferred, TRUE);
            CloseHandle(operation.hEvent);
            CloseHandle(handle);
            if (!reopen) break;
            // Rebind after target creation/deletion. A failed open exits with status;
            // it never enters an error-retry polling loop.
        }
    } catch (...) {
        if (on_status) on_status(false, "Directory monitoring stopped. Refresh to retry.");
    }
    is_running = false;
}
