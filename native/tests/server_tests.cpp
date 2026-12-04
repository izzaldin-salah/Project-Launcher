#include "process_manager.hpp"
#include <winhttp.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)
std::string probe(const std::string& url) {
    const auto colon = url.rfind(':');
    if (colon == std::string::npos) return {};
    const auto port = static_cast<INTERNET_PORT>(std::stoi(url.substr(colon + 1)));
    auto session = WinHttpOpen(L"ProjectLauncher isolated tests", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return {};
    WinHttpSetTimeouts(session, 400, 400, 400, 400);
    auto connection = WinHttpConnect(session, L"127.0.0.1", port, 0);
    auto request = connection ? WinHttpOpenRequest(connection, L"GET", L"/", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : nullptr;
    std::string result;
    if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        && WinHttpReceiveResponse(request, nullptr)) {
        char buffer[4096]{}; DWORD count = 0;
        while (WinHttpReadData(request, buffer, sizeof(buffer), &count) && count && result.size() < 4096) result.append(buffer, count);
    } else std::cerr << "HTTP probe " << url << " failed: " << GetLastError() << '\n';
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return result;
}
int main() {
    if (ProcessRunner::find_executable(L"node.exe").empty() || ProcessRunner::find_executable(L"npm.cmd").empty()) {
        std::cout << "SKIP: Node/npm not installed\n"; return 77;
    }
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        (L"npm space & \u0645\u0634\u0631\u0648\u0639 " + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(root);
    { std::ofstream file(root / "package.json"); file << R"({"name":"launcher-owned-fixture","version":"1.0.0","private":true,"scripts":{"dev":"node server.cjs","build":"node -e \"console.log('built')\""}})"; }
    { std::ofstream file(root / "server.cjs"); file << R"JS(
const http = require('http');
const server = http.createServer((req,res) => { res.end('owned-server:' + process.pid); });
server.listen(0, '127.0.0.1', () => {
 const port = server.address().port;
 console.log('NODE_PID ' + process.pid);
 console.error('controlled stderr');
 console.log('\x1b[32mNetwork: http://192.168.1.8:' + port + '\x1b[0m');
 console.log('\x1b[36mLocal: http://localhost:' + port + '\x1b[0m');
});
process.on('SIGBREAK', () => server.close(() => process.exit(0)));
)JS"; }
    { std::ofstream file(root / "user.npmrc"); }
    { std::ofstream file(root / "global.npmrc"); }
    _wputenv_s(L"NPM_CONFIG_USERCONFIG", (root / "user.npmrc").c_str());
    _wputenv_s(L"NPM_CONFIG_GLOBALCONFIG", (root / "global.npmrc").c_str());
    _wputenv_s(L"NPM_CONFIG_CACHE", (root / ".npm-cache").c_str());
    _wputenv_s(L"NPM_CONFIG_UPDATE_NOTIFIER", L"false");
    _wputenv_s(L"NPM_CONFIG_AUDIT", L"false"); _wputenv_s(L"NPM_CONFIG_FUND", L"false");
    wchar_t self[32768]{}; GetModuleFileNameW(nullptr, self, 32768);
    const auto helper = (std::filesystem::path(self).parent_path() / "process_fixture.exe").wstring();
    std::string first_url, second_url, error;
    HANDLE second_node = nullptr;
    {
        ProcessManager manager([](const auto&) {}, helper);
        QuickAction action{"npm-dev", "npm development server", L"npm run dev", L"", true, true, ""};
        CHECK(manager.start("first", root.wstring(), action, error));
        CHECK(!manager.start("first", root.wstring(), action, error));
        CHECK(manager.start("second", root.wstring(), action, error));
        auto wait = [&](const std::string& key, auto predicate) {
            for (int i = 0; i < 1200; ++i) {
                const auto status = manager.snapshot(key);
                if (predicate(status)) return true;
                if (status.state == ActionState::Failed) { std::cerr << status.error << '\n' << status.output << '\n'; return false; }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return false;
        };
        CHECK(wait("first", [](const auto& s) { return s.active() && s.preferred_url().has_value(); }));
        CHECK(wait("second", [](const auto& s) { return s.active() && s.preferred_url().has_value(); }));
        const auto first = manager.snapshot("first"), second = manager.snapshot("second");
        CHECK(first.preferred_url()->local && second.preferred_url()->local);
        first_url = first.preferred_url()->url; second_url = second.preferred_url()->url;
        CHECK(first_url != second_url && first.urls.size() == 2 && second.urls.size() == 2);
        const auto first_body = probe(first_url), second_body = probe(second_url);
        if (first_body.rfind("owned-server:", 0) != 0 || second_body.rfind("owned-server:", 0) != 0)
            std::cerr << first_url << " => " << first_body << '\n' << second_url << " => " << second_body << '\n' << first.output << '\n';
        CHECK(first_body.rfind("owned-server:", 0) == 0 && second_body.rfind("owned-server:", 0) == 0);
        const auto marker = second.output.find("NODE_PID "); CHECK(marker != std::string::npos);
        const auto node_pid = std::stoul(second.output.substr(marker + 9));
        second_node = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(node_pid)); CHECK(second_node);
        manager.stop("first");
        CHECK(wait("first", [](const auto& s) { return s.state == ActionState::Stopped; }));
        CHECK(probe(first_url).empty() && !probe(second_url).empty() && manager.snapshot("second").active());
        action.command = L"npm run build"; action.server = false;
        CHECK(manager.start("build", root.wstring(), action, error));
        CHECK(wait("build", [](const auto& s) { return s.state == ActionState::Completed && s.exit_code == 0; }));
        action.command = L"npm run missing-fixture-command";
        CHECK(manager.start("invalid", root.wstring(), action, error));
        bool failed = false;
        for (int i = 0; i < 600; ++i) {
            const auto status = manager.snapshot("invalid");
            if (status.state == ActionState::Failed) { failed = status.exit_code != 0 && !status.output.empty(); break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(failed);
        // second deliberately remains running: full launcher shutdown owns cleanup.
    }
    CHECK(WaitForSingleObject(second_node, 3000) == WAIT_OBJECT_0); CloseHandle(second_node);
    CHECK(probe(second_url).empty());
    CHECK(root.parent_path() == std::filesystem::current_path() / ".test-fixtures");
    std::filesystem::remove_all(root);
    std::cout << "PASS: real offline npm dev servers, distinct dynamic ports, HTTP/URL detection, independent stop, build/error and shutdown cleanup\n";
}
