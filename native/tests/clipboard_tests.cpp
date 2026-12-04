#include "win32_utils.hpp"
#include <cstdlib>
#include <cstring>
#include <iostream>

// Exercise the Win32 boundary without reading or changing the desktop clipboard.
namespace {
bool open_ok = true, empty_ok = true, set_ok = true, lock_ok = true;
int frees = 0, closes = 0;
HGLOBAL transferred = nullptr;
bool restored = false, focused = false;
bool instance_exists = true;
UINT posted_message = 0;
DWORD foreground_process = 0;
HWND fake_find(LPCWSTR, LPCWSTR) { return instance_exists ? reinterpret_cast<HWND>(1) : nullptr; }
BOOL fake_iconic(HWND) { return FALSE; }
BOOL fake_show(HWND, int command) { if (command == SW_SHOW || command == SW_RESTORE) restored = true; return TRUE; }
BOOL fake_foreground(HWND) { focused = true; return TRUE; }
DWORD fake_process(HWND, LPDWORD process) { *process = 42; return 1; }
BOOL fake_allow_foreground(DWORD process) { foreground_process = process; return TRUE; }
BOOL fake_post(HWND, UINT message, WPARAM, LPARAM) { posted_message = message; return TRUE; }
BOOL fake_window(HWND hwnd) { return hwnd != nullptr; }
HGLOBAL fake_alloc(UINT, SIZE_T bytes) { return std::malloc(bytes); }
HGLOBAL fake_free(HGLOBAL value) { ++frees; std::free(value); return nullptr; }
LPVOID fake_lock(HGLOBAL value) { return lock_ok ? value : nullptr; }
BOOL fake_unlock(HGLOBAL) { return TRUE; }
BOOL fake_open(HWND) { return open_ok; }
BOOL fake_empty() { return empty_ok; }
BOOL fake_close() { ++closes; return TRUE; }
HANDLE fake_set(UINT format, HANDLE value) {
    if (!set_ok || format != CF_UNICODETEXT) return nullptr;
    transferred = value;
    return value;
}
}
#define IsWindow fake_window
#define GlobalAlloc fake_alloc
#define GlobalFree fake_free
#define GlobalLock fake_lock
#define GlobalUnlock fake_unlock
#define OpenClipboard fake_open
#define EmptyClipboard fake_empty
#define CloseClipboard fake_close
#define SetClipboardData fake_set
#define FindWindowW fake_find
#define IsIconic fake_iconic
#define ShowWindow fake_show
#define SetForegroundWindow fake_foreground
#define GetWindowThreadProcessId fake_process
#define AllowSetForegroundWindow fake_allow_foreground
#define PostMessageW fake_post
#include "../src/win32_utils.cpp"

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << "\n"; return 1; } } while (0)
int main() {
    const auto owner = reinterpret_cast<HWND>(1);
    CHECK(!Win32Utils::copy_to_clipboard(L"path", nullptr));
    open_ok = false;
    CHECK(!Win32Utils::copy_to_clipboard(L"path", owner) && frees == 1 && closes == 0);
    open_ok = true; empty_ok = false;
    CHECK(!Win32Utils::copy_to_clipboard(L"path", owner) && frees == 2 && closes == 1);
    empty_ok = true; set_ok = false;
    CHECK(!Win32Utils::copy_to_clipboard(L"path", owner) && frees == 3 && closes == 2);
    set_ok = true; lock_ok = false;
    CHECK(!Win32Utils::copy_to_clipboard(L"path", owner) && frees == 4 && closes == 2);
    lock_ok = true;
    const std::wstring path = L"C:\\Project \u0645\u0634\u0631\u0648\u0639\\Alpha";
    CHECK(Win32Utils::copy_to_clipboard(path, owner));
    CHECK(transferred && std::wstring(static_cast<wchar_t*>(transferred)) == path);
    CHECK(frees == 4 && closes == 3);
    std::free(transferred);
    Win32Utils::focus_existing_instance(L"Project Launcher");
    CHECK(posted_message == Win32Utils::WM_SHOW_LAUNCHER && foreground_process == 42);
    CHECK(!restored && !focused);
    instance_exists = false; posted_message = 0; foreground_process = 0;
    Win32Utils::focus_existing_instance(L"Project Launcher");
    CHECK(posted_message == 0 && foreground_process == 0);
    std::cout << "PASS: clipboard ownership/failures and existing-instance restore dispatch\n";
}
