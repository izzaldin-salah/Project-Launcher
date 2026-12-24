#include "project_manager.hpp"
#include "win32_utils.hpp"
#include <nlohmann/json.hpp>
#include <windows.h>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <cwctype>

namespace {
std::string stack_color_for(const std::string& stack, size_t hash_val) {
    if (stack == "React") return "#2563EB";
    if (stack == "Next.js") return "#1A1D1F";
    if (stack == "Nuxt") return "#00DC82";
    if (stack == "Remix") return "#121212";
    if (stack == "Expo") return "#1B1F23";
    if (stack == "Express") return "#1A1D1F";
    if (stack == "NestJS") return "#E0234E";
    if (stack == "Hono") return "#E36002";
    if (stack == "Fastify") return "#1A1D1F";
    if (stack == "Tailwind CSS") return "#06B6D4";
    if (stack == "Tauri") return "#24C8DB";
    if (stack == "Bun") return "#14151A";
    if (stack == "Deno") return "#121212";
    if (stack == "Prisma") return "#2D3748";
    if (stack == "Supabase") return "#3ECF8E";
    if (stack == "Firebase") return "#DD2C00";
    if (stack == "Rust") return "#D97706";
    if (stack == "Go") return "#0891B2";
    if (stack == "Python") return "#16A34A";
    if (stack == "Django") return "#092E20";
    if (stack == "FastAPI") return "#009688";
    if (stack == "Flask") return "#1A1D1F";
    if (stack == "PyTorch") return "#EE4C2C";
    if (stack == "C++") return "#7C3AED";
    if (stack == "Slint") return "#2379F4";
    if (stack == "Qt") return "#41CD52";
    if (stack == "Flutter") return "#0284C7";
    if (stack == "Android") return "#3DDC84";
    if (stack == "TypeScript") return "#3B82F6";
    if (stack == "Node.js") return "#15803D";
    if (stack == "Vue") return "#3F9F79";
    if (stack == "Astro") return "#D5678B";
    if (stack == "Angular") return "#DC2626";
    if (stack == "Svelte") return "#EA580C";
    if (stack == "Vite") return "#7C3AED";
    if (stack == "Electron") return "#0891B2";
    if (stack == "JavaScript") return "#CA8A04";
    if (stack == "Dart") return "#0284C7";
    if (stack == "Java") return "#EA580C";
    if (stack == "Spring Boot") return "#6DB33F";
    if (stack == "Kotlin") return "#7C3AED";
    if (stack == ".NET" || stack == "F#") return "#6D28D9";
    if (stack == "Swift") return "#EA580C";
    if (stack == "PHP") return "#4F46E5";
    if (stack == "Laravel") return "#FF2D20";
    if (stack == "Ruby") return "#DC2626";
    if (stack == "Rails") return "#D30001";
    if (stack == "Unity") return "#1A1D1F";
    if (stack == "Unreal Engine") return "#0E1128";
    if (stack == "Godot") return "#478CBF";
    if (stack == "Docker") return "#2496ED";
    if (stack == "Terraform") return "#7B42BC";
    if (stack == "Zig") return "#D97706";
    if (stack == "Elixir") return "#7C3AED";
    if (stack == "HTML") return "#EA580C";
    if (stack == "CSS") return "#2563EB";
    if (stack == "C") return "#475569";
    if (stack == "Shell") return "#0F766E";
    if (stack == "Solidity") return "#374151";
    static const std::vector<std::string> palette = {
        "#1A2423", "#2563EB", "#D97706", "#0891B2", "#16A34A", "#7C3AED", "#0F766E"
    };
    return palette[hash_val % palette.size()];
}

size_t hash_str(const std::string& str) {
    size_t h = 5381;
    for (char c : str) h = ((h << 5) + h) + static_cast<unsigned char>(c);
    return h;
}

std::string two_char_monogram(const std::string& utf8_name) {
    const std::wstring wide = Win32Utils::to_wstring(utf8_name);
    std::wstring out;
    for (wchar_t ch : wide) {
        if (out.size() >= 2) break;
        if (iswalnum(ch)) out += static_cast<wchar_t>(towupper(ch));
    }
    if (out.empty()) return Win32Utils::first_character(utf8_name);
    return Win32Utils::to_utf8(out);
}

std::string make_short_path(const std::filesystem::path& p, size_t max_len = 34) {
    const auto utf8 = Win32Utils::to_utf8(p.wstring());
    if (utf8.size() <= max_len) return utf8;
    const auto folder = p.filename().wstring();
    const auto parent = p.parent_path().filename().wstring();
    if (parent.empty() || folder.empty()) return utf8;
    const wchar_t* profile = _wgetenv(L"USERPROFILE");
    if (profile && *profile) {
        std::wstring norm_p = Win32Utils::normalize_path(p.wstring());
        std::wstring norm_home = Win32Utils::normalize_path(profile);
        if (norm_p.size() > norm_home.size()
            && _wcsnicmp(norm_p.c_str(), norm_home.c_str(), norm_home.size()) == 0
            && (norm_p[norm_home.size()] == L'\\' || norm_p[norm_home.size()] == L'/')) {
            return "~/" + Win32Utils::to_utf8(parent) + "/" + Win32Utils::to_utf8(folder);
        }
    }
    return "\xE2\x80\xA6/" + Win32Utils::to_utf8(parent) + "/" + Win32Utils::to_utf8(folder);
}

std::string read_text_head(const std::filesystem::path& file_path, size_t limit = 64 * 1024) {
    std::ifstream in(file_path, std::ios::binary);
    if (!in) return {};
    std::string content(limit, '\0');
    in.read(content.data(), static_cast<std::streamsize>(content.size()));
    content.resize(static_cast<size_t>(in.gcount()));
    return content;
}

bool contains_ci(const std::string& haystack, const std::string& needle) {
    if (needle.empty() || haystack.size() < needle.size()) return false;
    return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
        }) != haystack.end();
}

bool has_token_ci(const std::string& text, const std::string& token) {
    if (token.empty() || text.size() < token.size()) return false;
    auto is_ident = [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; };
    for (size_t i = 0; i + token.size() <= text.size(); ++i) {
        if (i > 0 && is_ident(static_cast<unsigned char>(text[i - 1]))) continue;
        bool match = true;
        for (size_t j = 0; j < token.size(); ++j) {
            if (std::tolower(static_cast<unsigned char>(text[i + j])) != std::tolower(static_cast<unsigned char>(token[j]))) {
                match = false;
                break;
            }
        }
        if (!match) continue;
        const size_t end = i + token.size();
        if (end < text.size() && is_ident(static_cast<unsigned char>(text[end]))) continue;
        return true;
    }
    return false;
}

std::string trim_ascii(std::string s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

std::string strip_quotes_and_comment(std::string s) {
    s = trim_ascii(std::move(s));
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        return trim_ascii(s.substr(1, s.size() - 2));
    }
    const auto hash = s.find('#');
    if (hash != std::string::npos) s = trim_ascii(s.substr(0, hash));
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        return trim_ascii(s.substr(1, s.size() - 2));
    }
    return s;
}

bool is_placeholder_id(const std::string& val) {
    return val.empty()
        || contains_ci(val, "your-")
        || contains_ci(val, "your_")
        || contains_ci(val, "placeholder")
        || contains_ci(val, "example")
        || contains_ci(val, "replace")
        || contains_ci(val, "changeme")
        || contains_ci(val, "localhost")
        || val.find("xxxx") != std::string::npos
        || val.find('<') != std::string::npos
        || val.find('$') != std::string::npos;
}

bool is_safe_slug(const std::string& s, size_t min_len, size_t max_len, bool allow_dot = false) {
    if (s.size() < min_len || s.size() > max_len || is_placeholder_id(s)) return false;
    if (s.find("..") != std::string::npos) return false;
    for (unsigned char c : s) {
        const bool ok = std::isalnum(c) || c == '-' || c == '_' || (allow_dot && c == '.');
        if (!ok) return false;
    }
    return true;
}

bool is_hex_string(const std::string& s, size_t exact_len) {
    if (s.size() != exact_len) return false;
    for (unsigned char c : s) {
        if (!std::isxdigit(c)) return false;
    }
    return true;
}

std::string read_env_bundle(const std::filesystem::path& dir_path) {
    std::error_code ec;
    std::string combined;
    for (const char* name : {".env.local", ".env", ".env.development", ".env.production"}) {
        const auto p = dir_path / name;
        if (!std::filesystem::is_regular_file(p, ec)) continue;
        combined += read_text_head(p, 16 * 1024);
        combined.push_back('\n');
    }
    return combined;
}

std::string find_env_value_by_suffix(const std::string& env_text, const std::string& key_suffix) {
    size_t pos = 0;
    while (pos < env_text.size()) {
        const size_t eol = env_text.find('\n', pos);
        std::string line = env_text.substr(pos, eol == std::string::npos ? eol : eol - pos);
        pos = eol == std::string::npos ? env_text.size() : eol + 1;
        line = trim_ascii(std::move(line));
        if (line.empty() || line[0] == '#') continue;
        if (line.rfind("export ", 0) == 0) line = trim_ascii(line.substr(7));
        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        const std::string key = trim_ascii(line.substr(0, eq));
        if (key.size() < key_suffix.size()) continue;
        const std::string tail = key.substr(key.size() - key_suffix.size());
        if (!contains_ci(tail, key_suffix)) continue;
        const std::string val = strip_quotes_and_comment(line.substr(eq + 1));
        if (!val.empty()) return val;
    }
    return {};
}

std::string extract_kv_line(const std::string& raw, const std::string& key_name) {
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t eol = raw.find('\n', pos);
        std::string line = raw.substr(pos, eol == std::string::npos ? eol : eol - pos);
        pos = eol == std::string::npos ? raw.size() : eol + 1;
        line = trim_ascii(std::move(line));
        if (line.empty() || line[0] == '#') continue;
        if (line.size() <= key_name.size()) continue;
        bool prefix_ok = true;
        for (size_t i = 0; i < key_name.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(line[i])) != std::tolower(static_cast<unsigned char>(key_name[i]))) {
                prefix_ok = false; break;
            }
        }
        if (!prefix_ok) continue;
        const unsigned char next = static_cast<unsigned char>(line[key_name.size()]);
        if (next != ' ' && next != '\t' && next != '=' && next != ':') continue;
        const size_t sep = line.find_first_of("=:", key_name.size());
        if (sep == std::string::npos) continue;
        const std::string val = strip_quotes_and_comment(line.substr(sep + 1));
        if (!val.empty()) return val;
    }
    return {};
}

std::string extract_supabase_dashboard_url(const std::filesystem::path& dir_path, const std::string& env_text) {
    std::error_code ec;
    const auto temp_ref = dir_path / "supabase" / ".temp" / "project-ref";
    if (std::filesystem::is_regular_file(temp_ref, ec)) {
        const std::string ref = trim_ascii(read_text_head(temp_ref, 256));
        if (is_safe_slug(ref, 8, 32)) return "https://supabase.com/dashboard/project/" + ref;
    }
    size_t search_from = 0;
    while (search_from < env_text.size()) {
        const size_t idx = env_text.find(".supabase.co", search_from);
        if (idx == std::string::npos) break;
        search_from = idx + 12;
        const size_t line_start = env_text.rfind('\n', idx);
        const size_t start_bound = (line_start == std::string::npos) ? 0 : line_start + 1;
        const std::string prefix = env_text.substr(start_bound, idx - start_bound);
        if (!prefix.empty() && trim_ascii(prefix).rfind('#', 0) == 0) continue;
        const size_t scheme = prefix.rfind("https://");
        if (scheme == std::string::npos) continue;
        const std::string ref = prefix.substr(scheme + 8);
        if (is_safe_slug(ref, 10, 32)) return "https://supabase.com/dashboard/project/" + ref;
    }
    return {};
}

std::string extract_firebase_console_url(const std::filesystem::path& dir_path, const std::string& env_text) {
    std::error_code ec;
    auto format_fb = [](const std::string& id) -> std::string {
        if (!is_safe_slug(id, 4, 64)) return {};
        return "https://console.firebase.google.com/project/" + id + "/overview";
    };
    const auto firebaserc = dir_path / ".firebaserc";
    if (std::filesystem::is_regular_file(firebaserc, ec)) {
        try {
            const auto j = nlohmann::json::parse(read_text_head(firebaserc, 16 * 1024));
            if (j.is_object() && j.contains("projects") && j["projects"].is_object()) {
                const auto& projs = j["projects"];
                if (projs.contains("default") && projs["default"].is_string()) {
                    if (auto u = format_fb(projs["default"].get<std::string>()); !u.empty()) return u;
                }
                for (const auto& [_, val] : projs.items()) {
                    if (val.is_string()) {
                        if (auto u = format_fb(val.get<std::string>()); !u.empty()) return u;
                    }
                }
            }
        } catch (...) {}
    }
    for (const auto& gs : {dir_path / "google-services.json", dir_path / "android" / "app" / "google-services.json"}) {
        if (!std::filesystem::is_regular_file(gs, ec)) continue;
        try {
            const auto j = nlohmann::json::parse(read_text_head(gs, 32 * 1024));
            if (j.is_object() && j.contains("project_info") && j["project_info"].is_object()
                && j["project_info"].contains("project_id") && j["project_info"]["project_id"].is_string()) {
                if (auto u = format_fb(j["project_info"]["project_id"].get<std::string>()); !u.empty()) return u;
            }
        } catch (...) {}
    }
    const auto fb_dart = dir_path / "lib" / "firebase_options.dart";
    if (std::filesystem::is_regular_file(fb_dart, ec)) {
        const std::string raw = read_text_head(fb_dart, 16 * 1024);
        const size_t p = raw.find("projectId");
        if (p != std::string::npos) {
            const size_t q1 = raw.find_first_of("'\"", p + 9);
            if (q1 != std::string::npos) {
                const size_t q2 = raw.find(raw[q1], q1 + 1);
                if (q2 != std::string::npos) {
                    if (auto u = format_fb(raw.substr(q1 + 1, q2 - q1 - 1)); !u.empty()) return u;
                }
            }
        }
    }
    if (auto id = find_env_value_by_suffix(env_text, "FIREBASE_PROJECT_ID"); !id.empty()) {
        if (auto u = format_fb(id); !u.empty()) return u;
    }
    return {};
}

std::string extract_vercel_dashboard_url(const std::filesystem::path& dir_path) {
    std::error_code ec;
    const auto pj = dir_path / ".vercel" / "project.json";
    if (!std::filesystem::is_regular_file(pj, ec)) return {};
    try {
        const auto j = nlohmann::json::parse(read_text_head(pj, 8192));
        if (!j.is_object()) return {};
        if (j.contains("projectName") && j["projectName"].is_string()) {
            const std::string name = j["projectName"].get<std::string>();
            if (is_safe_slug(name, 1, 100, true)) return "https://vercel.com/dashboard?search=" + name;
        }
        if (j.contains("projectId") && j["projectId"].is_string()) {
            const std::string pid = j["projectId"].get<std::string>();
            if (is_safe_slug(pid, 4, 80)) return "https://vercel.com/dashboard?search=" + pid;
        }
    } catch (...) {}
    return {};
}

std::string extract_netlify_dashboard_url(const std::filesystem::path& dir_path) {
    std::error_code ec;
    const auto st = dir_path / ".netlify" / "state.json";
    if (!std::filesystem::is_regular_file(st, ec)) return {};
    try {
        const auto j = nlohmann::json::parse(read_text_head(st, 8192));
        if (j.is_object() && j.contains("siteId") && j["siteId"].is_string()) {
            const std::string id = j["siteId"].get<std::string>();
            if (is_safe_slug(id, 6, 64)) return "https://app.netlify.com/sites/" + id;
        }
    } catch (...) {}
    return {};
}

std::string extract_cloudflare_dashboard_url(const std::filesystem::path& dir_path) {
    std::error_code ec;
    const auto toml = dir_path / "wrangler.toml";
    if (std::filesystem::is_regular_file(toml, ec)) {
        const std::string raw = read_text_head(toml, 16 * 1024);
        const std::string acc = extract_kv_line(raw, "account_id");
        if (is_hex_string(acc, 32)) {
            const std::string name = extract_kv_line(raw, "name");
            if (is_safe_slug(name, 1, 63)) {
                return "https://dash.cloudflare.com/" + acc + "/workers/services/view/" + name;
            }
            return "https://dash.cloudflare.com/" + acc + "/workers-and-pages";
        }
    }
    for (const char* jname : {"wrangler.json", "wrangler.jsonc"}) {
        const auto jp = dir_path / jname;
        if (!std::filesystem::is_regular_file(jp, ec)) continue;
        try {
            const auto j = nlohmann::json::parse(read_text_head(jp, 16 * 1024), nullptr, true, true);
            if (j.is_object() && j.contains("account_id") && j["account_id"].is_string()) {
                const std::string acc = j["account_id"].get<std::string>();
                if (is_hex_string(acc, 32)) {
                    if (j.contains("name") && j["name"].is_string()) {
                        const std::string name = j["name"].get<std::string>();
                        if (is_safe_slug(name, 1, 63)) {
                            return "https://dash.cloudflare.com/" + acc + "/workers/services/view/" + name;
                        }
                    }
                    return "https://dash.cloudflare.com/" + acc + "/workers-and-pages";
                }
            }
        } catch (...) {}
    }
    return {};
}

std::string extract_expo_dashboard_url(const std::filesystem::path& dir_path) {
    std::error_code ec;
    const auto app_json = dir_path / "app.json";
    if (!std::filesystem::is_regular_file(app_json, ec)) return {};
    try {
        const auto j = nlohmann::json::parse(read_text_head(app_json, 16 * 1024));
        if (!j.is_object() || !j.contains("expo") || !j["expo"].is_object()) return {};
        const auto& expo = j["expo"];
        if (expo.contains("extra") && expo["extra"].is_object()
            && expo["extra"].contains("eas") && expo["extra"]["eas"].is_object()
            && expo["extra"]["eas"].contains("projectId") && expo["extra"]["eas"]["projectId"].is_string()) {
            const std::string pid = expo["extra"]["eas"]["projectId"].get<std::string>();
            if (is_safe_slug(pid, 8, 64)) return "https://expo.dev/projects/" + pid;
        }
        if (expo.contains("owner") && expo["owner"].is_string()
            && expo.contains("slug") && expo["slug"].is_string()) {
            const std::string owner = expo["owner"].get<std::string>();
            const std::string slug = expo["slug"].get<std::string>();
            if (is_safe_slug(owner, 1, 64) && is_safe_slug(slug, 1, 80)) {
                return "https://expo.dev/accounts/" + owner + "/projects/" + slug;
            }
        }
    } catch (...) {}
    return {};
}

std::string extract_fly_dashboard_url(const std::filesystem::path& dir_path) {
    std::error_code ec;
    const auto fly = dir_path / "fly.toml";
    if (!std::filesystem::is_regular_file(fly, ec)) return {};
    const std::string app_name = extract_kv_line(read_text_head(fly, 8192), "app");
    if (is_safe_slug(app_name, 2, 64)) return "https://fly.io/apps/" + app_name;
    return {};
}

std::string extract_convex_dashboard_url(const std::string& env_text) {
    if (auto dep = find_env_value_by_suffix(env_text, "CONVEX_DEPLOYMENT"); !dep.empty()) {
        const size_t colon = dep.find(':');
        const std::string slug = (colon != std::string::npos) ? dep.substr(colon + 1) : dep;
        if (is_safe_slug(slug, 3, 64)) return "https://dashboard.convex.dev/d/" + slug;
    }
    size_t search_from = 0;
    while (search_from < env_text.size()) {
        const size_t idx = env_text.find(".convex.cloud", search_from);
        if (idx == std::string::npos) break;
        search_from = idx + 13;
        const size_t line_start = env_text.rfind('\n', idx);
        const size_t start_bound = (line_start == std::string::npos) ? 0 : line_start + 1;
        const std::string prefix = env_text.substr(start_bound, idx - start_bound);
        if (!prefix.empty() && trim_ascii(prefix).rfind('#', 0) == 0) continue;
        const size_t scheme = prefix.rfind("https://");
        if (scheme == std::string::npos) continue;
        const std::string slug = prefix.substr(scheme + 8);
        if (is_safe_slug(slug, 3, 64)) return "https://dashboard.convex.dev/d/" + slug;
    }
    return {};
}

std::string extract_homepage_url(const std::filesystem::path& dir_path, const nlohmann::json* pkg) {
    auto validate_site = [](std::string url) -> std::string {
        url = trim_ascii(std::move(url));
        if (url.rfind("https://", 0) != 0 || url.size() < 12 || url.size() > 256) return {};
        for (unsigned char c : url) {
            if (c <= 0x20 || c >= 0x7f || c == '"' || c == '\'' || c == '<' || c == '>') return {};
        }
        if (contains_ci(url, "localhost") || contains_ci(url, "127.0.0.1")
            || contains_ci(url, "github.com") || contains_ci(url, "gitlab.com")
            || contains_ci(url, "bitbucket.org") || contains_ci(url, "codeberg.org")) {
            return {};
        }
        return url;
    };
    if (pkg && pkg->contains("homepage") && (*pkg)["homepage"].is_string()) {
        if (auto u = validate_site((*pkg)["homepage"].get<std::string>()); !u.empty()) return u;
    }
    std::error_code ec;
    for (const char* manifest : {"Cargo.toml", "pyproject.toml", "pubspec.yaml"}) {
        const auto p = dir_path / manifest;
        if (!std::filesystem::is_regular_file(p, ec)) continue;
        if (auto u = validate_site(extract_kv_line(read_text_head(p, 16 * 1024), "homepage")); !u.empty()) return u;
    }
    return {};
}

std::string extract_manifest_description(const std::filesystem::path& dir_path, const nlohmann::json* pkg) {
    std::error_code ec;
    if (pkg && pkg->contains("description") && (*pkg)["description"].is_string()) {
        const auto desc = (*pkg)["description"].get<std::string>();
        if (!desc.empty()) return desc;
    }
    const auto launchdeck = dir_path / ".launchdeck.json";
    if (std::filesystem::is_regular_file(launchdeck, ec)) {
        try {
            const auto j = nlohmann::json::parse(read_text_head(launchdeck));
            if (j.is_object() && j.contains("description") && j["description"].is_string()) {
                const auto desc = j["description"].get<std::string>();
                if (!desc.empty()) return desc;
            }
        } catch (...) {}
    }
    for (const char* name : {"Cargo.toml", "pyproject.toml", "pubspec.yaml"}) {
        const auto manifest = dir_path / name;
        if (!std::filesystem::is_regular_file(manifest, ec)) continue;
        const auto raw = read_text_head(manifest, 16 * 1024);
        size_t pos = 0;
        while (pos < raw.size()) {
            const size_t eol = raw.find('\n', pos);
            std::string line = raw.substr(pos, eol == std::string::npos ? eol : eol - pos);
            pos = eol == std::string::npos ? raw.size() : eol + 1;
            const auto first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos) continue;
            line.erase(0, first);
            if (line.rfind("description", 0) != 0) continue;
            const auto sep = line.find_first_of(":=", 11);
            if (sep == std::string::npos) continue;
            std::string val = line.substr(sep + 1);
            const auto s = val.find_first_not_of(" \t\"'");
            const auto e = val.find_last_not_of(" \t\r\n\"'");
            if (s != std::string::npos && e >= s) return val.substr(s, e - s + 1);
        }
    }
    return "";
}
}

ProjectManager::ProjectManager(LauncherConfig& cfg, bool scan_immediately) : config(cfg) {
    if (scan_immediately) scan_projects();
}

void ProjectManager::scan_projects() {
    projects.clear();
    last_error.clear();
    next_id = 1;

    std::filesystem::path root_path(config.projects_root);
    std::error_code ec;
    auto add_project = [&](const std::filesystem::path& p) {
        if (!std::filesystem::is_directory(p, ec)) return;
        std::wstring folder_wname = p.filename().wstring();
        if (folder_wname.empty()) folder_wname = p.root_name().wstring();

        ProjectItem item;
        item.id = next_id++;
        item.folder = Win32Utils::to_utf8(folder_wname);
        const auto canonical = std::filesystem::weakly_canonical(p, ec);
        item.wpath = Win32Utils::normalize_path(ec ? p.wstring() : canonical.wstring());
        if (std::any_of(projects.begin(), projects.end(), [&](const auto& existing) {
            return Win32Utils::same_path(existing.wpath, item.wpath);
        })) return;
        item.path = Win32Utils::to_utf8(item.wpath);
        item.short_path = make_short_path(item.wpath);

        // Nickname check
        std::wstring nick = config.get_nickname(item.wpath);
        if (!nick.empty()) {
            item.name = Win32Utils::to_utf8(nick);
        } else {
            item.name = item.folder;
        }

        // Pinned check
        item.pinned = config.is_working_now(item.wpath);

        // Last write time
        item.last_write_time = std::filesystem::last_write_time(p, ec);
        item.updated = ec ? "Unavailable" : determine_relative_time(item.last_write_time);

        // Analyze tech type, badge tag, color, initial
        analyze_project(item, p);

        projects.push_back(std::move(item));
    };
    std::filesystem::directory_iterator entries(root_path, ec), end;
    if (ec) last_error = "Projects directory is missing or inaccessible. Choose another folder or refresh.";
    while (entries != end) {
        add_project(entries->path());
        entries.increment(ec);
        if (ec) { last_error = "Some folders could not be read. Refresh to retry."; break; }
    }
    for (const auto& path : config.added_projects) add_project(std::filesystem::path(path));

    // Sort: pinned first, then alphabetical by name
    std::sort(projects.begin(), projects.end(), [](const ProjectItem& a, const ProjectItem& b) {
        if (a.pinned != b.pinned) return a.pinned > b.pinned;
        return a.name < b.name;
    });
}

void ProjectManager::replace_projects(std::vector<ProjectItem> items) {
    projects = std::move(items);
    for (auto& item : projects) {
        const auto nick = config.get_nickname(item.wpath);
        item.name = nick.empty() ? item.folder : Win32Utils::to_utf8(nick);
        item.initial = two_char_monogram(item.name);
        item.pinned = config.is_working_now(item.wpath);
    }
}

void ProjectManager::analyze_project(ProjectItem& item, const std::filesystem::path& dir_path) {
    std::error_code ec;
    item.initial = two_char_monogram(item.name);
    item.stacks.clear();
    item.tools.clear();
    item.type = "Folder";
    item.tag = "DIR";

    nlohmann::json parsed_pkg;
    const nlohmann::json* pkg_ptr = nullptr;
    auto add_stack = [&](const std::string& s) {
        if (std::find(item.stacks.begin(), item.stacks.end(), s) == item.stacks.end()) item.stacks.push_back(s);
    };
    auto add_tool = [&](const std::string& t, const std::string& url = "") {
        for (auto& existing : item.tools) {
            if (existing.name == t) {
                if (existing.url.empty() && !url.empty()) existing.url = url;
                return;
            }
        }
        if (url.empty() && std::find(item.stacks.begin(), item.stacks.end(), t) != item.stacks.end()) {
            return;
        }
        item.tools.push_back(ProjectTool{t, url});
    };

    bool has_tailwind_pkg = false;
    bool has_vite_pkg = false;
    bool has_prisma_pkg = false;
    bool has_supabase_pkg = false;
    bool has_firebase_pkg = false;
    bool has_tauri_pkg = false;

    if (std::filesystem::exists(dir_path / "package.json", ec)) {
        std::string content = read_text_head(dir_path / "package.json", 128 * 1024);
        try {
            parsed_pkg = nlohmann::json::parse(content);
            if (parsed_pkg.is_object()) pkg_ptr = &parsed_pkg;
        } catch (...) {}

        auto has_dep = [&](const std::string& name) {
            if (pkg_ptr) {
                for (const char* sec : {"dependencies", "devDependencies", "peerDependencies"}) {
                    if (pkg_ptr->contains(sec) && (*pkg_ptr)[sec].is_object() && (*pkg_ptr)[sec].contains(name)) return true;
                }
            }
            return content.find("\"" + name + "\"") != std::string::npos;
        };

        const bool has_next = has_dep("next") || std::filesystem::exists(dir_path / "next.config.js", ec)
            || std::filesystem::exists(dir_path / "next.config.mjs", ec) || std::filesystem::exists(dir_path / "next.config.ts", ec);
        const bool has_nuxt = has_dep("nuxt") || std::filesystem::exists(dir_path / "nuxt.config.ts", ec)
            || std::filesystem::exists(dir_path / "nuxt.config.js", ec) || std::filesystem::exists(dir_path / "nuxt.config.mjs", ec);
        const bool has_remix = has_dep("@remix-run/react") || has_dep("@remix-run/node")
            || std::filesystem::exists(dir_path / "remix.config.js", ec) || std::filesystem::exists(dir_path / "remix.config.mjs", ec);
        const bool has_expo = has_dep("expo");
        const bool has_rn = has_dep("react-native");
        const bool has_react = has_dep("react") || has_dep("react-dom");
        const bool has_vue = has_dep("vue");
        const bool has_svelte = has_dep("svelte") || std::filesystem::exists(dir_path / "svelte.config.js", ec)
            || std::filesystem::exists(dir_path / "svelte.config.ts", ec);
        const bool has_astro = has_dep("astro") || std::filesystem::exists(dir_path / "astro.config.mjs", ec)
            || std::filesystem::exists(dir_path / "astro.config.ts", ec);
        const bool has_angular = content.find("\"@angular") != std::string::npos || std::filesystem::exists(dir_path / "angular.json", ec);
        const bool has_nestjs = has_dep("@nestjs/core") || std::filesystem::exists(dir_path / "nest-cli.json", ec);
        const bool has_express = has_dep("express");
        const bool has_fastify = has_dep("fastify");
        const bool has_hono = has_dep("hono");
        const bool has_electron = has_dep("electron");
        const bool has_vite = has_dep("vite") || std::filesystem::exists(dir_path / "vite.config.ts", ec)
            || std::filesystem::exists(dir_path / "vite.config.js", ec) || std::filesystem::exists(dir_path / "vite.config.mts", ec);
        const bool has_ts = std::filesystem::exists(dir_path / "tsconfig.json", ec) || has_dep("typescript");

        has_tauri_pkg = has_dep("@tauri-apps/api") || has_dep("@tauri-apps/cli");
        has_vite_pkg = has_vite;
        has_tailwind_pkg = has_dep("tailwindcss") || has_dep("@tailwindcss/vite") || has_dep("@tailwindcss/postcss");
        has_prisma_pkg = has_dep("@prisma/client") || has_dep("prisma");
        has_supabase_pkg = has_dep("@supabase/supabase-js") || has_dep("@supabase/ssr");
        has_firebase_pkg = has_dep("firebase") || has_dep("firebase-admin");

        if (has_next) add_stack("Next.js");
        if (has_nuxt) add_stack("Nuxt");
        if (has_remix) add_stack("Remix");
        if (has_expo) add_stack("Expo");
        if (has_rn) add_stack("React Native");
        if (has_react) add_stack("React");
        if (has_vue) add_stack("Vue");
        if (has_svelte) add_stack("Svelte");
        if (has_astro) add_stack("Astro");
        if (has_angular) add_stack("Angular");
        if (has_nestjs) add_stack("NestJS");
        if (has_express) add_stack("Express");
        if (has_fastify) add_stack("Fastify");
        if (has_hono) add_stack("Hono");
        if (has_tauri_pkg) add_stack("Tauri");
        if (has_electron) add_stack("Electron");
        if (has_ts) add_stack("TypeScript");
        const bool has_named_js_fw = has_next || has_nuxt || has_remix || has_expo || has_rn || has_react
            || has_vue || has_svelte || has_astro || has_angular || has_nestjs || has_express || has_fastify || has_hono;
        if (!has_named_js_fw) {
            if (has_vite) add_stack("Vite");
            else add_stack("Node.js");
        }

        item.type = "Node.js";
        item.tag = has_ts ? "TS" : "JS";
        if (has_next) item.type = "Next.js";
        else if (has_nuxt) { item.type = "Nuxt"; item.tag = "NX"; }
        else if (has_remix) { item.type = "Remix"; item.tag = "RMX"; }
        else if (has_expo) { item.type = "Expo"; item.tag = "EXP"; }
        else if (has_rn) item.type = "React Native";
        else if (has_react) item.type = "React";
        else if (has_vue) { item.type = "Vue"; item.tag = "V"; }
        else if (has_svelte) { item.type = "Svelte"; item.tag = "SV"; }
        else if (has_astro) { item.type = "Astro"; item.tag = "MD"; }
        else if (has_angular) { item.type = "Angular"; item.tag = "NG"; }
        else if (has_nestjs) { item.type = "NestJS"; item.tag = "NST"; }
        else if (has_express) { item.type = "Express"; item.tag = "EXP"; }
        else if (has_fastify) { item.type = "Fastify"; item.tag = "FST"; }
        else if (has_hono) { item.type = "Hono"; item.tag = "HNO"; }
        else if (has_tauri_pkg) { item.type = "Tauri"; item.tag = "TAU"; }
        else if (has_vite) { item.type = "Vite"; add_stack("Vite"); }
        else if (has_electron) item.type = "Electron";
    }
    if (std::filesystem::exists(dir_path / "deno.json", ec) || std::filesystem::exists(dir_path / "deno.jsonc", ec)) {
        add_stack("Deno");
        if (item.type == "Folder") { item.type = "Deno"; item.tag = "DN"; }
    }
    if (std::filesystem::exists(dir_path / "src-tauri" / "tauri.conf.json", ec)
        || std::filesystem::exists(dir_path / "tauri.conf.json", ec)) {
        add_stack("Tauri");
        if (item.type == "Folder") { item.type = "Tauri"; item.tag = "TAU"; }
    }
    if (std::filesystem::exists(dir_path / "Cargo.toml", ec)) {
        add_stack("Rust");
        if (item.type == "Folder") { item.type = "Rust"; item.tag = "RS"; }
        const std::string cargo = read_text_head(dir_path / "Cargo.toml", 16 * 1024);
        if (has_token_ci(cargo, "slint")) add_stack("Slint");
        if (has_token_ci(cargo, "tauri")) add_stack("Tauri");
    }
    if (std::filesystem::exists(dir_path / "go.mod", ec)) {
        add_stack("Go");
        if (item.type == "Folder") { item.type = "Go"; item.tag = "GO"; }
    }
    const bool has_req = std::filesystem::exists(dir_path / "requirements.txt", ec);
    const bool has_pyproj = std::filesystem::exists(dir_path / "pyproject.toml", ec);
    const bool has_pipfile = std::filesystem::exists(dir_path / "Pipfile", ec);
    const bool has_manage_py = std::filesystem::exists(dir_path / "manage.py", ec);
    if (has_req || has_pyproj || has_pipfile || has_manage_py) {
        add_stack("Python");
        if (item.type == "Folder") { item.type = "Python"; item.tag = "PY"; }
        std::string py_deps;
        if (has_req) py_deps += read_text_head(dir_path / "requirements.txt", 16 * 1024) + "\n";
        if (has_pyproj) py_deps += read_text_head(dir_path / "pyproject.toml", 16 * 1024) + "\n";
        if (has_pipfile) py_deps += read_text_head(dir_path / "Pipfile", 16 * 1024) + "\n";
        if (has_token_ci(py_deps, "django")
            || (has_manage_py && has_token_ci(read_text_head(dir_path / "manage.py", 4096), "django"))) {
            add_stack("Django");
        }
        if (has_token_ci(py_deps, "fastapi")) add_stack("FastAPI");
        if (has_token_ci(py_deps, "flask")) add_stack("Flask");
        if (has_token_ci(py_deps, "torch") || has_token_ci(py_deps, "pytorch")) add_stack("PyTorch");
    }
    if (std::filesystem::exists(dir_path / "CMakeLists.txt", ec)) {
        add_stack("C++");
        if (item.type == "Folder") { item.type = "C++"; item.tag = "C++"; }
        const std::string cmake = read_text_head(dir_path / "CMakeLists.txt", 16 * 1024);
        if (contains_ci(cmake, "slint")) add_stack("Slint");
        if (contains_ci(cmake, "find_package(qt") || has_token_ci(cmake, "qt6") || has_token_ci(cmake, "qt5")) add_stack("Qt");
    }
    if (std::filesystem::exists(dir_path / "pubspec.yaml", ec)) {
        add_stack("Flutter");
        if (item.type == "Folder") { item.type = "Flutter"; item.tag = "Dart"; }
    }
    if (std::filesystem::exists(dir_path / "composer.json", ec)) {
        add_stack("PHP");
        if (item.type == "Folder") { item.type = "PHP"; item.tag = "PHP"; }
        const std::string composer = read_text_head(dir_path / "composer.json", 16 * 1024);
        if (std::filesystem::exists(dir_path / "artisan", ec) || contains_ci(composer, "laravel/framework")) {
            add_stack("Laravel");
        }
    }
    if (std::filesystem::exists(dir_path / "Gemfile", ec)) {
        add_stack("Ruby");
        if (item.type == "Folder") { item.type = "Ruby"; item.tag = "RB"; }
        const std::string gemfile = read_text_head(dir_path / "Gemfile", 16 * 1024);
        if (has_token_ci(gemfile, "rails")
            || (std::filesystem::exists(dir_path / "bin" / "rails", ec) && std::filesystem::exists(dir_path / "config" / "routes.rb", ec))) {
            add_stack("Rails");
        }
    }
    if (std::filesystem::exists(dir_path / "Package.swift", ec)) {
        add_stack("Swift");
        if (item.type == "Folder") { item.type = "Swift"; item.tag = "SW"; }
    }
    if (std::filesystem::exists(dir_path / "build.zig", ec)) {
        add_stack("Zig");
        if (item.type == "Folder") { item.type = "Zig"; item.tag = "ZIG"; }
    }
    if (std::filesystem::exists(dir_path / "mix.exs", ec)) {
        add_stack("Elixir");
        if (item.type == "Folder") { item.type = "Elixir"; item.tag = "EX"; }
    }
    if (std::filesystem::exists(dir_path / "build.sbt", ec)) {
        add_stack("Scala");
        if (item.type == "Folder") { item.type = "Scala"; item.tag = "SC"; }
    }
    const bool has_gradle_kts = std::filesystem::exists(dir_path / "build.gradle.kts", ec);
    const bool has_gradle = std::filesystem::exists(dir_path / "build.gradle", ec);
    const bool has_pom = std::filesystem::exists(dir_path / "pom.xml", ec);
    if (has_gradle_kts) {
        add_stack("Kotlin");
        if (item.type == "Folder") { item.type = "Kotlin"; item.tag = "KT"; }
    } else if (has_pom || has_gradle) {
        add_stack("Java");
        if (item.type == "Folder") { item.type = "Java"; item.tag = "JV"; }
    }
    if (has_pom || has_gradle || has_gradle_kts) {
        std::string jvm_manifest;
        if (has_pom) jvm_manifest += read_text_head(dir_path / "pom.xml", 16 * 1024);
        if (has_gradle) jvm_manifest += read_text_head(dir_path / "build.gradle", 16 * 1024);
        if (has_gradle_kts) jvm_manifest += read_text_head(dir_path / "build.gradle.kts", 16 * 1024);
        if (contains_ci(jvm_manifest, "spring-boot")) add_stack("Spring Boot");
        if (contains_ci(jvm_manifest, "com.android.application") || contains_ci(jvm_manifest, "com.android.library")) {
            add_stack("Android");
        }
    }
    if (std::filesystem::exists(dir_path / "app" / "src" / "main" / "AndroidManifest.xml", ec)
        || std::filesystem::exists(dir_path / "AndroidManifest.xml", ec)) {
        add_stack("Android");
        if (item.type == "Folder") { item.type = "Android"; item.tag = "AND"; }
    }
    if (std::filesystem::exists(dir_path / "ProjectSettings" / "ProjectVersion.txt", ec)
        && std::filesystem::is_directory(dir_path / "Assets", ec)) {
        add_stack("Unity");
        if (item.type == "Folder") { item.type = "Unity"; item.tag = "UN"; }
    }
    if (std::filesystem::exists(dir_path / "project.godot", ec)) {
        add_stack("Godot");
        if (item.type == "Folder") { item.type = "Godot"; item.tag = "GD"; }
    }
    if (std::filesystem::exists(dir_path / "foundry.toml", ec) || std::filesystem::exists(dir_path / "hardhat.config.js", ec)
        || std::filesystem::exists(dir_path / "hardhat.config.ts", ec)) {
        add_stack("Solidity");
        if (item.type == "Folder") { item.type = "Solidity"; item.tag = "SOL"; }
    }
    if (std::filesystem::exists(dir_path / "project.clj", ec) || std::filesystem::exists(dir_path / "deps.edn", ec)) {
        add_stack("Clojure");
        if (item.type == "Folder") { item.type = "Clojure"; item.tag = "CLJ"; }
    }
    if (std::filesystem::exists(dir_path / "dune-project", ec)) {
        add_stack("OCaml");
        if (item.type == "Folder") { item.type = "OCaml"; item.tag = "ML"; }
    }
    if (std::filesystem::exists(dir_path / "stack.yaml", ec)) {
        add_stack("Haskell");
        if (item.type == "Folder") { item.type = "Haskell"; item.tag = "HS"; }
    }

    // Single bounded root file scan for project extensions (Unreal, Qt, Slint, Terraform, and fallback languages)
    {
        std::filesystem::directory_iterator dit(dir_path, ec), dend;
        int checked = 0;
        while (!ec && dit != dend && checked < 64) {
            if (dit->is_regular_file(ec)) {
                auto ext = dit->path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                auto set_fallback = [&](const char* type, const char* tag) {
                    add_stack(type);
                    if (item.type == "Folder") { item.type = type; item.tag = tag; }
                };
                if (ext == ".uproject") set_fallback("Unreal Engine", "UE");
                else if (ext == ".tf") set_fallback("Terraform", "TF");
                else if (ext == ".pro") set_fallback("Qt", "QT");
                else if (ext == ".slint") set_fallback("Slint", "SL");
                else if (item.type == "Folder") {
                    if (ext == ".csproj" || ext == ".sln") set_fallback(".NET", ".NET");
                    else if (ext == ".fsproj") set_fallback("F#", "F#");
                    else if (ext == ".cabal") set_fallback("Haskell", "HS");
                    else if (ext == ".py") set_fallback("Python", "PY");
                    else if (ext == ".ts" || ext == ".tsx") set_fallback("TypeScript", "TS");
                    else if (ext == ".js" || ext == ".jsx" || ext == ".mjs") set_fallback("JavaScript", "JS");
                    else if (ext == ".html" || ext == ".htm") set_fallback("HTML", "HTM");
                    else if (ext == ".cpp" || ext == ".cc" || ext == ".cxx") set_fallback("C++", "C++");
                    else if (ext == ".c") set_fallback("C", "C");
                    else if (ext == ".kt" || ext == ".kts") set_fallback("Kotlin", "KT");
                    else if (ext == ".java") set_fallback("Java", "JV");
                    else if (ext == ".dart") set_fallback("Dart", "DT");
                    else if (ext == ".swift") set_fallback("Swift", "SW");
                    else if (ext == ".php") set_fallback("PHP", "PHP");
                    else if (ext == ".rb") set_fallback("Ruby", "RB");
                    else if (ext == ".lua") set_fallback("Lua", "LUA");
                    else if (ext == ".sol") set_fallback("Solidity", "SOL");
                    else if (ext == ".zig") set_fallback("Zig", "ZIG");
                    else if (ext == ".sh" || ext == ".bash") set_fallback("Shell", "SH");
                    else if (ext == ".r") set_fallback("R", "R");
                    else if (ext == ".jl") set_fallback("Julia", "JL");
                    else if (ext == ".pl") set_fallback("Perl", "PL");
                    else if (ext == ".nim") set_fallback("Nim", "NIM");
                    else if (ext == ".erl") set_fallback("Erlang", "ERL");
                    else if (ext == ".f90" || ext == ".f95") set_fallback("Fortran", "F90");
                    else if (ext == ".groovy") set_fallback("Groovy", "GRV");
                    else if (ext == ".wat" || ext == ".wasm") set_fallback("WebAssembly", "WASM");
                    else if (ext == ".graphql" || ext == ".gql") set_fallback("GraphQL", "GQL");
                }
            }
            ++checked;
            dit.increment(ec);
        }
    }

    // Project-specific cloud dashboard & live site links extracted from local config/env files (public IDs only).
    const std::string env_bundle = read_env_bundle(dir_path);
    const std::string supabase_url = extract_supabase_dashboard_url(dir_path, env_bundle);
    const std::string firebase_url = extract_firebase_console_url(dir_path, env_bundle);
    const std::string vercel_url = extract_vercel_dashboard_url(dir_path);
    const std::string netlify_url = extract_netlify_dashboard_url(dir_path);
    const std::string cloudflare_url = extract_cloudflare_dashboard_url(dir_path);
    const std::string expo_url = extract_expo_dashboard_url(dir_path);
    const std::string fly_url = extract_fly_dashboard_url(dir_path);
    const std::string convex_url = extract_convex_dashboard_url(env_bundle);
    const std::string homepage_url = extract_homepage_url(dir_path, pkg_ptr);

    // Linked services first (clickable â†— chips in Actions drawer)
    if (!supabase_url.empty()) add_tool("Supabase", supabase_url);
    if (!firebase_url.empty()) add_tool("Firebase", firebase_url);
    if (!vercel_url.empty()) add_tool("Vercel", vercel_url);
    if (!netlify_url.empty()) add_tool("Netlify", netlify_url);
    if (!cloudflare_url.empty()) add_tool("Cloudflare", cloudflare_url);
    if (!expo_url.empty()) add_tool("Expo", expo_url);
    if (!fly_url.empty()) add_tool("Fly.io", fly_url);
    if (!convex_url.empty()) add_tool("Convex", convex_url);
    if (!homepage_url.empty()) add_tool("Live Site", homepage_url);

    // Plain companion utilities (non-clickable chips in Actions drawer; searchable; out of sidebar STACKS unless standalone)
    if (has_supabase_pkg || std::filesystem::exists(dir_path / "supabase" / "config.toml", ec)) {
        add_tool("Supabase");
    }
    if (has_firebase_pkg
        || std::filesystem::exists(dir_path / "firebase.json", ec)
        || std::filesystem::exists(dir_path / ".firebaserc", ec)) {
        add_tool("Firebase");
    }
    if (std::filesystem::exists(dir_path / "vercel.json", ec)) {
        add_tool("Vercel");
    }
    if (std::filesystem::exists(dir_path / "netlify.toml", ec)) {
        add_tool("Netlify");
    }
    if (std::filesystem::exists(dir_path / "wrangler.toml", ec)
        || std::filesystem::exists(dir_path / "wrangler.json", ec)
        || std::filesystem::exists(dir_path / "wrangler.jsonc", ec)) {
        add_tool("Cloudflare");
    }
    if (std::filesystem::exists(dir_path / "fly.toml", ec)) {
        add_tool("Fly.io");
    }
    if (has_vite_pkg) {
        add_tool("Vite");
    }
    if (has_tailwind_pkg
        || std::filesystem::exists(dir_path / "tailwind.config.js", ec)
        || std::filesystem::exists(dir_path / "tailwind.config.ts", ec)
        || std::filesystem::exists(dir_path / "tailwind.config.mjs", ec)
        || std::filesystem::exists(dir_path / "tailwind.config.cjs", ec)) {
        add_tool("Tailwind CSS");
    }
    if (std::filesystem::exists(dir_path / "bun.lock", ec)
        || std::filesystem::exists(dir_path / "bun.lockb", ec)
        || std::filesystem::exists(dir_path / "bunfig.toml", ec)) {
        if (item.type == "Folder") {
            add_stack("Bun");
            item.type = "Bun";
            item.tag = "BUN";
        } else {
            add_tool("Bun");
        }
    }
    if (has_prisma_pkg || std::filesystem::exists(dir_path / "prisma" / "schema.prisma", ec)) {
        add_tool("Prisma");
    }
    if (std::filesystem::exists(dir_path / "Dockerfile", ec)
        || std::filesystem::exists(dir_path / "docker-compose.yml", ec)
        || std::filesystem::exists(dir_path / "docker-compose.yaml", ec)
        || std::filesystem::exists(dir_path / "compose.yml", ec)
        || std::filesystem::exists(dir_path / "compose.yaml", ec)) {
        if (item.type == "Folder") {
            add_stack("Docker");
            item.type = "Docker";
            item.tag = "DKR";
        } else {
            add_tool("Docker");
        }
    }

    if (item.stacks.empty()) {
        item.stacks_label = item.type;
    } else {
        item.stacks_label = item.stacks[0];
        if (item.stacks.size() > 1) item.stacks_label += " / " + item.stacks[1];
    }
    item.color = stack_color_for(item.type, hash_str(item.folder));
    item.description = extract_manifest_description(dir_path, pkg_ptr);
}

std::string ProjectManager::determine_relative_time(std::filesystem::file_time_type ftime) {
    try {
        auto now = std::chrono::file_clock::now();
        auto diff = std::chrono::duration_cast<std::chrono::seconds>(now - ftime).count();

        if (diff < 60) return "Just now";
        if (diff < 3600) {
            long long mins = diff / 60;
            return std::to_string(mins) + (mins == 1 ? " min ago" : " mins ago");
        }
        if (diff < 86400) {
            long long hours = diff / 3600;
            return std::to_string(hours) + (hours == 1 ? " hour ago" : " hours ago");
        }
        if (diff < 172800) return "Yesterday";
        if (diff < 604800) {
            long long days = diff / 86400;
            return std::to_string(days) + " days ago";
        }
        if (diff < 2419200) {
            long long weeks = diff / 604800;
            return std::to_string(weeks) + (weeks == 1 ? " week ago" : " weeks ago");
        }
        long long months = diff / 2592000;
        return std::to_string(months) + (months <= 1 ? " month ago" : " months ago");
    } catch (...) {
        return "Recently";
    }
}

std::vector<ProjectItem> ProjectManager::filter(const std::string& query, const std::string& section, const std::string& stack_filter) const {
    std::string q = query;
    const auto first = q.find_first_not_of(" \t\r\n"), last = q.find_last_not_of(" \t\r\n");
    q = first == std::string::npos ? "" : q.substr(first, last - first + 1);
    std::vector<ProjectItem> result;

    for (const auto& item : projects) {
        if ((section == "pinned" || section == "working") && !item.pinned) continue;
        if (section == "recent") {
            bool is_recent = false;
            for (const auto& rp : config.recent_projects) {
                if (Win32Utils::same_path(rp, item.wpath)) { is_recent = true; break; }
            }
            if (!is_recent) continue;
        }
        if (!stack_filter.empty() && stack_filter != "All" && stack_filter != "Dirty") {
            const std::string primary = (!item.stacks.empty() && !item.stacks[0].empty() && item.stacks[0] != "Folder")
                ? item.stacks[0]
                : item.type;
            if (primary != stack_filter) continue;
        }

        if (!q.empty()) {
            const bool tool_match = std::any_of(item.tools.begin(), item.tools.end(), [&](const auto& t) {
                return Win32Utils::contains_ignore_case(t.name, q);
            });
            const bool match = Win32Utils::contains_ignore_case(item.name, q)
                || Win32Utils::contains_ignore_case(item.folder, q)
                || Win32Utils::contains_ignore_case(item.type, q)
                || Win32Utils::contains_ignore_case(item.stacks_label, q)
                || tool_match
                || Win32Utils::contains_ignore_case(item.description, q)
                || Win32Utils::contains_ignore_case(item.path, q);
            if (!match) continue;
        }

        result.push_back(item);
    }

    if (section == "recent") {
        auto rank = [&](const ProjectItem& item) {
            return std::find_if(config.recent_projects.begin(), config.recent_projects.end(), [&](const auto& p) {
                return Win32Utils::same_path(p, item.wpath);
            }) - config.recent_projects.begin();
        };
        std::stable_sort(result.begin(), result.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
    } else {
        std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
            if (a.pinned != b.pinned) return a.pinned > b.pinned;
            const auto wa = Win32Utils::to_wstring(a.name), wb = Win32Utils::to_wstring(b.name);
            return CompareStringOrdinal(wa.c_str(), -1, wb.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        });
    }
    return result;
}

bool ProjectManager::toggle_pin(const std::string& path_utf8) {
    last_error.clear();
    std::wstring wpath = Win32Utils::to_wstring(path_utf8);
    for (auto& item : projects) {
        if (_wcsicmp(item.wpath.c_str(), wpath.c_str()) == 0) {
            if (!config.set_working_now(item.wpath, !item.pinned)) {
                last_error = "Could not save the pinned project.";
                return item.pinned;
            }
            item.pinned = !item.pinned;
            return item.pinned;
        }
    }
    return false;
}

bool ProjectManager::set_nickname(const std::string& path_utf8, const std::string& nickname_utf8) {
    std::wstring wpath = Win32Utils::to_wstring(path_utf8);
    std::wstring wnick = Win32Utils::to_wstring(nickname_utf8);
    if (!config.set_nickname(wpath, wnick)) return false;

    for (auto& item : projects) {
        if (_wcsicmp(item.wpath.c_str(), wpath.c_str()) == 0) {
            item.name = nickname_utf8.empty() ? item.folder : nickname_utf8;
            if (!item.name.empty()) {
                item.initial = two_char_monogram(item.name);
            }
            break;
        }
    }
    return true;
}

std::string ProjectManager::get_nickname(const std::string& path_utf8) const {
    std::wstring wpath = Win32Utils::to_wstring(path_utf8);
    return Win32Utils::to_utf8(config.get_nickname(wpath));
}

bool ProjectManager::record_launch(const std::string& path_utf8) {
    std::wstring wpath = Win32Utils::to_wstring(path_utf8);
    return config.add_recent(wpath);
}

size_t ProjectManager::get_pinned_count() const {
    size_t count = 0;
    for (const auto& item : projects) {
        if (item.pinned) count++;
    }
    return count;
}
