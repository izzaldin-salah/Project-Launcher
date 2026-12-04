#include "win32_utils.hpp"
#include <shlobj.h>
#include <shellapi.h>
#include <filesystem>
#include <iostream>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Win32Utils {

    std::string to_utf8(const std::wstring& wstr) {
        if (wstr.empty()) return {};
        int size_needed = WideCharToMultiByte(CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), NULL, 0, NULL, NULL);
        std::string str(size_needed, 0);
        WideCharToMultiByte(CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), str.data(), size_needed, NULL, NULL);
        return str;
    }

    std::wstring to_wstring(const std::string& str) {
        if (str.empty()) return {};
        int size_needed = MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), NULL, 0);
        std::wstring wstr(size_needed, 0);
        MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), wstr.data(), size_needed);
        return wstr;
    }

    std::wstring get_current_user_name() {
        wchar_t username[256];
        DWORD size = 256;
        if (GetUserNameW(username, &size)) {
            return std::wstring(username);
        }
        return L"User";
    }

    std::wstring normalize_path(const std::wstring& path) {
        if (path.empty()) return {};
        std::error_code ec;
        auto absolute = std::filesystem::absolute(std::filesystem::path(path), ec);
        if (ec) return {};
        auto normalized = absolute.lexically_normal();
        while (normalized != normalized.root_path() && normalized.filename().empty()) normalized = normalized.parent_path();
        return normalized.make_preferred().wstring();
    }

    bool same_path(const std::wstring& left, const std::wstring& right) {
        const auto a = normalize_path(left), b = normalize_path(right);
        return !a.empty() && !b.empty() && CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
    }

    bool contains_ignore_case(const std::string& text, const std::string& query) {
        const auto source = to_wstring(text), needle = to_wstring(query);
        if (needle.empty()) return true;
        return FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE,
            source.c_str(), static_cast<int>(source.size()), needle.c_str(), static_cast<int>(needle.size()),
            nullptr, nullptr, nullptr, 0) >= 0;
    }

    std::string first_character(const std::string& text) {
        const auto wide = to_wstring(text);
        if (wide.empty()) return "P";
        const size_t count = wide[0] >= 0xd800 && wide[0] <= 0xdbff && wide.size() > 1 ? 2 : 1;
        std::wstring first = wide.substr(0, count);
        CharUpperBuffW(first.data(), static_cast<DWORD>(first.size()));
        return to_utf8(first);
    }

    bool copy_to_clipboard(const std::wstring& text, HWND owner) {
        if (!owner || !IsWindow(owner)) return false;
        size_t bytes = (text.length() + 1) * sizeof(wchar_t);
        HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!hGlob) return false;
        void* pMem = GlobalLock(hGlob);
        if (!pMem) { GlobalFree(hGlob); return false; }
        memcpy(pMem, text.c_str(), bytes);
        GlobalUnlock(hGlob);
        if (!OpenClipboard(owner)) { GlobalFree(hGlob); return false; }
        const bool success = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, hGlob);
        CloseClipboard();
        if (!success) GlobalFree(hGlob);
        return success;
    }

    static bool pick_path(HWND parent, std::wstring& out_path, bool folder, bool image = false) {
        HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        bool uninit = SUCCEEDED(hr);

        IFileDialog* pfd = NULL;
        bool ok = false;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd)))) {
            DWORD dwOptions;
            if (SUCCEEDED(pfd->GetOptions(&dwOptions))) {
                pfd->SetOptions(dwOptions | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
            }
            pfd->SetTitle(folder ? L"Select a folder" : (image ? L"Select a project icon" : L"Select application executable"));
            if (!folder) {
                COMDLG_FILTERSPEC filter[] = {{image ? L"Project icons" : L"Windows applications", image ? L"*.png;*.jpg;*.jpeg;*.svg" : L"*.exe"}};
                pfd->SetFileTypes(1, filter);
            }

            if (SUCCEEDED(pfd->Show(parent))) {
                IShellItem* psi = NULL;
                if (SUCCEEDED(pfd->GetResult(&psi))) {
                    PWSTR pszPath = NULL;
                    if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &pszPath))) {
                        out_path = pszPath;
                        CoTaskMemFree(pszPath);
                        ok = true;
                    }
                    psi->Release();
                }
            }
            pfd->Release();
        }

        if (uninit) CoUninitialize();
        return ok;
    }

    bool pick_folder(HWND parent, std::wstring& out_path) { return pick_path(parent, out_path, true); }
    bool pick_executable(HWND parent, std::wstring& out_path) { return pick_path(parent, out_path, false); }
    bool pick_image(HWND parent, std::wstring& out_path) { return pick_path(parent, out_path, false, true); }
    bool open_http_url(const std::wstring& url, HWND owner) {
        if (url.rfind(L"http://", 0) != 0 && url.rfind(L"https://", 0) != 0) return false;
        if (url.find_first_of(L"\r\n\t\"") != std::wstring::npos) return false;
        return reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
    }

    bool set_run_at_startup(bool enable) {
        HKEY hKey;
        const wchar_t* subKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
        if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
            return false;
        }

        const wchar_t* appName = L"ProjectLauncher";
        LONG result;
        if (enable) {
            std::wstring exePath(32768, L'\0');
            const auto length = GetModuleFileNameW(NULL, exePath.data(), static_cast<DWORD>(exePath.size()));
            if (!length || length >= exePath.size()) { RegCloseKey(hKey); return false; }
            exePath.resize(length);
            std::wstring cmd = L"\"" + exePath + L"\" --minimized";
            result = RegSetValueExW(hKey, appName, 0, REG_SZ, (const BYTE*)cmd.c_str(), (DWORD)((cmd.length() + 1) * sizeof(wchar_t)));
        } else {
            result = RegDeleteValueW(hKey, appName);
            if (result == ERROR_FILE_NOT_FOUND) result = ERROR_SUCCESS;
        }
        RegCloseKey(hKey);
        return result == ERROR_SUCCESS;
    }

    bool is_run_at_startup_enabled() {
        HKEY hKey;
        const wchar_t* subKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
        if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
            return false;
        }
        const wchar_t* appName = L"ProjectLauncher";
        LONG res = RegQueryValueExW(hKey, appName, NULL, NULL, NULL, NULL);
        RegCloseKey(hKey);
        return (res == ERROR_SUCCESS);
    }

    HANDLE acquire_single_instance_mutex(const wchar_t* name) {
        HANDLE hMutex = CreateMutexW(NULL, TRUE, name);
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(hMutex);
            return NULL;
        }
        return hMutex;
    }

    void focus_existing_instance(const wchar_t* window_title) {
        HWND hwnd = FindWindowW(NULL, window_title);
        if (hwnd) {
            DWORD process = 0;
            GetWindowThreadProcessId(hwnd, &process);
            if (process) AllowSetForegroundWindow(process);
            // The owning UI thread must restore through Slint, so its hidden
            // state and software-renderer damage tracking are reset together.
            PostMessageW(hwnd, WM_SHOW_LAUNCHER, 0, 0);
        }
    }

    bool register_global_hotkey(HWND hwnd) {
        // Ctrl + Shift + P
        return RegisterHotKey(hwnd, HOTKEY_ID_TOGGLE, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'P');
    }

    void unregister_global_hotkey(HWND hwnd) {
        UnregisterHotKey(hwnd, HOTKEY_ID_TOGGLE);
    }

    namespace {
        HICON create_app_logo_hicon(int size) {
            if (size <= 0) size = 16;

            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = size;
            bi.bmiHeader.biHeight = -size; // top-down DIB
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;

            void* bits = nullptr;
            HDC hdc = GetDC(NULL);
            HBITMAP hColorBmp = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
            ReleaseDC(NULL, hdc);

            if (!hColorBmp || !bits) {
                if (hColorBmp) DeleteObject(hColorBmp);
                return nullptr;
            }

            uint32_t* pixels = static_cast<uint32_t*>(bits);
            memset(pixels, 0, size * size * sizeof(uint32_t));

            // Background tile: #232226 (ARGB 0xFF232226), White: 0xFFFFFFFF
            const uint32_t c_bg = 0xFF232226;
            const uint32_t c_fg = 0xFFFFFFFF;

            float r = size * (10.0f / 34.0f);
            if (r < 1.0f) r = 1.0f;

            for (int y = 0; y < size; ++y) {
                for (int x = 0; x < size; ++x) {
                    float dx = 0.0f;
                    float dy = 0.0f;
                    if (x < r) dx = r - static_cast<float>(x);
                    else if (x >= size - r) dx = static_cast<float>(x) - (size - 1.0f - r);

                    if (y < r) dy = r - static_cast<float>(y);
                    else if (y >= size - r) dy = static_cast<float>(y) - (size - 1.0f - r);

                    if (dx > 0.0f && dy > 0.0f) {
                        float dist = std::sqrt(dx * dx + dy * dy);
                        if (dist > r) continue;
                    }
                    pixels[y * size + x] = c_bg;
                }
            }

            float iconBox = size * (18.0f / 34.0f);
            float scale = iconBox / 24.0f;
            float start = (size - iconBox) / 2.0f;
            float sqSize = 7.0f * scale;
            float coords[2] = { start + 3.0f * scale, start + 14.0f * scale };

            for (int row = 0; row < 2; ++row) {
                for (int col = 0; col < 2; ++col) {
                    float sx = coords[col];
                    float sy = coords[row];
                    int x0 = static_cast<int>(std::round(sx));
                    int y0 = static_cast<int>(std::round(sy));
                    int x1 = static_cast<int>(std::round(sx + sqSize));
                    int y1 = static_cast<int>(std::round(sy + sqSize));

                    for (int y = y0; y <= y1; ++y) {
                        for (int x = x0; x <= x1; ++x) {
                            if (x < 0 || x >= size || y < 0 || y >= size) continue;
                            bool isBorder = (x == x0 || x == x1 || y == y0 || y == y1);
                            if (sqSize <= 3.5f || isBorder) {
                                pixels[y * size + x] = c_fg;
                            }
                        }
                    }
                }
            }

            HBITMAP hMaskBmp = CreateBitmap(size, size, 1, 1, NULL);

            ICONINFO ii = {};
            ii.fIcon = TRUE;
            ii.xHotspot = 0;
            ii.yHotspot = 0;
            ii.hbmMask = hMaskBmp;
            ii.hbmColor = hColorBmp;

            HICON hIcon = CreateIconIndirect(&ii);

            DeleteObject(hColorBmp);
            DeleteObject(hMaskBmp);

            return hIcon;
        }

        static HICON s_active_tray_icon = nullptr;
    }

    bool add_tray_icon(HWND hwnd, UINT icon_id, const wchar_t* tooltip) {
        NOTIFYICONDATAW nid = {};
        nid.cbSize = sizeof(NOTIFYICONDATAW);
        nid.hWnd = hwnd;
        nid.uID = 1;
        nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        nid.uCallbackMessage = WM_TRAYICON;

        int cx = GetSystemMetrics(SM_CXSMICON);
        int cy = GetSystemMetrics(SM_CYSMICON);
        if (cx <= 0) cx = 16;
        if (cy <= 0) cy = 16;

        HICON hIcon = static_cast<HICON>(LoadImageW(
            GetModuleHandleW(NULL),
            MAKEINTRESOURCEW(icon_id),
            IMAGE_ICON,
            cx,
            cy,
            LR_DEFAULTCOLOR
        ));

        if (!hIcon) {
            hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(icon_id));
        }
        if (!hIcon && hwnd) {
            hIcon = reinterpret_cast<HICON>(SendMessageW(hwnd, WM_GETICON, ICON_SMALL, 0));
        }
        if (!hIcon && hwnd) {
            hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
        }
        if (!hIcon) {
            hIcon = create_app_logo_hicon(cx);
        }

        if (s_active_tray_icon && s_active_tray_icon != hIcon) {
            DestroyIcon(s_active_tray_icon);
        }
        s_active_tray_icon = hIcon;

        nid.hIcon = hIcon;
        wcsncpy_s(nid.szTip, tooltip, 127);
        return Shell_NotifyIconW(NIM_ADD, &nid);
    }

    bool remove_tray_icon(HWND hwnd) {
        NOTIFYICONDATAW nid = {};
        nid.cbSize = sizeof(NOTIFYICONDATAW);
        nid.hWnd = hwnd;
        nid.uID = 1;
        bool result = Shell_NotifyIconW(NIM_DELETE, &nid);
        if (s_active_tray_icon) {
            DestroyIcon(s_active_tray_icon);
            s_active_tray_icon = nullptr;
        }
        return result;
    }

    void show_tray_menu(HWND hwnd, POINT pt) {
        HMENU hMenu = CreatePopupMenu();
        AppendMenuW(hMenu, MF_STRING, 1001, L"Open Project Launcher");
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(hMenu, MF_STRING, 1002, L"Exit");

        SetForegroundWindow(hwnd);
        TrackPopupMenu(hMenu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, NULL);
        DestroyMenu(hMenu);
    }
}
