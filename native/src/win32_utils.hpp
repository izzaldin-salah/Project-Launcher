#pragma once

#include <string>
#include <windows.h>

namespace Win32Utils {
    // String conversions
    std::string to_utf8(const std::wstring& wstr);
    std::wstring to_wstring(const std::string& str);
    std::wstring normalize_path(const std::wstring& path);
    bool same_path(const std::wstring& left, const std::wstring& right);
    bool contains_ignore_case(const std::string& text, const std::string& query);
    std::string first_character(const std::string& text);

    // Current user display name
    std::wstring get_current_user_name();

    // Clipboard
    bool copy_to_clipboard(const std::wstring& text, HWND owner = nullptr);

    // Folder Picker Dialog
    bool pick_folder(HWND parent, std::wstring& out_path);
    bool pick_executable(HWND parent, std::wstring& out_path);
    bool pick_image(HWND parent, std::wstring& out_path);
    bool open_http_url(const std::wstring& url, HWND owner);
    bool open_in_explorer(const std::wstring& folder_path, HWND owner = nullptr);

    // Startup registry
    bool set_run_at_startup(bool enable);
    bool is_run_at_startup_enabled();

    // Single Instance
    constexpr UINT WM_SHOW_LAUNCHER = WM_APP + 102;
    HANDLE acquire_single_instance_mutex(const wchar_t* name);
    void focus_existing_instance(const wchar_t* window_title);

    // Global Hotkey (configurable, default Ctrl+Shift+P)
    constexpr int HOTKEY_ID_TOGGLE = 0x504C; // 'PL'
    struct GlobalHotkey {
        UINT modifiers = MOD_CONTROL | MOD_SHIFT;
        UINT vk = 'P';
        std::string canonical = "Ctrl+Shift+P";
    };
    bool parse_global_hotkey(const std::string& spec, GlobalHotkey& out);
    bool build_global_hotkey_from_event(bool ctrl, bool alt, bool shift, const std::string& slint_key,
                                        GlobalHotkey& out, bool& is_modifier_only);
    bool register_global_hotkey(HWND hwnd, const std::string& spec = "Ctrl+Shift+P");
    void unregister_global_hotkey(HWND hwnd);

    // System Tray
    constexpr UINT WM_TRAYICON = WM_USER + 101;
    bool add_tray_icon(HWND hwnd, UINT icon_id, const wchar_t* tooltip);
    bool remove_tray_icon(HWND hwnd);
    void show_tray_menu(HWND hwnd, POINT pt);
}
