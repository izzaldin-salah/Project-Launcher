#pragma once
#include "process_manager.hpp"
#include <utility>

// Internal RAII/process creation shared by captured Git commands and actions.
namespace NativeProcess {
class Handle {
    HANDLE value = nullptr;
public:
    Handle() = default;
    explicit Handle(HANDLE h) : value(h == INVALID_HANDLE_VALUE ? nullptr : h) {}
    ~Handle() { reset(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    Handle& operator=(Handle&& other) noexcept { reset(std::exchange(other.value, nullptr)); return *this; }
    HANDLE get() const { return value; }
    explicit operator bool() const { return value != nullptr; }
    void reset(HANDLE h = nullptr) { if (value) CloseHandle(value); value = h; }
};
struct Child {
    Handle job, process, output;
    DWORD pid = 0;
    ~Child() { job.reset(); }
};
std::wstring command_line(const ProcessCommand&);
bool spawn(const ProcessCommand&, bool console, Child&, std::string& error);
bool graceful_stop(const std::wstring& helper, DWORD pid);
bool has_processes(HANDLE job);
bool stop_tree(Child&, const std::wstring& helper) noexcept;
}
