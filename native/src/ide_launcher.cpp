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
std::wstring detect(const wchar_t* executable, const wchar_t* command, const wchar_t* install_directory) {
    for (const auto key : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        const std::wstring subkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + std::wstring(executable);
        DWORD bytes = 0;
        if (RegGetValueW(key, subkey.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) == ERROR_SUCCESS) {
            std::wstring value(bytes / sizeof(wchar_t), L'\0');
            if (RegGetValueW(key, subkey.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value.data(), &bytes) == ERROR_SUCCESS) {
                value.resize(wcslen(value.c_str()));
                if (file_exists(value)) return value;
            }
        }
    }
    auto path = search_path(executable);
    if (file_exists(path)) return path;
    // VS Code-based command wrappers live in bin/, beside their real editor.
    // Resolve the executable; never pass a batch file to CreateProcessW.
    const auto wrapper = search_path(command);
    if (!wrapper.empty()) {
        const auto candidate = std::filesystem::path(wrapper).parent_path().parent_path() / executable;
        if (file_exists(candidate.wstring())) return candidate.wstring();
    }
    for (const auto variable : {L"LOCALAPPDATA", L"ProgramFiles", L"ProgramFiles(x86)"}) {
        if (const auto base = _wgetenv(variable)) {
            auto directory = std::filesystem::path(base);
            if (std::wstring(variable) == L"LOCALAPPDATA") directory /= L"Programs";
            auto candidate = directory / install_directory / executable;
            if (file_exists(candidate.wstring())) return candidate.wstring();
        }
    }
    return {};
}
}

std::wstring IDELauncher::find_vs_code() { return detect(L"Code.exe", L"code.cmd", L"Microsoft VS Code"); }
std::wstring IDELauncher::find_antigravity() { return detect(L"Antigravity.exe", L"antigravity.cmd", L"Antigravity"); }
std::wstring IDELauncher::find_cursor() { return detect(L"Cursor.exe", L"cursor.cmd", L"cursor"); }

std::vector<DetectedIDE> IDELauncher::get_available_ides() {
    std::vector<DetectedIDE> editors;
    for (auto item : {DetectedIDE{"Visual Studio Code", find_vs_code()}, DetectedIDE{"Antigravity", find_antigravity()},
                      DetectedIDE{"Cursor", find_cursor()}}) {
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
