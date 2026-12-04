#pragma once
#include <windows.h>
#include <winhttp.h>
#include <string>

// Only the isolated fixture's loopback address is requested; never use proxies.
inline std::string fixture_http(const std::string& url) {
    const auto colon = url.rfind(':');
    if (colon == std::string::npos) return {};
    const auto port = static_cast<INTERNET_PORT>(std::stoi(url.substr(colon + 1)));
    const auto session = WinHttpOpen(L"ProjectLauncher isolated tests", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return {};
    WinHttpSetTimeouts(session, 400, 400, 400, 400);
    const auto connection = WinHttpConnect(session, L"127.0.0.1", port, 0);
    const auto request = connection ? WinHttpOpenRequest(connection, L"GET", L"/", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : nullptr;
    std::string result;
    if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        && WinHttpReceiveResponse(request, nullptr)) {
        char buffer[4096]; DWORD count = 0;
        while (WinHttpReadData(request, buffer, sizeof(buffer), &count) && count && result.size() < 4096) result.append(buffer, count);
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return result;
}
