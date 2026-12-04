#include <winsock2.h>
#include <ws2tcpip.h>
#include "local_url.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>

std::optional<LocalUrl> LocalUrlDetector::validate(std::string value, bool allow_public) {
    if (value.size() > 2048 || value.find_first_of(" \t\r\n\"'<>\\") != std::string::npos ||
        std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; })) return {};
    const auto scheme_end = value.find("://");
    if (scheme_end == std::string::npos) return {};
    auto scheme = value.substr(0, scheme_end);
    std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return std::tolower(c); });
    if (scheme != "http" && scheme != "https") return {};
    const auto host_end = value.find_first_of("/?#", scheme_end + 3);
    const auto authority = value.substr(scheme_end + 3, host_end == std::string::npos ? host_end : host_end - scheme_end - 3);
    if (authority.empty() || authority.find('@') != std::string::npos) return {};
    std::string host, port;
    bool ipv6_local = false, ipv6_network = false, ipv6_unspecified = false;
    if (authority.front() == '[') {
        const auto end = authority.find(']');
        if (end == std::string::npos) return {};
        host = authority.substr(0, end + 1);
        if (end + 1 < authority.size()) {
            if (authority[end + 1] != ':') return {};
            port = authority.substr(end + 2);
            if (port.empty()) return {};
        }
        IN6_ADDR address{};
        if (InetPtonA(AF_INET6, host.substr(1, host.size() - 2).c_str(), &address) != 1) return {};
        const auto bytes = reinterpret_cast<const unsigned char*>(&address);
        ipv6_unspecified = std::all_of(bytes, bytes + 16, [](auto b) { return b == 0; });
        ipv6_local = ipv6_unspecified || (std::all_of(bytes, bytes + 15, [](auto b) { return b == 0; }) && bytes[15] == 1);
        const bool mapped = std::all_of(bytes, bytes + 10, [](auto b) { return b == 0; }) && bytes[10] == 255 && bytes[11] == 255;
        ipv6_local = ipv6_local || (mapped && bytes[12] == 127);
        ipv6_network = (bytes[0] & 0xfe) == 0xfc || (bytes[0] == 0xfe && (bytes[1] & 0xc0) == 0x80);
        if (mapped) ipv6_network = ipv6_network || bytes[12] == 10 || (bytes[12] == 192 && bytes[13] == 168)
            || (bytes[12] == 172 && bytes[13] >= 16 && bytes[13] <= 31) || (bytes[12] == 169 && bytes[13] == 254);
    } else {
        const auto colon = authority.find(':');
        host = authority.substr(0, colon);
        if (colon != std::string::npos) { port = authority.substr(colon + 1); if (port.empty()) return {}; }
        if (host.empty() || host.size() > 253 || !std::all_of(host.begin(), host.end(), [](unsigned char c) {
            return std::isalnum(c) || c == '.' || c == '-'; })) return {};
    }
    std::transform(host.begin(), host.end(), host.begin(), [](unsigned char c) { return std::tolower(c); });
    if (!port.empty()) {
        unsigned number = 0;
        const auto parsed = std::from_chars(port.data(), port.data() + port.size(), number);
        if (parsed.ec != std::errc{} || parsed.ptr != port.data() + port.size() || number == 0 || number > 65535) return {};
    }
    bool loopback = host == "localhost" || host == "0.0.0.0" || ipv6_local;
    bool network = ipv6_network;
    unsigned octets[4]{};
    size_t offset = 0;
    bool ipv4 = true;
    for (unsigned i = 0; i < 4; ++i) {
        const auto end = host.find('.', offset);
        const auto stop = end == std::string::npos ? host.size() : end;
        const auto parsed = std::from_chars(host.data() + offset, host.data() + stop, octets[i]);
        if (parsed.ec != std::errc{} || parsed.ptr != host.data() + stop || octets[i] > 255 ||
            (i < 3 && end == std::string::npos) || (i == 3 && end != std::string::npos)) { ipv4 = false; break; }
        offset = stop + 1;
    }
    if (ipv4) {
        loopback = loopback || octets[0] == 127;
        network = network || octets[0] == 10 || (octets[0] == 192 && octets[1] == 168)
            || (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31)
            || (octets[0] == 169 && octets[1] == 254);
    }
    if (!allow_public && !loopback && !network) return {};
    if (host == "0.0.0.0") host = "localhost";
    if (ipv6_unspecified) host = "[::1]";
    return LocalUrl{scheme + "://" + host + (port.empty() ? "" : ":" + port)
        + (host_end == std::string::npos ? "" : value.substr(host_end)), loopback};
}
void LocalUrlDetector::append(std::string_view bytes) {
    for (unsigned char c : bytes) {
        if (escape == Escape::Esc) { escape = c == '[' ? Escape::Csi : (c == ']' ? Escape::Osc : Escape::Plain); continue; }
        if (escape == Escape::Csi) { if (c >= 0x40 && c <= 0x7e) escape = Escape::Plain; continue; }
        if (escape == Escape::Osc) { if (c == 7) escape = Escape::Plain; else if (c == 27) escape = Escape::OscEsc; continue; }
        if (escape == Escape::OscEsc) { escape = c == '\\' ? Escape::Plain : Escape::Osc; continue; }
        if (c == 27) { escape = Escape::Esc; continue; }
        if (c < 32 && c != '\n' && c != '\r' && c != '\t') continue;
        recent += static_cast<char>(c);
        if (std::isspace(c) || c == '\"' || c == '<' || c == '>') finish_token();
        else { token += static_cast<char>(c); if (token.size() > 4096) token.erase(0, token.size() - 4096); }
    }
    if (recent.size() > output_limit) {
        auto begin = recent.size() - output_limit;
        while (begin < recent.size() && (static_cast<unsigned char>(recent[begin]) & 0xc0) == 0x80) ++begin;
        recent.erase(0, begin);
    }
}
void LocalUrlDetector::flush() { finish_token(); }
void LocalUrlDetector::finish_token() {
    auto lower = token;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
    const auto start = lower.find("http");
    if (start != std::string::npos) {
        auto value = token.substr(start);
        while (!value.empty()) {
            if (std::string_view(".,;'\"").find(value.back()) != std::string_view::npos) value.pop_back();
            else if (value.back() == ')' && std::count(value.begin(), value.end(), ')') > std::count(value.begin(), value.end(), '(')) value.pop_back();
            else break;
        }
        if (const auto url = validate(value, false); url && found.size() < 16 &&
            std::none_of(found.begin(), found.end(), [&](const auto& old) { return old.url == url->url; })) found.push_back(*url);
    }
    token.clear();
}
std::optional<LocalUrl> LocalUrlDetector::preferred() const {
    const auto local = std::find_if(found.begin(), found.end(), [](const auto& value) { return value.local; });
    if (local != found.end()) return *local;
    if (!found.empty()) return found.front();
    return {};
}
