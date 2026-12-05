#include "ide_launcher.hpp"
#include "win32_utils.hpp"
#include <windows.h>
#include <filesystem>
#include <algorithm>

namespace {
bool file_exists(const std::wstring& path) {
    std::error_code ec;
    return !path.empty() && std::filesystem::is_regular_file(path, ec);
}
std::wstring search_path(const wchar_t* filename) {
    const auto paths = _wgetenv(L"PATH");
    if (!paths) return {};
    DWORD length = SearchPathW(paths, filename, nullptr, 0, nullptr, nullptr);
    if (!length) return {};
    std::wstring result(length, L'\0');
    const auto used = SearchPathW(paths, filename, nullptr, length, result.data(), nullptr);
    if (!used || used >= length) return {};
    result.resize(used);
    return result;
}
struct EditorSpec {
    std::vector<const wchar_t*> executables;
    std::vector<const wchar_t*> cli_wrappers;
    std::vector<const wchar_t*> install_dirs;
    const wchar_t* scoop_app = nullptr;
};

bool matches_any_executable(const std::filesystem::path& path, const std::vector<const wchar_t*>& executables) {
    const auto filename = path.filename().wstring();
    for (const wchar_t* exe : executables) {
        if (_wcsicmp(filename.c_str(), exe) == 0) return true;
    }
    return false;
}

std::wstring clean_registry_path(std::wstring raw) {
    raw.resize(wcslen(raw.c_str()));
    while (!raw.empty() && (raw.front() == L' ' || raw.front() == L'\t')) raw.erase(raw.begin());
    while (!raw.empty() && (raw.back() == L' ' || raw.back() == L'\t')) raw.pop_back();
    if (raw.size() >= 2 && raw.front() == L'"') {
        const auto closing = raw.find(L'"', 1);
        if (closing != std::wstring::npos) return raw.substr(1, closing - 1);
    }
    // Strip trailing ",0" / ",-1" icon index from DisplayIcon values.
    const auto comma = raw.rfind(L',');
    if (comma != std::wstring::npos) {
        bool digits = comma + 1 < raw.size();
        for (size_t i = comma + 1; i < raw.size() && digits; ++i) {
            const wchar_t ch = raw[i];
            if (!(ch >= L'0' && ch <= L'9') && !(i == comma + 1 && ch == L'-')) digits = false;
        }
        if (digits) raw.resize(comma);
    }
    while (!raw.empty() && (raw.back() == L' ' || raw.back() == L'\t')) raw.pop_back();
    return raw;
}

std::wstring read_reg_string(HKEY root, const wchar_t* subkey, const wchar_t* value_name) {
    DWORD bytes = 0;
    if (RegGetValueW(root, subkey, value_name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS || !bytes)
        return {};
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, subkey, value_name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, value.data(), &bytes) != ERROR_SUCCESS)
        return {};
    return clean_registry_path(std::move(value));
}

std::wstring resolve_sibling_gui(const std::filesystem::path& bin_item, const std::vector<const wchar_t*>& executables) {
    for (const auto& base : {bin_item.parent_path().parent_path(), bin_item.parent_path()}) {
        if (base.empty()) continue;
        for (const wchar_t* exe : executables) {
            const auto candidate = base / exe;
            if (file_exists(candidate.wstring())) return candidate.wstring();
        }
    }
    return {};
}

std::wstring detect_uninstall_registry(const std::vector<const wchar_t*>& executables) {
    static const wchar_t* UNINSTALL_SUBKEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
    struct RootView { HKEY hive; REGSAM flags; };
    for (const auto rv : {RootView{HKEY_CURRENT_USER, 0}, RootView{HKEY_LOCAL_MACHINE, 0}, RootView{HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY}}) {
        HKEY uninstall = nullptr;
        if (RegOpenKeyExW(rv.hive, UNINSTALL_SUBKEY, 0, KEY_READ | rv.flags, &uninstall) != ERROR_SUCCESS) continue;
        wchar_t name[256] = {};
        for (DWORD idx = 0;; ++idx) {
            DWORD len = 256;
            if (RegEnumKeyExW(uninstall, idx, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            HKEY entry = nullptr;
            if (RegOpenKeyExW(uninstall, name, 0, KEY_READ | rv.flags, &entry) != ERROR_SUCCESS) continue;
            const auto loc = clean_registry_path(read_reg_string(entry, nullptr, L"InstallLocation"));
            const auto icon = clean_registry_path(read_reg_string(entry, nullptr, L"DisplayIcon"));
            RegCloseKey(entry);
            if (!loc.empty()) {
                for (const wchar_t* exe : executables) {
                    const auto candidate = (std::filesystem::path(loc) / exe).wstring();
                    if (file_exists(candidate)) { RegCloseKey(uninstall); return candidate; }
                }
            }
            if (!icon.empty() && matches_any_executable(icon, executables) && file_exists(icon)) {
                RegCloseKey(uninstall);
                return icon;
            }
        }
        RegCloseKey(uninstall);
    }
    return {};
}

std::wstring detect_editor(const EditorSpec& spec) {
    // 1. Registry App Paths (HKCU then HKLM)
    for (const wchar_t* exe : spec.executables) {
        const std::wstring subkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + std::wstring(exe);
        for (const auto key : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
            const auto value = read_reg_string(key, subkey.c_str(), nullptr);
            if (file_exists(value)) return value;
        }
    }

    // 2. Executable on PATH (resolve GUI binary alongside CLI bin/ wrappers when present)
    for (const wchar_t* exe : spec.executables) {
        const auto on_path = search_path(exe);
        if (!file_exists(on_path)) continue;
        if (const auto gui = resolve_sibling_gui(on_path, spec.executables); !gui.empty()) return gui;
        return on_path;
    }

    // 3. Batch wrappers (.cmd) on PATH live under bin/ beside their real .exe
    for (const wchar_t* wrapper : spec.cli_wrappers) {
        const auto found = search_path(wrapper);
        if (found.empty()) continue;
        if (const auto gui = resolve_sibling_gui(found, spec.executables); !gui.empty()) return gui;
    }

    // 4. Standard per-user and machine-wide install folders
    for (const wchar_t* dir_name : spec.install_dirs) {
        if (const auto local = _wgetenv(L"LOCALAPPDATA")) {
            for (const auto& base : {std::filesystem::path(local) / L"Programs" / dir_name, std::filesystem::path(local) / dir_name}) {
                for (const wchar_t* exe : spec.executables) {
                    if (const auto p = (base / exe).wstring(); file_exists(p)) return p;
                    if (const auto p = (base / L"bin" / exe).wstring(); file_exists(p)) return p;
                }
            }
        }
        for (const wchar_t* env_var : {L"ProgramFiles", L"ProgramFiles(x86)"}) {
            if (const auto base = _wgetenv(env_var)) {
                for (const wchar_t* exe : spec.executables) {
                    if (const auto p = (std::filesystem::path(base) / dir_name / exe).wstring(); file_exists(p)) return p;
                    if (const auto p = (std::filesystem::path(base) / dir_name / L"bin" / exe).wstring(); file_exists(p)) return p;
                }
            }
        }
    }

    // 5. Scoop and WindowsApps shims/installs
    if (spec.scoop_app) {
        if (const auto profile = _wgetenv(L"USERPROFILE")) {
            for (const wchar_t* exe : spec.executables) {
                const auto candidate = (std::filesystem::path(profile) / L"scoop" / L"apps" / spec.scoop_app / L"current" / exe).wstring();
                if (file_exists(candidate)) return candidate;
            }
        }
    }
    if (const auto local = _wgetenv(L"LOCALAPPDATA")) {
        for (const wchar_t* exe : spec.executables) {
            const auto candidate = (std::filesystem::path(local) / L"Microsoft" / L"WindowsApps" / exe).wstring();
            if (file_exists(candidate)) return candidate;
        }
    }

    // 6. Registry Uninstall InstallLocation / DisplayIcon fallback
    return detect_uninstall_registry(spec.executables);
}
}

std::wstring IDELauncher::find_vs_code() {
    return detect_editor({{L"Code.exe"}, {L"code.cmd"}, {L"Microsoft VS Code"}, L"vscode"});
}
std::wstring IDELauncher::find_antigravity() {
    return detect_editor({{L"Antigravity.exe"}, {L"antigravity.cmd"}, {L"Antigravity", L"antigravity"}, nullptr});
}
std::wstring IDELauncher::find_antigravity_ide() {
    return detect_editor({{L"Antigravity IDE.exe"}, {L"antigravity-ide.cmd"}, {L"Antigravity IDE", L"Google\\Antigravity IDE"}, nullptr});
}
std::wstring IDELauncher::find_cursor() {
    return detect_editor({{L"Cursor.exe"}, {L"cursor.cmd"}, {L"cursor", L"Cursor"}, nullptr});
}
std::wstring IDELauncher::find_zed() {
    return detect_editor({{L"Zed.exe", L"zed.exe"}, {L"zed.cmd"}, {L"Zed", L"Zed Industries\\Zed"}, L"zed"});
}

std::vector<DetectedIDE> IDELauncher::get_available_ides() {
    std::vector<DetectedIDE> editors;
    for (auto item : {
             DetectedIDE{"Visual Studio Code", find_vs_code()},
             DetectedIDE{"Antigravity", find_antigravity()},
             DetectedIDE{"Antigravity IDE", find_antigravity_ide()},
             DetectedIDE{"Cursor", find_cursor()},
             DetectedIDE{"Zed", find_zed()},
         }) {
        item.is_available = !item.exe_path.empty();
        editors.push_back(std::move(item));
    }
    wchar_t system[MAX_PATH] = {};
    if (GetWindowsDirectoryW(system, MAX_PATH)) editors.push_back({"System default", std::wstring(system) + L"\\explorer.exe", true});
    return editors;
}

std::wstring IDELauncher::quote_argument(const std::wstring& argument) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t character : argument) {
        if (character == L'\\') { ++slashes; continue; }
        if (character == L'\"') result.append(slashes * 2 + 1, L'\\');
        else result.append(slashes, L'\\');
        slashes = 0;
        result += character;
    }
    result.append(slashes * 2, L'\\');
    return result + L"\"";
}

bool IDELauncher::launch(const std::string& ide_name, const std::wstring& project_path,
    const std::wstring& custom_exe, const std::wstring& custom_args, std::string& error) {
    error.clear();
    std::error_code ec;
    const auto directory = Win32Utils::normalize_path(project_path);
    if (!std::filesystem::is_directory(directory, ec)) {
        error = "Project directory is missing or inaccessible.";
        return false;
    }
    std::wstring executable, arguments;
    const auto editors = get_available_ides();
    const auto found = std::find_if(editors.begin(), editors.end(), [&](const auto& editor) { return editor.name == ide_name; });
    if (found != editors.end()) executable = found->exe_path;
    else { executable = custom_exe; arguments = custom_args; }
    if (!file_exists(executable)) {
        error = "Editor unavailable. Choose an installed editor or configure its executable in Settings.";
        return false;
    }
    if (_wcsicmp(std::filesystem::path(executable).extension().c_str(), L".exe") != 0) {
        error = "Choose the editor's .exe application, rather than a command script.";
        return false;
    }
    const auto quoted_path = quote_argument(directory);
    std::wstring expanded;
    bool inserted = false;
    for (size_t i = 0; i < arguments.size();) {
        if (arguments.compare(i, 8, L"\"{path}\"") == 0) {
            expanded += quoted_path; i += 8; inserted = true;
        } else if (arguments.compare(i, 6, L"{path}") == 0) {
            expanded += quoted_path; i += 6; inserted = true;
        } else expanded += arguments[i++];
    }
    if (!inserted) expanded += L" " + quoted_path;
    auto command = quote_argument(executable) + L" " + expanded;
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
        directory.c_str(), &startup, &process)) {
        error = "Windows could not launch the editor (error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}
