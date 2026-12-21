#include "app_updater.hpp"
#include "win32_utils.hpp"
#include <nlohmann/json.hpp>
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>

#ifndef LAUNCHER_APP_VERSION
#define LAUNCHER_APP_VERSION "1.5.2"
#endif

#ifndef LAUNCHER_GITHUB_REPO
#define LAUNCHER_GITHUB_REPO "izzaldin-salah/Project-Launcher"
#endif

namespace {
constexpr const char* kInstallerAssetName = "Launchdeck-Setup-Windows-x64.exe";
constexpr const char* kChecksumsAssetName = "SHA256SUMS.txt";
constexpr const char* kPortableAssetName = "ProjectLauncher-Windows-x64.zip";
constexpr const wchar_t* kInnoUninstallSubkey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{8F3B9C1A-4D2E-4A7B-9E61-3C8D5F2A1B90}_is1";
constexpr std::size_t kMaxApiBytes = 2 * 1024 * 1024;          // 2 MB cap for JSON / checksums
constexpr std::uint64_t kMaxInstallerBytes = 256ULL * 1024 * 1024; // 256 MB safety cap

struct WinHttpHandle {
    HINTERNET h = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : h(handle) {}
    ~WinHttpHandle() { if (h) WinHttpCloseHandle(h); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    WinHttpHandle(WinHttpHandle&& other) noexcept : h(other.h) { other.h = nullptr; }
    WinHttpHandle& operator=(WinHttpHandle&& other) noexcept {
        if (this != &other) {
            if (h) WinHttpCloseHandle(h);
            h = other.h;
            other.h = nullptr;
        }
        return *this;
    }
    explicit operator bool() const { return h != nullptr; }
};

std::string ascii_lower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) out.push_back(static_cast<char>(std::tolower(ch)));
    return out;
}

std::string trim_copy(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

bool is_trusted_host_lower(const std::string& host) {
    return host == "api.github.com"
        || host == "github.com"
        || host == "objects.githubusercontent.com"
        || host == "release-assets.githubusercontent.com"
        || host == "github-releases.githubusercontent.com";
}

struct RedirectGuard {
    std::atomic_bool blocked{false};
};

void CALLBACK winhttp_redirect_guard(HINTERNET hInternet, DWORD_PTR dwContext, DWORD dwInternetStatus,
                                     LPVOID lpvStatusInformation, DWORD dwStatusInformationLength) {
    if (dwInternetStatus != WINHTTP_CALLBACK_STATUS_REDIRECT || !dwContext || !lpvStatusInformation) return;
    auto* guard = reinterpret_cast<RedirectGuard*>(dwContext);
    const wchar_t* raw = static_cast<const wchar_t*>(lpvStatusInformation);
    const size_t wchar_count = dwStatusInformationLength / sizeof(wchar_t);
    std::wstring redirected(raw, wcsnlen(raw, wchar_count));
    if (!AppUpdater::is_trusted_github_url(Win32Utils::to_utf8(redirected))) {
        guard->blocked.store(true);
        WinHttpCloseHandle(hInternet);
    }
}

struct ParsedUrl {
    std::wstring host;
    std::wstring path_and_query;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
};

bool crack_trusted_url(const std::string& url, ParsedUrl& out) {
    if (!AppUpdater::is_trusted_github_url(url)) return false;
    const std::wstring wide = Win32Utils::to_wstring(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = static_cast<DWORD>(-1);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &uc)) return false;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS || uc.dwHostNameLength == 0) return false;
    out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
    out.path_and_query.assign(uc.lpszUrlPath ? uc.lpszUrlPath : L"/", uc.dwUrlPathLength);
    if (out.path_and_query.empty()) out.path_and_query = L"/";
    if (uc.lpszExtraInfo && uc.dwExtraInfoLength > 0) {
        out.path_and_query.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }
    out.port = uc.nPort ? uc.nPort : INTERNET_DEFAULT_HTTPS_PORT;
    return true;
}

bool winhttp_open_request(const ParsedUrl& parsed, const wchar_t* accept_header,
                          WinHttpHandle& session, WinHttpHandle& connect, WinHttpHandle& request,
                          RedirectGuard& guard, std::string& out_error) {
    const std::wstring ua = L"Launchdeck/" + Win32Utils::to_wstring(AppUpdater::current_version()) + L" (Windows)";
    session = WinHttpHandle(WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        // Fallback for older environments if automatic proxy lookup fails
        session = WinHttpHandle(WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    }
    if (!session) {
        out_error = "Could not initialize Windows HTTP client.";
        return false;
    }
    WinHttpSetTimeouts(session.h, 8000, 10000, 15000, 25000);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));

    connect = WinHttpHandle(WinHttpConnect(session.h, parsed.host.c_str(), parsed.port, 0));
    if (!connect) {
        out_error = "Could not connect to GitHub.";
        return false;
    }
    request = WinHttpHandle(WinHttpOpenRequest(connect.h, L"GET", parsed.path_and_query.c_str(),
                                               nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               WINHTTP_FLAG_SECURE));
    if (!request) {
        out_error = "Could not create HTTPS request.";
        return false;
    }
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));
    DWORD_PTR ctx = reinterpret_cast<DWORD_PTR>(&guard);
    WinHttpSetOption(request.h, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, sizeof(ctx));
    WinHttpSetStatusCallback(request.h, winhttp_redirect_guard, WINHTTP_CALLBACK_FLAG_REDIRECT, 0);

    if (accept_header && *accept_header) {
        WinHttpAddRequestHeaders(request.h, accept_header, static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD);
    }

    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, ctx)
        || !WinHttpReceiveResponse(request.h, nullptr)) {
        if (guard.blocked.load()) {
            out_error = "Blocked redirect to an untrusted host.";
            request.h = nullptr; // Already closed in callback
            return false;
        }
        out_error = "Could not reach GitHub. Check your internet connection.";
        return false;
    }

    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX)) {
        out_error = "Invalid response from GitHub.";
        return false;
    }
    if (status == 403 || status == 429) {
        out_error = "GitHub rate limit reached. Try again later.";
        return false;
    }
    if (status < 200 || status >= 300) {
        out_error = "GitHub returned HTTP " + std::to_string(status) + ".";
        return false;
    }
    return true;
}

bool default_http_get_text(const std::string& url, std::string& out_body, std::string& out_error) {
    ParsedUrl parsed;
    if (!crack_trusted_url(url, parsed)) {
        out_error = "Rejected untrusted update URL.";
        return false;
    }
    WinHttpHandle session, connect, request;
    RedirectGuard guard;
    if (!winhttp_open_request(parsed,
                              L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n",
                              session, connect, request, guard, out_error)) {
        return false;
    }

    out_body.clear();
    std::array<char, 16384> buffer{};
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) {
            out_error = "Connection interrupted while checking for updates.";
            return false;
        }
        if (available == 0) break;
        const DWORD to_read = static_cast<DWORD>(std::min<DWORD>(available, static_cast<DWORD>(buffer.size())));
        DWORD read_bytes = 0;
        if (!WinHttpReadData(request.h, buffer.data(), to_read, &read_bytes)) {
            out_error = "Connection interrupted while reading update metadata.";
            return false;
        }
        if (read_bytes == 0) break;
        if (out_body.size() + read_bytes > kMaxApiBytes) {
            out_error = "Update metadata response was unexpectedly large.";
            return false;
        }
        out_body.append(buffer.data(), read_bytes);
    }
    return true;
}

bool default_http_download_file(const std::string& url, const std::filesystem::path& dest,
                                const AppUpdater::ProgressCallback& progress,
                                const std::atomic_bool& cancel,
                                std::string& out_error) {
    ParsedUrl parsed;
    if (!crack_trusted_url(url, parsed)) {
        out_error = "Rejected untrusted download URL.";
        return false;
    }
    WinHttpHandle session, connect, request;
    RedirectGuard guard;
    if (!winhttp_open_request(parsed, L"Accept: application/octet-stream\r\n",
                              session, connect, request, guard, out_error)) {
        return false;
    }

    std::uint64_t total_size = 0;
    wchar_t len_buf[64] = {};
    DWORD len_buf_size = sizeof(len_buf);
    if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                            len_buf, &len_buf_size, WINHTTP_NO_HEADER_INDEX)) {
        total_size = _wcstoui64(len_buf, nullptr, 10);
    }
    if (total_size > kMaxInstallerBytes) {
        out_error = "Installer file exceeds maximum expected size.";
        return false;
    }

    std::error_code ec;
    if (!dest.parent_path().empty()) std::filesystem::create_directories(dest.parent_path(), ec);
    HANDLE file = CreateFileW(dest.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        out_error = "Could not create temporary update file.";
        return false;
    }

    std::vector<char> buffer(65536);
    std::uint64_t downloaded = 0;
    int last_reported_pct = -1;
    auto last_report_time = std::chrono::steady_clock::now();
    bool ok = true;

    while (!cancel.load()) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) {
            out_error = "Download interrupted.";
            ok = false;
            break;
        }
        if (available == 0) break;
        const DWORD to_read = static_cast<DWORD>(std::min<DWORD>(available, static_cast<DWORD>(buffer.size())));
        DWORD read_bytes = 0;
        if (!WinHttpReadData(request.h, buffer.data(), to_read, &read_bytes)) {
            out_error = "Download interrupted.";
            ok = false;
            break;
        }
        if (read_bytes == 0) break;
        if (downloaded + read_bytes > kMaxInstallerBytes) {
            out_error = "Installer download exceeded maximum allowed size.";
            ok = false;
            break;
        }
        DWORD written = 0;
        if (!WriteFile(file, buffer.data(), read_bytes, &written, nullptr) || written != read_bytes) {
            out_error = "Could not write installer to disk.";
            ok = false;
            break;
        }
        downloaded += read_bytes;
        if (progress) {
            const int pct = total_size > 0
                ? static_cast<int>(std::min<std::uint64_t>(100, (downloaded * 100ULL) / total_size))
                : 0;
            const auto now = std::chrono::steady_clock::now();
            if (pct != last_reported_pct
                || std::chrono::duration_cast<std::chrono::milliseconds>(now - last_report_time).count() >= 120) {
                last_reported_pct = pct;
                last_report_time = now;
                progress(downloaded, total_size, pct);
            }
        }
    }

    if (ok && !cancel.load()) {
        FlushFileBuffers(file);
    }
    CloseHandle(file);

    if (cancel.load()) {
        DeleteFileW(dest.c_str());
        out_error = "Download cancelled.";
        return false;
    }
    if (!ok) {
        DeleteFileW(dest.c_str());
        return false;
    }
    if (downloaded == 0) {
        DeleteFileW(dest.c_str());
        out_error = "Downloaded installer was empty.";
        return false;
    }
    if (progress) progress(downloaded, total_size > 0 ? total_size : downloaded, 100);
    return true;
}

std::string sanitize_version_for_filename(const std::string& ver) {
    std::string out;
    for (unsigned char ch : ver) {
        if (std::isalnum(ch) || ch == '.' || ch == '-' || ch == '_') out.push_back(static_cast<char>(ch));
    }
    return out.empty() ? "latest" : out;
}

bool query_inno_install_dir(HKEY root_key, std::wstring& out_dir) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root_key, kInnoUninstallSubkey, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t buf[32768] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    const LONG rc = RegQueryValueExW(key, L"InstallLocation", nullptr, &type,
                                     reinterpret_cast<LPBYTE>(buf), &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
    out_dir = Win32Utils::normalize_path(buf);
    return !out_dir.empty();
}
} // namespace

namespace AppUpdater {

std::string current_version() {
    std::string ver = LAUNCHER_APP_VERSION;
    if (!ver.empty() && (ver[0] == 'v' || ver[0] == 'V')) ver.erase(ver.begin());
    return ver;
}

std::string github_repo() {
    return LAUNCHER_GITHUB_REPO;
}

std::string latest_release_api_url() {
    return "https://api.github.com/repos/" + github_repo() + "/releases/latest";
}

std::string releases_page_url() {
    return "https://github.com/" + github_repo() + "/releases";
}

bool parse_version(std::string_view raw, SemVer& out) {
    std::string s = trim_copy(raw);
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(s.begin());
    if (s.empty()) return false;

    bool prerelease = false;
    const auto dash = s.find('-');
    if (dash != std::string::npos) {
        prerelease = true;
        s = s.substr(0, dash);
    }
    const auto plus = s.find('+');
    if (plus != std::string::npos) {
        s = s.substr(0, plus);
    }
    if (s.empty()) return false;

    std::vector<int> parts;
    size_t pos = 0;
    while (pos <= s.size()) {
        const size_t dot = s.find('.', pos);
        const std::string token = dot == std::string::npos ? s.substr(pos) : s.substr(pos, dot - pos);
        if (token.empty() || token.size() > 9) return false;
        int val = 0;
        for (unsigned char ch : token) {
            if (!std::isdigit(ch)) return false;
            val = val * 10 + (ch - '0');
        }
        parts.push_back(val);
        if (dot == std::string::npos) break;
        pos = dot + 1;
        if (parts.size() > 4) return false;
    }
    if (parts.empty()) return false;
    out.major = parts[0];
    out.minor = parts.size() > 1 ? parts[1] : 0;
    out.patch = parts.size() > 2 ? parts[2] : 0;
    out.prerelease = prerelease;
    return true;
}

bool is_newer_version(std::string_view latest, std::string_view current) {
    SemVer a{}, b{};
    if (!parse_version(latest, a) || !parse_version(current, b)) return false;
    if (a.major != b.major) return a.major > b.major;
    if (a.minor != b.minor) return a.minor > b.minor;
    if (a.patch != b.patch) return a.patch > b.patch;
    // Stable release is newer than a prerelease of the same numeric version
    return !a.prerelease && b.prerelease;
}

bool is_trusted_github_url(const std::string& url) {
    if (url.size() < 12 || url.size() > 2048) return false;
    for (unsigned char ch : url) {
        if (ch <= 0x20 || ch == 0x7F) return false;
    }
    const std::wstring wide = Win32Utils::to_wstring(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = static_cast<DWORD>(-1);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &uc)) return false;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS || uc.dwHostNameLength == 0) return false;
    if (uc.nPort != 0 && uc.nPort != INTERNET_DEFAULT_HTTPS_PORT) return false;
    const std::string host = ascii_lower(Win32Utils::to_utf8(std::wstring(uc.lpszHostName, uc.dwHostNameLength)));
    return is_trusted_host_lower(host);
}

bool parse_release_json(const std::string& json_body, UpdateReleaseInfo& out, std::string& out_error) {
    try {
        const auto j = nlohmann::json::parse(json_body);
        if (!j.is_object()) {
            out_error = "Malformed GitHub release response.";
            return false;
        }
        if (j.value("draft", false) || j.value("prerelease", false)) {
            out_error = "No stable release available.";
            return false;
        }
        const std::string tag = j.contains("tag_name") && j["tag_name"].is_string()
            ? trim_copy(j["tag_name"].get<std::string>()) : "";
        SemVer parsed{};
        if (!parse_version(tag, parsed)) {
            out_error = "Release tag is not a valid version.";
            return false;
        }

        UpdateReleaseInfo info;
        info.tag_name = tag;
        info.version = std::to_string(parsed.major) + "." + std::to_string(parsed.minor) + "." + std::to_string(parsed.patch);
        if (j.contains("html_url") && j["html_url"].is_string()) {
            const auto html = j["html_url"].get<std::string>();
            if (is_trusted_github_url(html)) info.release_url = html;
        }
        if (info.release_url.empty()) info.release_url = releases_page_url();

        if (j.contains("body") && j["body"].is_string()) {
            info.notes = trim_copy(j["body"].get<std::string>());
            if (info.notes.size() > 2000) info.notes.resize(2000);
        }

        if (j.contains("assets") && j["assets"].is_array()) {
            for (const auto& asset : j["assets"]) {
                if (!asset.is_object()) continue;
                if (!asset.contains("name") || !asset["name"].is_string()) continue;
                if (!asset.contains("browser_download_url") || !asset["browser_download_url"].is_string()) continue;
                const std::string name = asset["name"].get<std::string>();
                const std::string url = asset["browser_download_url"].get<std::string>();
                if (!is_trusted_github_url(url)) continue;

                const std::string lower_name = ascii_lower(name);
                if (lower_name == ascii_lower(kInstallerAssetName)) {
                    info.installer_url = url;
                    if (asset.contains("size") && asset["size"].is_number_unsigned()) {
                        info.installer_size = asset["size"].get<std::uint64_t>();
                    }
                } else if (lower_name == ascii_lower(kChecksumsAssetName)) {
                    info.checksums_url = url;
                } else if (lower_name == ascii_lower(kPortableAssetName)) {
                    info.portable_url = url;
                }
            }
        }

        out = std::move(info);
        return true;
    } catch (...) {
        out_error = "Could not parse GitHub release metadata.";
        return false;
    }
}

bool parse_sha256sums(const std::string& content, std::string_view target_filename, std::string& out_hex) {
    const std::string want = ascii_lower(target_filename);
    std::istringstream iss(content);
    std::string line;
    while (std::getline(iss, line)) {
        line = trim_copy(line);
        if (line.empty() || line[0] == '#') continue;
        // Format: "<64-hex> *filename" or "<64-hex>  filename"
        size_t sep = 0;
        while (sep < line.size() && !std::isspace(static_cast<unsigned char>(line[sep]))) ++sep;
        if (sep != 64) continue;
        std::string hash = line.substr(0, 64);
        bool hex_ok = true;
        for (char& ch : hash) {
            if (!std::isxdigit(static_cast<unsigned char>(ch))) { hex_ok = false; break; }
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        if (!hex_ok) continue;

        std::string rest = trim_copy(line.substr(sep));
        if (!rest.empty() && rest[0] == '*') rest.erase(rest.begin());
        // Strip optional "./" prefix
        if (rest.rfind("./", 0) == 0) rest.erase(0, 2);
        if (ascii_lower(rest) == want) {
            out_hex = std::move(hash);
            return true;
        }
    }
    return false;
}

bool compute_file_sha256(const std::filesystem::path& file_path, std::string& out_hex, std::string& out_error) {
    HANDLE file = CreateFileW(file_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        out_error = "Could not open downloaded file for verification.";
        return false;
    }

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD hash_len = 0, cb_data = 0;
    bool ok = false;

    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))
        && BCRYPT_SUCCESS(BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hash_len),
                                            sizeof(hash_len), &cb_data, 0))
        && hash_len == 32
        && BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0))) {
        std::vector<unsigned char> buffer(65536);
        bool read_ok = true;
        for (;;) {
            DWORD bytes_read = 0;
            if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes_read, nullptr)) {
                read_ok = false;
                break;
            }
            if (bytes_read == 0) break;
            if (!BCRYPT_SUCCESS(BCryptHashData(hash, buffer.data(), bytes_read, 0))) {
                read_ok = false;
                break;
            }
        }
        std::array<unsigned char, 32> digest{};
        if (read_ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0))) {
            static constexpr char kHex[] = "0123456789abcdef";
            out_hex.clear();
            out_hex.reserve(64);
            for (unsigned char b : digest) {
                out_hex.push_back(kHex[b >> 4]);
                out_hex.push_back(kHex[b & 0x0F]);
            }
            ok = true;
        }
    }

    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);

    if (!ok) out_error = "SHA-256 verification failed to read or hash installer.";
    return ok;
}

bool is_installed_via_installer() {
    wchar_t exe_path[32768] = {};
    const DWORD len = GetModuleFileNameW(nullptr, exe_path, 32767);
    if (len == 0 || len >= 32767) return false;
    const std::wstring exe_dir = Win32Utils::normalize_path(std::filesystem::path(exe_path).parent_path().wstring());
    if (exe_dir.empty()) return false;

    std::wstring install_dir;
    if (query_inno_install_dir(HKEY_CURRENT_USER, install_dir) && Win32Utils::same_path(exe_dir, install_dir)) {
        return true;
    }
    if (query_inno_install_dir(HKEY_LOCAL_MACHINE, install_dir) && Win32Utils::same_path(exe_dir, install_dir)) {
        return true;
    }
    return false;
}

std::filesystem::path updates_dir(const std::filesystem::path& config_dir) {
    return config_dir / L"updates";
}

void cleanup_old_updates(const std::filesystem::path& config_dir, const std::filesystem::path& keep_file) {
    const auto dir = updates_dir(config_dir);
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return;
    const std::wstring keep_norm = keep_file.empty() ? L"" : Win32Utils::normalize_path(keep_file.wstring());
    for (std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) { ec.clear(); continue; }
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec) || file_ec) continue;
        const std::wstring candidate = Win32Utils::normalize_path(it->path().wstring());
        if (!keep_norm.empty() && Win32Utils::same_path(candidate, keep_norm)) continue;
        DeleteFileW(it->path().c_str());
    }
}

UpdateCheckResult check_latest_release(const std::string& current_ver, const Hooks* hooks) {
    UpdateCheckResult res;
    std::string body;
    const bool fetched = (hooks && hooks->http_get_text)
        ? hooks->http_get_text(latest_release_api_url(), body, res.error)
        : default_http_get_text(latest_release_api_url(), body, res.error);
    if (!fetched) return res;

    if (!parse_release_json(body, res.release, res.error)) return res;
    res.ok = true;
    res.update_available = is_newer_version(res.release.version, current_ver);
    return res;
}

UpdateDownloadResult download_and_verify_installer(const UpdateReleaseInfo& release,
                                                   const std::filesystem::path& config_dir,
                                                   const ProgressCallback& progress,
                                                   const std::atomic_bool& cancel,
                                                   const Hooks* hooks) {
    UpdateDownloadResult res;
    if (release.installer_url.empty() || !is_trusted_github_url(release.installer_url)) {
        res.error = "This release does not include a Windows installer.";
        return res;
    }
    if (release.checksums_url.empty() || !is_trusted_github_url(release.checksums_url)) {
        res.error = "Release checksums (SHA256SUMS.txt) are missing.";
        return res;
    }

    // 1. Fetch SHA256SUMS.txt first so we fail fast before downloading ~35 MB if metadata is invalid
    std::string sums_text;
    const bool got_sums = (hooks && hooks->http_get_text)
        ? hooks->http_get_text(release.checksums_url, sums_text, res.error)
        : default_http_get_text(release.checksums_url, sums_text, res.error);
    if (!got_sums) {
        if (cancel.load()) res.cancelled = true;
        return res;
    }
    std::string expected_sha;
    if (!parse_sha256sums(sums_text, kInstallerAssetName, expected_sha)) {
        res.error = "Could not find installer checksum in SHA256SUMS.txt.";
        return res;
    }
    if (cancel.load()) {
        res.cancelled = true;
        res.error = "Download cancelled.";
        return res;
    }

    // 2. Prepare destination in %LOCALAPPDATA%\ProjectLauncher\updates
    const auto dir = updates_dir(config_dir);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        res.error = "Could not create updates folder.";
        return res;
    }
    const std::string ver_safe = sanitize_version_for_filename(release.version);
    const auto final_path = dir / ("Launchdeck-Setup-" + ver_safe + ".exe");
    const auto part_path = dir / ("Launchdeck-Setup-" + ver_safe + ".exe.part");

    // Reuse an already-downloaded file ONLY if its SHA-256 already matches!
    if (std::filesystem::is_regular_file(final_path, ec)) {
        std::string existing_sha, sha_err;
        if (compute_file_sha256(final_path, existing_sha, sha_err) && existing_sha == expected_sha) {
            if (progress) {
                const auto sz = std::filesystem::file_size(final_path, ec);
                progress(sz, sz, 100);
            }
            res.ok = true;
            res.installer_path = final_path;
            res.sha256 = existing_sha;
            return res;
        }
        DeleteFileW(final_path.c_str());
    }
    DeleteFileW(part_path.c_str());

    // 3. Stream installer to .part
    const bool downloaded = (hooks && hooks->http_download_file)
        ? hooks->http_download_file(release.installer_url, part_path, progress, cancel, res.error)
        : default_http_download_file(release.installer_url, part_path, progress, cancel, res.error);
    if (!downloaded) {
        DeleteFileW(part_path.c_str());
        if (cancel.load()) res.cancelled = true;
        return res;
    }

    // 4. Verify SHA-256 before renaming to .exe
    std::string actual_sha;
    if (!compute_file_sha256(part_path, actual_sha, res.error)) {
        DeleteFileW(part_path.c_str());
        return res;
    }
    if (actual_sha != expected_sha) {
        DeleteFileW(part_path.c_str());
        res.error = "Installer integrity check failed (SHA-256 mismatch).";
        return res;
    }

    if (!MoveFileExW(part_path.c_str(), final_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(part_path.c_str());
        res.error = "Could not finalize downloaded installer.";
        return res;
    }
    cleanup_old_updates(config_dir, final_path);

    res.ok = true;
    res.installer_path = final_path;
    res.sha256 = actual_sha;
    return res;
}

bool launch_installer(const std::filesystem::path& installer_path,
                      bool silent_relaunch,
                      std::string& out_error,
                      const Hooks* hooks) {
    if (hooks && hooks->launch_installer) {
        return hooks->launch_installer(installer_path, silent_relaunch, out_error);
    }
    std::error_code ec;
    if (installer_path.empty() || !std::filesystem::is_regular_file(installer_path, ec)) {
        out_error = "Downloaded installer file was not found.";
        return false;
    }
    std::wstring cmd = L"\"" + installer_path.wstring() + L"\"";
    if (silent_relaunch) {
        cmd += L" /SILENT /CLOSEAPPLICATIONS /NORESTART /RELAUNCH";
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');
    const std::wstring work_dir = installer_path.parent_path().wstring();
    if (!CreateProcessW(installer_path.c_str(), cmd_buf.data(), nullptr, nullptr, FALSE,
                        DETACHED_PROCESS, nullptr, work_dir.c_str(), &si, &pi)) {
        out_error = "Windows could not launch the installer (error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace AppUpdater
