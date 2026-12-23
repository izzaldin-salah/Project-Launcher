#include "process_manager.hpp"
#include "ide_launcher.hpp"
#include "win32_utils.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)
int main() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    wchar_t self[32768]{}; GetModuleFileNameW(nullptr, self, 32768);
    const auto helper = (std::filesystem::path(self).parent_path() / "process_fixture.exe").wstring();
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        (L"process space \u0645\u0634\u0631\u0648\u0639 " + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(root);
    auto captured = ProcessRunner::capture({helper, {L"--fail"}, root.wstring(), {}, {}}, std::chrono::seconds(2));
    CHECK(captured.exit_code == 17 && captured.output.find("controlled failure") != std::string::npos);
    captured = ProcessRunner::capture({helper, {L"--hang"}, root.wstring(), {}, {}}, std::chrono::milliseconds(120));
    CHECK(captured.timed_out);
    std::string error;
    ProcessManager manager([](const auto&) {}, helper);
    QuickAction action{"test-1", "Server", IDELauncher::quote_argument(helper) + L" --output --lots", L"", true, true, ""};
    CHECK(manager.start("one", root.wstring(), action, error));
    CHECK(!manager.start("one", root.wstring(), action, error));
    CHECK(manager.start("two", root.wstring(), action, error));
    auto await = [&](const std::string& key, auto predicate, int milliseconds = 5000) {
        for (int elapsed = 0; elapsed < milliseconds; elapsed += 10) {
            if (predicate(manager.snapshot(key))) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    CHECK(await("one", [](const auto& s) { return s.state == ActionState::Running && !s.urls.empty(); }));
    CHECK(await("two", [](const auto& s) { return s.state == ActionState::Running && !s.urls.empty(); }));
    CHECK(manager.active_count() == 2);
    CHECK(manager.snapshot("one").preferred_url()->url == "http://localhost:54321");
    CHECK(manager.snapshot("one").output.size() <= LocalUrlDetector::output_limit);
    manager.stop("one");
    CHECK(await("one", [](const auto& s) { return s.state == ActionState::Stopped; }));
    CHECK(manager.snapshot("two").active());
    manager.stop("two");
    CHECK(await("two", [](const auto& s) { return s.state == ActionState::Stopped; }));
    const auto pid_file = root / "child.pid";
    action.command = IDELauncher::quote_argument(helper) + L" --tree " + IDELauncher::quote_argument(pid_file.wstring());
    CHECK(manager.start("tree", root.wstring(), action, error));
    for (int i = 0; i < 300 && !std::filesystem::exists(pid_file); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    DWORD pid = 0; { std::ifstream stream(pid_file); stream >> pid; }
    CHECK(pid != 0);
    const auto descendant = OpenProcess(SYNCHRONIZE, FALSE, pid);
    CHECK(descendant);
    manager.stop("tree");
    CHECK(await("tree", [](const auto& s) { return s.state == ActionState::Stopped; }));
    CHECK(WaitForSingleObject(descendant, 2000) == WAIT_OBJECT_0); CloseHandle(descendant);
    auto wait_file = [&](const auto& file) {
        for (int i = 0; i < 300; ++i) {
            if (std::filesystem::exists(file)) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    const auto ignored_ready = root / "ignored.ready";
    action.command = IDELauncher::quote_argument(helper) + L" --tree-ignore " +
        IDELauncher::quote_argument((root / "ignored.pid").wstring()) + L" " + IDELauncher::quote_argument(ignored_ready.wstring());
    CHECK(manager.start("ignore", root.wstring(), action, error) && wait_file(ignored_ready));
    manager.stop("ignore");
    CHECK(await("ignore", [](const auto& s) { return s.state == ActionState::Stopped; }));
    CHECK(manager.snapshot("ignore").forced_stop);
    const auto marker = root / "graceful.marker", ready = root / "graceful.ready";
    action.command = IDELauncher::quote_argument(helper) + L" --tree-graceful " +
        IDELauncher::quote_argument((root / "graceful.pid").wstring()) + L" " + IDELauncher::quote_argument(marker.wstring()) +
        L" " + IDELauncher::quote_argument(ready.wstring());
    CHECK(manager.start("graceful", root.wstring(), action, error) && wait_file(ready));
    manager.stop("graceful");
    CHECK(await("graceful", [](const auto& s) { return s.state == ActionState::Stopped; }));
    CHECK(std::filesystem::exists(marker) && !manager.snapshot("graceful").forced_stop);
    CHECK(manager.snapshot("one", false).output.empty());
    // Full manager destruction stops descendants, not just the root process.
    const auto exit_pid = root / "on-exit.pid";
    HANDLE on_exit = nullptr;
    {
        ProcessManager closing([](const auto&) {}, helper);
        action.command = IDELauncher::quote_argument(helper) + L" --tree " + IDELauncher::quote_argument(exit_pid.wstring());
        CHECK(closing.start("shutdown", root.wstring(), action, error) && wait_file(exit_pid));
        DWORD child_id = 0; { std::ifstream file(exit_pid); file >> child_id; }
        on_exit = OpenProcess(SYNCHRONIZE, FALSE, child_id); CHECK(on_exit);
    }
    CHECK(WaitForSingleObject(on_exit, 2000) == WAIT_OBJECT_0); CloseHandle(on_exit);
    action.command = L"command-that-does-not-exist-project-launcher";
    CHECK(manager.start("missing", root.wstring(), action, error));
    CHECK(await("missing", [](const auto& s) { return s.state == ActionState::Failed && s.exit_code != 0; }));
    action.command = IDELauncher::quote_argument(helper);
    CHECK(manager.start("one", root.wstring(), action, error));
    CHECK(await("one", [](const auto& s) { return s.state == ActionState::Completed && s.urls.empty(); }));
    std::filesystem::remove_all(root);
    std::cout << "PASS: captured output/timeouts, duplicate prevention, concurrency, URL/reset, owned process-tree stop and failures\n";
}
