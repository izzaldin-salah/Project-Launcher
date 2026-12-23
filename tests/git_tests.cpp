#include "git_status.hpp"
#include "win32_utils.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)
int main() {
    const auto git = ProcessRunner::find_executable(L"git.exe");
    CHECK(!git.empty());
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        (L"Git space \u0645\u0634\u0631\u0648\u0639 " + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(root / "repository");
    std::filesystem::create_directories(root / "plain");
    const auto directory = (root / "repository").wstring();
    auto command = [&](std::vector<std::wstring> arguments) {
        arguments.insert(arguments.begin(), {L"-c", L"core.hooksPath=NUL", L"-c", L"commit.gpgsign=false"});
        return ProcessRunner::capture({git, arguments, directory, {}, {}}, std::chrono::seconds(5));
    };
    CHECK(command({L"-c", L"init.templateDir=", L"init", L"-b", L"main"}).exit_code == 0);
    { std::ofstream file(root / "repository" / "hello.txt"); file << "initial\n"; }
    CHECK(command({L"add", L"hello.txt"}).exit_code == 0);
    CHECK(command({L"-c", L"user.name=Fixture", L"-c", L"user.email=fixture@example.invalid", L"commit", L"-m", L"initial"}).exit_code == 0);
    CHECK(command({L"remote", L"add", L"origin", L"git@github.com:izzaldin-salah/Project-Launcher.git"}).exit_code == 0);
    CHECK(GitStatusService::normalize_remote_url("https://github.com/org/repo.git") == "https://github.com/org/repo");
    CHECK(GitStatusService::normalize_remote_url("git@gitlab.com:team/app.git") == "https://gitlab.com/team/app");
    CHECK(GitStatusService::normalize_remote_url("ssh://git@bitbucket.org:22/team/app.git") == "https://bitbucket.org/team/app");
    CHECK(GitStatusService::normalize_remote_url("https://user:secret@github.com/org/repo.git") == "https://github.com/org/repo");
    CHECK(GitStatusService::normalize_remote_url("C:\\local\\repo").empty());
    CHECK(GitStatusService::remote_host_label("https://github.com/org/repo") == "GitHub");
    CHECK(GitStatusService::remote_host_label("https://gitlab.com/team/app") == "GitLab");
    CHECK(GitStatusService::remote_host_label("https://bitbucket.org/team/app") == "Bitbucket");
    auto status = GitStatusService::inspect(directory, git);
    CHECK(status.state == GitState::Repository && status.branch == "main" && status.changed == 0 && !status.detached);
    CHECK(status.remote_url == "https://github.com/izzaldin-salah/Project-Launcher" && status.remote_label == "GitHub");
    SetEnvironmentVariableW(L"GIT_DIR", L"C:\\absent-external-git-directory");
    SetEnvironmentVariableW(L"GIT_WORK_TREE", L"C:\\absent-external-working-tree");
    status = GitStatusService::inspect(directory, git);
    SetEnvironmentVariableW(L"GIT_DIR", nullptr); SetEnvironmentVariableW(L"GIT_WORK_TREE", nullptr);
    CHECK(status.state == GitState::Repository && status.branch == "main");
    { std::ofstream file(root / "repository" / "hello.txt", std::ios::app); file << "changed\n"; }
    status = GitStatusService::inspect(directory, git);
    CHECK(status.state == GitState::Repository && status.changed == 1);
    CHECK(command({L"checkout", L"--detach"}).exit_code == 0);
    status = GitStatusService::inspect(directory, git);
    CHECK(status.detached && status.branch == "Detached HEAD");
    CHECK(GitStatusService::inspect((root / "plain").wstring(), git).state == GitState::NotRepository);
    CHECK(GitStatusService::inspect(directory, L"C:\\absent-git-fixture.exe").state == GitState::Unavailable);
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<int> completions{0};
    {
        GitStatusService service([&](const auto&, const auto&) { ++completions; SetEvent(done); }, git);
        service.request(directory);
        CHECK(WaitForSingleObject(done, 5000) == WAIT_OBJECT_0);
        CHECK(service.snapshot(directory).changed == 1);
        ResetEvent(done); service.request(directory);
        CHECK(WaitForSingleObject(done, 100) == WAIT_TIMEOUT && completions == 1);
        service.request(directory, true);
        CHECK(WaitForSingleObject(done, 5000) == WAIT_OBJECT_0 && completions == 2);
    }
    CloseHandle(done);
    wchar_t self[32768]{}; GetModuleFileNameW(nullptr, self, 32768);
    const auto helper = (std::filesystem::path(self).parent_path() / "process_fixture.exe").wstring();
    const auto suffix = std::to_wstring(GetCurrentProcessId());
    const auto started_name = L"Local\\Launcher-git-start-" + suffix, release_name = L"Local\\Launcher-git-release-" + suffix;
    HANDLE started = CreateEventW(nullptr, FALSE, FALSE, started_name.c_str());
    HANDLE release = CreateEventW(nullptr, TRUE, FALSE, release_name.c_str());
    done = CreateEventW(nullptr, TRUE, FALSE, nullptr); completions = 0;
    SetEnvironmentVariableW(L"LAUNCHER_GIT_STARTED", started_name.c_str());
    SetEnvironmentVariableW(L"LAUNCHER_GIT_RELEASE", release_name.c_str());
    {
        GitStatusService service([&](const auto&, const auto&) { if (++completions == 2) SetEvent(done); }, helper);
        service.request(directory);
        CHECK(WaitForSingleObject(started, 5000) == WAIT_OBJECT_0);
        service.request(directory, true); service.request(directory, true);
        SetEvent(release);
        CHECK(WaitForSingleObject(done, 5000) == WAIT_OBJECT_0 && completions == 2);
    }
    SetEnvironmentVariableW(L"LAUNCHER_GIT_STARTED", nullptr); SetEnvironmentVariableW(L"LAUNCHER_GIT_RELEASE", nullptr);
    CloseHandle(started); CloseHandle(release); CloseHandle(done);
    CHECK(root.parent_path() == std::filesystem::current_path() / ".test-fixtures");
    // Git marks object files read-only on Windows. Only clear attributes in
    // this test's newly-created fixture, not any user repository.
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
        if (entry.is_regular_file()) SetFileAttributesW(entry.path().c_str(), FILE_ATTRIBUTE_NORMAL);
    std::filesystem::remove_all(root);
    std::cout << "PASS: real Git clean/modified/detached/non-repository/missing tool, asynchronous cached refresh\n";
}
