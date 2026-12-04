#include "process_manager.hpp"
#include "http_probe.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)
int main() {
    if (ProcessRunner::find_executable(L"cargo.exe").empty() || ProcessRunner::find_executable(L"rustc.exe").empty()) {
        std::cout << "SKIP: Rust/Cargo not installed or provided in test PATH\n"; return 77;
    }
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        (L"Rust space & \u0645\u0634\u0631\u0648\u0639 " + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(root / "src");
    { std::ofstream file(root / "Cargo.toml"); file << "[package]\nname=\"launcher_owned_fixture\"\nversion=\"0.1.0\"\nedition=\"2021\"\n[workspace]\n"; }
    { std::ofstream file(root / "src/main.rs"); file << R"RS(
use std::net::TcpListener;
use std::io::{Read, Write};
fn main() {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    println!("RUST_PID {}", std::process::id());
    println!("\x1b[36mLocal: http://{}\x1b[0m", listener.local_addr().unwrap());
    std::io::stdout().flush().unwrap();
    for connection in listener.incoming() {
        let mut connection = connection.unwrap();
        let mut request = [0u8; 4096];
        let _ = connection.read(&mut request);
        let body = format!("owned-rust:{}", std::process::id());
        let _ = write!(connection, "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}", body.len(), body);
    }
}
)RS"; }
    // No crates or network access; isolate Cargo config, cache and output.
    _wputenv_s(L"CARGO_HOME", (root / ".cargo-home").c_str());
    // The standalone GNU toolchain's linker rejects non-codepage object paths.
    // Keep compiler output ASCII while the actual project/CWD remains Unicode.
    const auto target = root.parent_path() / ("rust-target-" + std::to_string(GetCurrentProcessId()));
    _wputenv_s(L"CARGO_TARGET_DIR", target.c_str());
    _wputenv_s(L"CARGO_NET_OFFLINE", L"true");
    wchar_t self[32768]{}; GetModuleFileNameW(nullptr, self, 32768);
    const auto helper = (std::filesystem::path(self).parent_path() / "process_fixture.exe").wstring();
    std::string url, error;
    ProcessManager manager([](const auto&) {}, helper);
    QuickAction action{"rust-dev", "Rust local server", L"cargo run --offline --color always", L"", true, true, ""};
    CHECK(manager.start("rust", root.wstring(), action, error));
    auto await = [&](const std::string& key, auto predicate, std::chrono::seconds timeout = std::chrono::seconds(90)) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            const auto status = manager.snapshot(key);
            if (predicate(status)) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const auto status = manager.snapshot(key);
        std::cerr << "Timed out after " << timeout.count() << "s (state=" << static_cast<int>(status.state) << "): " << status.error << '\n' << status.output << '\n';
        return false;
    };
    CHECK(await("rust", [](const auto& s) { return s.preferred_url().has_value() || s.state == ActionState::Failed; }));
    const auto running = manager.snapshot("rust");
    if (!running.active()) std::cerr << running.error << '\n' << running.output << '\n';
    CHECK(running.active() && running.preferred_url() && running.preferred_url()->local);
    url = running.preferred_url()->url;
    CHECK(fixture_http(url).rfind("owned-rust:", 0) == 0);
    const auto marker = running.output.find("RUST_PID "); CHECK(marker != std::string::npos);
    const auto pid = static_cast<DWORD>(std::stoul(running.output.substr(marker + 9)));
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid); CHECK(process);
    manager.stop("rust");
    CHECK(await("rust", [](const auto& s) { return s.state == ActionState::Stopped; }, std::chrono::seconds(15)));
    CHECK(WaitForSingleObject(process, 3000) == WAIT_OBJECT_0); CloseHandle(process);
    CHECK(fixture_http(url).empty());
    { std::ofstream file(root / "src/main.rs"); file << "fn main() { deliberate_compile_error }\n"; }
    action.server = false; action.command = L"cargo build --offline --color always";
    CHECK(manager.start("invalid", root.wstring(), action, error));
    CHECK(await("invalid", [](const auto& s) { return s.state == ActionState::Failed; }, std::chrono::seconds(60)));
    const auto failure = manager.snapshot("invalid");
    CHECK(failure.exit_code != 0 && failure.output.find("error") != std::string::npos);
    CHECK(root.parent_path() == std::filesystem::current_path() / ".test-fixtures");
    std::filesystem::remove_all(root);
    CHECK(target.parent_path() == std::filesystem::current_path() / ".test-fixtures");
    std::filesystem::remove_all(target);
    std::cout << "PASS: real offline cargo run, dynamic-port Rust HTTP server, output/URL detection, stop/tree cleanup and compiler failure\n";
}
