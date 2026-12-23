#include "action_detector.hpp"
#include "win32_utils.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ActionDetector {
namespace {

constexpr size_t kMaxDetectedActions = 32;
constexpr size_t kMaxTaskRunnerTargets = 12;
constexpr size_t kMaxTextReadBytes = 128 * 1024;

std::string to_lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string trim_ascii(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

std::string read_text_capped(const std::filesystem::path& file, size_t max_bytes = kMaxTextReadBytes) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    std::string out(max_bytes, '\0');
    in.read(out.data(), static_cast<std::streamsize>(max_bytes));
    out.resize(static_cast<size_t>(in.gcount()));
    return out;
}

bool file_exists(const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

bool dir_exists(const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::is_directory(p, ec);
}

bool contains_ci(const std::string& haystack_lower, const char* needle_lower) {
    return haystack_lower.find(needle_lower) != std::string::npos;
}

std::string make_detected_id(const std::string& name) {
    std::string id = "detected-";
    for (unsigned char c : name) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') {
            id += static_cast<char>(c);
        } else {
            id += '-';
        }
    }
    if (id.size() > 64) id.resize(64);
    return id;
}

bool is_non_run_script(const std::string& lname) {
    static const char* EXACT[] = {
        "build", "lint", "format", "fmt", "test", "tests", "typecheck", "check", "clean",
        "prepare", "prebuild", "postbuild", "preinstall", "postinstall", "deploy", "release",
        "compile", "pack", "audit", "fix", "docs", "generate", "codegen", "migrate",
        "pub get", "docker down", "down", "stop"
    };
    for (const char* item : EXACT) if (lname == item) return true;
    static const char* PREFIXES[] = {
        "build:", "build-", "lint:", "lint-", "test:", "test-", "format:", "format-",
        "check:", "typecheck:", "clean:", "deploy:", "prebuild", "postbuild", "pretest", "posttest", "prepublish"
    };
    for (const char* p : PREFIXES) if (lname.rfind(p, 0) == 0) return true;
    return false;
}

int exact_dev_tier(const std::string& lname) {
    static const char* NAMES[] = {
        "dev", "run", "start", "serve", "develop", "server", "runserver", "watch", "local"
    };
    for (int i = 0; i < 9; ++i) if (lname == NAMES[i]) return i;
    return -1;
}

bool is_dev_like_script(const std::string& lname, const std::string& lcmd) {
    if (is_non_run_script(lname)) return false;
    static const char* NAME_HINTS[] = {
        "dev", "run", "start", "serve", "preview", "watch", "server", "app", "web", "up"
    };
    for (const char* h : NAME_HINTS) if (lname.find(h) != std::string::npos) return true;
    static const char* CMD_HINTS[] = {
        " dev", " start", " serve", "vite", "next dev", "nodemon", "tsx ",
        "cargo run", "cargo tauri dev", "go run", "flutter run", "dart run",
        "uvicorn", "flask run", "runserver", "streamlit run",
        "dotnet watch", "dotnet run", "artisan serve", "rails server",
        "spring-boot:run", "bootrun", "phx.server", "zig build run", "compose up"
    };
    for (const char* h : CMD_HINTS) if (lcmd.find(h) != std::string::npos) return true;
    return false;
}

// Determine the JS/TS package manager prefix for package.json scripts.
std::string detect_js_runner(const std::filesystem::path& dir, const nlohmann::json& pkg) {
    if (pkg.contains("packageManager") && pkg["packageManager"].is_string()) {
        const auto pm = to_lower_ascii(pkg["packageManager"].get<std::string>());
        if (pm.rfind("bun@", 0) == 0 || pm == "bun") return "bun run ";
        if (pm.rfind("pnpm@", 0) == 0 || pm == "pnpm") return "pnpm run ";
        if (pm.rfind("yarn@", 0) == 0 || pm == "yarn") return "yarn ";
        if (pm.rfind("npm@", 0) == 0 || pm == "npm") return "npm run ";
    }
    if (file_exists(dir / "bun.lock") || file_exists(dir / "bun.lockb")) return "bun run ";
    if (file_exists(dir / "pnpm-lock.yaml")) return "pnpm run ";
    if (file_exists(dir / "yarn.lock")) return "yarn ";
    return "npm run ";
}

// Pick the best Python invocation for Windows repos (prefers local .venv / venv, then uv/poetry, else python).
struct PythonRunner {
    std::string python_cmd;     // e.g. ".venv\\Scripts\\python.exe" or "uv run python" or "python"
    std::string module_prefix;  // e.g. ".venv\\Scripts\\python.exe -m " or "uv run " or "python -m "
};

PythonRunner detect_python_runner(const std::filesystem::path& dir) {
    if (file_exists(dir / ".venv" / "Scripts" / "python.exe")) {
        return { ".venv\\Scripts\\python.exe", ".venv\\Scripts\\python.exe -m " };
    }
    if (file_exists(dir / "venv" / "Scripts" / "python.exe")) {
        return { "venv\\Scripts\\python.exe", "venv\\Scripts\\python.exe -m " };
    }
    if (file_exists(dir / "uv.lock")) {
        return { "uv run python", "uv run " };
    }
    if (file_exists(dir / "poetry.lock")) {
        return { "poetry run python", "poetry run " };
    }
    return { "python", "python -m " };
}

std::string find_fastapi_target(const std::filesystem::path& dir) {
    struct Candidate { const char* rel_path; const char* module_name; };
    static const Candidate CANDIDATES[] = {
        { "main.py", "main" },
        { "app.py", "app" },
        { "server.py", "server" },
        { "api.py", "api" },
        { "app/main.py", "app.main" },
        { "src/main.py", "src.main" },
        { "api/main.py", "api.main" },
        { "backend/main.py", "backend.main" }
    };
    auto extract_app_var = [](const std::string& content) -> std::string {
        std::istringstream iss(content);
        std::string line;
        while (std::getline(iss, line)) {
            const auto pos = line.find("FastAPI(");
            if (pos == std::string::npos) continue;
            const auto eq = line.rfind('=', pos);
            if (eq == std::string::npos) continue;
            std::string lhs = trim_ascii(line.substr(0, eq));
            // Strip optional type annotation like "app: FastAPI"
            const auto colon = lhs.find(':');
            if (colon != std::string::npos) lhs = trim_ascii(lhs.substr(0, colon));
            if (!lhs.empty() && std::all_of(lhs.begin(), lhs.end(), [](unsigned char c) {
                return std::isalnum(c) || c == '_';
            })) {
                return lhs;
            }
        }
        return {};
    };
    std::string fallback_mod;
    for (const auto& c : CANDIDATES) {
        const auto fp = dir / c.rel_path;
        if (!file_exists(fp)) continue;
        if (fallback_mod.empty()) fallback_mod = std::string(c.module_name) + ":app";
        const auto content = read_text_capped(fp, 32 * 1024);
        const auto var = extract_app_var(content);
        if (!var.empty()) return std::string(c.module_name) + ":" + var;
    }
    return fallback_mod;
}

bool is_valid_task_identifier(const std::string& name) {
    if (name.empty() || name.size() > 48) return false;
    if (name[0] == '_' || name[0] == '.' || name[0] == '-') return false;
    return std::all_of(name.begin(), name.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '-' || c == '_' || c == ':';
    });
}

} // namespace

int primary_action_rank(const QuickAction& a) {
    const bool is_custom = a.id.rfind("detected-", 0) != 0;
    const auto lname = to_lower_ascii(a.name);
    const auto lcmd = to_lower_ascii(Win32Utils::to_utf8(a.command));
    const int exact = exact_dev_tier(lname);
    if (exact >= 0) return is_custom ? exact : (10 + exact);
    if (is_dev_like_script(lname, lcmd)) return is_custom ? 9 : 22;
    if (!is_non_run_script(lname)) return is_custom ? 30 : 40;
    return is_custom ? 50 : 60;
}

const QuickAction* primary_action(const std::vector<QuickAction>& list) {
    if (list.empty()) return nullptr;
    const QuickAction* best = &list.front();
    int best_rank = primary_action_rank(*best);
    for (size_t i = 1; i < list.size(); ++i) {
        const int r = primary_action_rank(list[i]);
        if (r < best_rank) {
            best = &list[i];
            best_rank = r;
        }
    }
    return best;
}

std::vector<QuickAction> detect(const std::wstring& project_dir) {
    std::vector<QuickAction> detected;
    const std::filesystem::path dir(project_dir);
    if (!dir_exists(dir)) return detected;

    auto add_script = [&](const std::string& name, const std::string& raw_cmd, bool is_server = true) {
        if (detected.size() >= kMaxDetectedActions) return;
        const auto clean_name = trim_ascii(name);
        const auto clean_cmd = trim_ascii(raw_cmd);
        if (clean_name.empty() || clean_cmd.empty()) return;
        const auto id = make_detected_id(clean_name);
        const auto lname = to_lower_ascii(clean_name);
        const bool exists = std::any_of(detected.begin(), detected.end(), [&](const auto& existing) {
            return existing.id == id || to_lower_ascii(existing.name) == lname;
        });
        if (exists) return;
        const auto lcmd = to_lower_ascii(clean_cmd);
        const bool inferred_server = is_server && !is_non_run_script(lname)
            && (exact_dev_tier(lname) >= 0 || is_dev_like_script(lname, lcmd));
        QuickAction a{ id, clean_name, Win32Utils::to_wstring(clean_cmd), L"", true, inferred_server, "" };
        if (a.valid()) detected.push_back(std::move(a));
    };

    // -------------------------------------------------------------------------
    // 0. Custom Launchdeck config (.launchdeck.json) — highest priority
    // -------------------------------------------------------------------------
    const auto launch_cfg = dir / ".launchdeck.json";
    if (file_exists(launch_cfg)) {
        try {
            std::ifstream in(launch_cfg, std::ios::binary);
            const auto j = nlohmann::json::parse(in, nullptr, false, true);
            if (!j.is_discarded() && j.is_object() && j.contains("scripts") && j["scripts"].is_object()) {
                for (const auto& [k, v] : j["scripts"].items()) {
                    if (v.is_string()) add_script(k, v.get<std::string>(), true);
                }
            }
        } catch (...) {}
    }

    // -------------------------------------------------------------------------
    // 1. JavaScript / TypeScript / Node ecosystem (package.json, deno.json)
    // -------------------------------------------------------------------------
    bool has_js_scripts = false;
    const auto pkg_file = dir / "package.json";
    if (file_exists(pkg_file)) {
        try {
            std::ifstream in(pkg_file, std::ios::binary);
            const auto j = nlohmann::json::parse(in, nullptr, false);
            if (!j.is_discarded() && j.is_object() && j.contains("scripts") && j["scripts"].is_object()) {
                const std::string runner = detect_js_runner(dir, j);
                for (const auto& [k, v] : j["scripts"].items()) {
                    if (v.is_string()) {
                        add_script(k, runner + k, true);
                        has_js_scripts = true;
                    }
                }
            }
        } catch (...) {}
    }

    for (const char* deno_cfg : { "deno.json", "deno.jsonc" }) {
        const auto fp = dir / deno_cfg;
        if (!file_exists(fp)) continue;
        try {
            std::ifstream in(fp, std::ios::binary);
            const auto j = nlohmann::json::parse(in, nullptr, false, true);
            if (!j.is_discarded() && j.is_object() && j.contains("tasks") && j["tasks"].is_object()) {
                for (const auto& [k, v] : j["tasks"].items()) {
                    if (v.is_string() || (v.is_object() && v.contains("command"))) {
                        add_script(k, "deno task " + k, true);
                    }
                }
            }
        } catch (...) {}
        break;
    }

    // -------------------------------------------------------------------------
    // 2. Python ecosystem (Django, FastAPI, Flask, Streamlit, generic Python)
    // -------------------------------------------------------------------------
    const bool has_manage_py = file_exists(dir / "manage.py");
    const bool has_pyproject = file_exists(dir / "pyproject.toml");
    const bool has_requirements = file_exists(dir / "requirements.txt") || file_exists(dir / "requirements-dev.txt");
    const bool has_pipfile = file_exists(dir / "Pipfile");
    const bool has_py_entry = file_exists(dir / "main.py") || file_exists(dir / "app.py")
        || file_exists(dir / "streamlit_app.py") || file_exists(dir / "wsgi.py");

    if (has_manage_py || has_pyproject || has_requirements || has_pipfile || has_py_entry) {
        const auto py = detect_python_runner(dir);
        std::string py_deps;
        if (has_pyproject) py_deps += to_lower_ascii(read_text_capped(dir / "pyproject.toml", 64 * 1024)) + "\n";
        if (file_exists(dir / "requirements.txt")) py_deps += to_lower_ascii(read_text_capped(dir / "requirements.txt", 32 * 1024)) + "\n";
        if (file_exists(dir / "requirements-dev.txt")) py_deps += to_lower_ascii(read_text_capped(dir / "requirements-dev.txt", 32 * 1024)) + "\n";
        if (has_pipfile) py_deps += to_lower_ascii(read_text_capped(dir / "Pipfile", 32 * 1024)) + "\n";

        bool added_py_server = false;
        if (has_manage_py) {
            add_script("runserver", py.python_cmd + " manage.py runserver", true);
            add_script("migrate", py.python_cmd + " manage.py migrate", false);
            add_script("test", py.python_cmd + " manage.py test", false);
            added_py_server = true;
        }
        if (!added_py_server && (contains_ci(py_deps, "fastapi") || contains_ci(py_deps, "uvicorn"))) {
            const auto target = find_fastapi_target(dir);
            if (!target.empty()) {
                add_script("dev", py.module_prefix + "uvicorn " + target + " --reload", true);
                added_py_server = true;
            }
        }
        if (!added_py_server && contains_ci(py_deps, "streamlit")) {
            const char* entry = file_exists(dir / "streamlit_app.py") ? "streamlit_app.py"
                : (file_exists(dir / "app.py") ? "app.py" : (file_exists(dir / "main.py") ? "main.py" : nullptr));
            if (entry) {
                add_script("dev", py.module_prefix + "streamlit run " + entry, true);
                added_py_server = true;
            }
        }
        if (!added_py_server && contains_ci(py_deps, "flask")) {
            add_script("dev", py.module_prefix + "flask run --debug", true);
            added_py_server = true;
        }
        if (!added_py_server) {
            if (file_exists(dir / "main.py")) {
                add_script("run", py.python_cmd + " main.py", true);
            } else if (file_exists(dir / "app.py")) {
                add_script("run", py.python_cmd + " app.py", true);
            }
        }
        if (!has_manage_py && (contains_ci(py_deps, "pytest") || file_exists(dir / "pytest.ini")
            || file_exists(dir / "conftest.py") || (has_pyproject && dir_exists(dir / "tests")))) {
            add_script("test", py.module_prefix + "pytest", false);
        }
    }

    // -------------------------------------------------------------------------
    // 3. Rust ecosystem (Cargo.toml + Tauri)
    // -------------------------------------------------------------------------
    const bool has_tauri = file_exists(dir / "src-tauri" / "tauri.conf.json") || file_exists(dir / "tauri.conf.json");
    if (has_tauri && !has_js_scripts) {
        add_script("tauri dev", "cargo tauri dev", true);
    }
    if (file_exists(dir / "Cargo.toml")) {
        const auto cargo = read_text_capped(dir / "Cargo.toml", 64 * 1024);
        const bool has_bin = file_exists(dir / "src" / "main.rs") || cargo.find("[[bin]]") != std::string::npos;
        if (has_bin) add_script("run", "cargo run", true);
        add_script("test", "cargo test", false);
        add_script("build", "cargo build", false);
        add_script("check", "cargo check", false);
    }

    // -------------------------------------------------------------------------
    // 4. Flutter & Dart (pubspec.yaml)
    // -------------------------------------------------------------------------
    if (file_exists(dir / "pubspec.yaml")) {
        const auto pubspec = to_lower_ascii(read_text_capped(dir / "pubspec.yaml", 64 * 1024));
        const bool is_flutter = contains_ci(pubspec, "sdk: flutter") || contains_ci(pubspec, "\nflutter:");
        if (is_flutter) {
            add_script("run", "flutter run", true);
            add_script("test", "flutter test", false);
            add_script("pub get", "flutter pub get", false);
        } else {
            if (dir_exists(dir / "bin") || file_exists(dir / "main.dart")) {
                add_script("run", "dart run", true);
            }
            add_script("test", "dart test", false);
        }
    }

    // -------------------------------------------------------------------------
    // 5. Go (go.mod)
    // -------------------------------------------------------------------------
    if (file_exists(dir / "go.mod")) {
        if (file_exists(dir / "main.go")) {
            add_script("run", "go run .", true);
        } else if (dir_exists(dir / "cmd")) {
            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator(dir / "cmd", ec)) {
                if (!entry.is_directory(ec)) continue;
                if (file_exists(entry.path() / "main.go")) {
                    const auto sub = Win32Utils::to_utf8(entry.path().filename().wstring());
                    add_script("run", "go run ./cmd/" + sub, true);
                    break;
                }
            }
        }
        add_script("test", "go test ./...", false);
        add_script("build", "go build ./...", false);
    }

    // -------------------------------------------------------------------------
    // 6. .NET / C# (*.csproj, *.fsproj, *.sln)
    // -------------------------------------------------------------------------
    {
        bool has_proj = false;
        bool has_web_sdk = false;
        bool has_sln = false;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const auto ext = to_lower_ascii(Win32Utils::to_utf8(entry.path().extension().wstring()));
            if (ext == ".csproj" || ext == ".fsproj") {
                has_proj = true;
                const auto xml = read_text_capped(entry.path(), 16 * 1024);
                if (xml.find("Microsoft.NET.Sdk.Web") != std::string::npos
                    || xml.find("Microsoft.NET.Sdk.BlazorWebAssembly") != std::string::npos) {
                    has_web_sdk = true;
                }
            } else if (ext == ".sln") {
                has_sln = true;
            }
        }
        if (has_proj || has_sln) {
            if (has_proj && has_web_sdk) add_script("watch", "dotnet watch run", true);
            if (has_proj) add_script("run", "dotnet run", true);
            add_script("build", "dotnet build", false);
            add_script("test", "dotnet test", false);
        }
    }

    // -------------------------------------------------------------------------
    // 7. PHP / Laravel / Composer (artisan, composer.json)
    // -------------------------------------------------------------------------
    if (file_exists(dir / "artisan")) {
        add_script("serve", "php artisan serve", true);
        add_script("test", "php artisan test", false);
    }
    if (file_exists(dir / "composer.json")) {
        try {
            std::ifstream in(dir / "composer.json", std::ios::binary);
            const auto j = nlohmann::json::parse(in, nullptr, false);
            if (!j.is_discarded() && j.is_object() && j.contains("scripts") && j["scripts"].is_object()) {
                for (const auto& [k, v] : j["scripts"].items()) {
                    const auto lk = to_lower_ascii(k);
                    if (lk.rfind("pre-", 0) == 0 || lk.rfind("post-", 0) == 0) continue;
                    if (v.is_string() || v.is_array()) {
                        add_script(k, "composer run-script " + k, true);
                    }
                }
            }
        } catch (...) {}
    }

    // -------------------------------------------------------------------------
    // 8. Ruby / Rails (bin/rails, config/routes.rb, Rakefile)
    // -------------------------------------------------------------------------
    if (file_exists(dir / "bin" / "rails") || (file_exists(dir / "Gemfile") && file_exists(dir / "config" / "routes.rb"))) {
        add_script("server", "bundle exec rails server", true);
        add_script("test", "bundle exec rails test", false);
    } else if (file_exists(dir / "Gemfile") && file_exists(dir / "Rakefile")) {
        add_script("test", "bundle exec rake test", false);
    }

    // -------------------------------------------------------------------------
    // 9. Java / Kotlin (Maven pom.xml, Gradle build.gradle / build.gradle.kts)
    // -------------------------------------------------------------------------
    if (file_exists(dir / "pom.xml")) {
        const std::string mvn = file_exists(dir / "mvnw.cmd") ? "mvnw.cmd" : "mvn";
        const auto pom = to_lower_ascii(read_text_capped(dir / "pom.xml", 64 * 1024));
        if (contains_ci(pom, "spring-boot")) {
            add_script("dev", mvn + " spring-boot:run", true);
        }
        add_script("test", mvn + " test", false);
        add_script("build", mvn + " package -DskipTests", false);
    }
    const auto gradle_file = file_exists(dir / "build.gradle.kts") ? (dir / "build.gradle.kts")
        : (file_exists(dir / "build.gradle") ? (dir / "build.gradle") : std::filesystem::path{});
    if (!gradle_file.empty()) {
        const std::string gr = file_exists(dir / "gradlew.bat") ? "gradlew.bat" : "gradle";
        const auto gr_text = to_lower_ascii(read_text_capped(gradle_file, 64 * 1024));
        if (contains_ci(gr_text, "spring-boot") || contains_ci(gr_text, "org.springframework.boot")) {
            add_script("dev", gr + " bootRun", true);
        } else if (contains_ci(gr_text, "application")) {
            add_script("run", gr + " run", true);
        }
        add_script("test", gr + " test", false);
        add_script("build", gr + " build", false);
    }

    // -------------------------------------------------------------------------
    // 10. C++ / CMake (CMakeLists.txt)
    // -------------------------------------------------------------------------
    if (file_exists(dir / "CMakeLists.txt")) {
        const bool configured = file_exists(dir / "build" / "CMakeCache.txt");
        add_script("build", configured ? "cmake --build build" : "cmake -S . -B build && cmake --build build", false);
        const auto cmake_txt = to_lower_ascii(read_text_capped(dir / "CMakeLists.txt", 64 * 1024));
        if (contains_ci(cmake_txt, "include(ctest)") || contains_ci(cmake_txt, "enable_testing(")) {
            add_script("test", "ctest --test-dir build --output-on-failure", false);
        }
    }

    // -------------------------------------------------------------------------
    // 11. Elixir (mix.exs) & Zig (build.zig)
    // -------------------------------------------------------------------------
    if (file_exists(dir / "mix.exs")) {
        const auto mix = to_lower_ascii(read_text_capped(dir / "mix.exs", 32 * 1024));
        if (contains_ci(mix, ":phoenix")) add_script("server", "mix phx.server", true);
        add_script("test", "mix test", false);
    }
    if (file_exists(dir / "build.zig")) {
        add_script("run", "zig build run", true);
        add_script("build", "zig build", false);
        add_script("test", "zig build test", false);
    }

    // -------------------------------------------------------------------------
    // 12. Docker Compose (compose.yaml / docker-compose.yml — NOT bare Dockerfile)
    // -------------------------------------------------------------------------
    for (const char* dc : { "compose.yaml", "compose.yml", "docker-compose.yaml", "docker-compose.yml" }) {
        if (file_exists(dir / dc)) {
            add_script("docker up", "docker compose up", true);
            add_script("docker down", "docker compose down", false);
            break;
        }
    }

    // -------------------------------------------------------------------------
    // 13. Task Runners (Justfile, Taskfile.yml, Makefile)
    // -------------------------------------------------------------------------
    for (const char* jf : { "Justfile", "justfile" }) {
        if (!file_exists(dir / jf)) continue;
        std::istringstream iss(read_text_capped(dir / jf, 32 * 1024));
        std::string line;
        size_t added = 0;
        while (std::getline(iss, line) && added < kMaxTaskRunnerTargets) {
            if (line.empty() || std::isspace(static_cast<unsigned char>(line[0])) || line[0] == '#' || line[0] == '@') continue;
            if (line.rfind("set ", 0) == 0 || line.rfind("export ", 0) == 0 || line.rfind("alias ", 0) == 0 || line.rfind("import", 0) == 0) continue;
            const auto colon = line.find(':');
            if (colon == std::string::npos || (colon + 1 < line.size() && line[colon + 1] == '=')) continue;
            // Recipe header may have parameters: "dev port='3000':" — take first token before space/colon
            const auto header = trim_ascii(line.substr(0, colon));
            const auto sp = header.find_first_of(" \t");
            // Skip recipes that require positional arguments so one-click run succeeds
            if (sp != std::string::npos) continue;
            if (!is_valid_task_identifier(header)) continue;
            add_script(header, "just " + header, true);
            ++added;
        }
        break;
    }

    for (const char* tf : { "Taskfile.yml", "Taskfile.yaml" }) {
        if (!file_exists(dir / tf)) continue;
        std::istringstream iss(read_text_capped(dir / tf, 32 * 1024));
        std::string line;
        bool in_tasks = false;
        size_t task_indent = 0;
        size_t added = 0;
        while (std::getline(iss, line) && added < kMaxTaskRunnerTargets) {
            const auto first_ns = line.find_first_not_of(" \t");
            if (first_ns == std::string::npos || line[first_ns] == '#') continue;
            const auto trimmed = trim_ascii(line);
            if (first_ns == 0) {
                in_tasks = (trimmed == "tasks:");
                task_indent = 0;
                continue;
            }
            if (!in_tasks) continue;
            if (task_indent == 0) task_indent = first_ns;
            if (first_ns != task_indent) continue;
            const auto colon = trimmed.find(':');
            if (colon == std::string::npos) continue;
            const auto tname = trim_ascii(trimmed.substr(0, colon));
            if (!is_valid_task_identifier(tname)) continue;
            add_script(tname, "task " + tname, true);
            ++added;
        }
        break;
    }

    for (const char* mf : { "Makefile", "makefile", "GNUmakefile" }) {
        if (!file_exists(dir / mf)) continue;
        std::istringstream iss(read_text_capped(dir / mf, 32 * 1024));
        std::string line;
        size_t added = 0;
        while (std::getline(iss, line) && added < kMaxTaskRunnerTargets) {
            if (line.empty() || std::isspace(static_cast<unsigned char>(line[0])) || line[0] == '#' || line[0] == '.') continue;
            const auto colon = line.find(':');
            if (colon == std::string::npos) continue;
            // Ignore variable assignments like VAR := val, VAR ?= val, VAR = val
            if (colon + 1 < line.size() && line[colon + 1] == '=') continue;
            const auto before = line.substr(0, colon);
            if (before.find('=') != std::string::npos || before.find('%') != std::string::npos || before.find('$') != std::string::npos) continue;
            const auto target = trim_ascii(before);
            if (target.find_first_of(" \t/") != std::string::npos) continue;
            if (!is_valid_task_identifier(target)) continue;
            add_script(target, "make " + target, true);
            ++added;
        }
        break;
    }

    std::stable_sort(detected.begin(), detected.end(), [](const QuickAction& a, const QuickAction& b) {
        return primary_action_rank(a) < primary_action_rank(b);
    });
    return detected;
}

} // namespace ActionDetector
