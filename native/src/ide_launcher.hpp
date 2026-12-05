#pragma once

#include <string>
#include <vector>

struct DetectedIDE {
    std::string name;
    std::wstring exe_path;
    bool is_available = false;
};

class IDELauncher {
public:
    static std::wstring quote_argument(const std::wstring& argument);
    static std::vector<DetectedIDE> get_available_ides();
    static bool launch(const std::string& ide_name,
                       const std::wstring& project_path,
                       const std::wstring& custom_exe,
                       const std::wstring& custom_args,
                       std::string& out_error);

private:
    static std::wstring find_vs_code();
    static std::wstring find_antigravity();
    static std::wstring find_antigravity_ide();
    static std::wstring find_cursor();
    static std::wstring find_zed();
};
