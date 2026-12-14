#pragma once
#include "process_manager.hpp"
#include <condition_variable>
#include <deque>
#include <thread>

class TerminalLauncher {
public:
    using Completion = std::function<void(bool, std::string)>;
    TerminalLauncher();
    ~TerminalLauncher();
    bool launch(std::wstring directory, std::wstring executable, std::wstring arguments,
        std::wstring command, Completion completion, std::string shell = "powershell");
    static std::optional<ProcessCommand> prepare(const std::wstring& directory, const std::wstring& custom_executable,
        const std::wstring& arguments, const std::wstring& command, const std::wstring& windows_terminal, std::string& error,
        const std::string& shell = "powershell");
private:
    struct Request { std::wstring directory, executable, arguments, command; std::string shell; Completion completion; };
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Request> requests;
    bool stopping = false;
    std::thread worker;
    void run();
};
