// Exercise the production controller and rendered Slint tree without a desktop
// window, global shortcut, login entry or access to the system clipboard.
#define PROJECT_LAUNCHER_NO_ENTRYPOINT
#include "win32_utils.hpp"
#include <utility>
namespace UiTestWindows {
using namespace Win32Utils;
std::wstring next_folder, next_executable, next_image, copied_text, opened_url;
bool integration_allowed = true, startup = false, hotkey = false, tray = false;
bool set_run_at_startup(bool enabled) { if (!integration_allowed) return false; startup = enabled; return true; }
bool register_global_hotkey(HWND) { if (!integration_allowed) return false; hotkey = true; return true; }
void unregister_global_hotkey(HWND) { hotkey = false; }
bool add_tray_icon(HWND, UINT, const wchar_t*) { if (!integration_allowed) return false; tray = true; return true; }
bool remove_tray_icon(HWND) { tray = false; return true; }
bool copy_to_clipboard(const std::wstring& text, HWND) { copied_text = text; return true; }
bool open_http_url(const std::wstring& text, HWND) { opened_url = text; return true; }
bool pick_image(HWND, std::wstring& result) {
    if (next_image.empty()) return false;
    result = std::exchange(next_image, {}); return true;
}
bool pick_folder(HWND, std::wstring& result) {
    if (next_folder.empty()) return false;
    result = std::exchange(next_folder, {}); return true;
}
bool pick_executable(HWND, std::wstring& result) {
    if (next_executable.empty()) return false;
    result = std::exchange(next_executable, {}); return true;
}
}
// Supply deterministic native picker answers to the real controller callbacks.
#define Win32Utils UiTestWindows
#include "../src/main.cpp"
#undef Win32Utils
#include <slint-platform.h>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <iostream>

class OffscreenWindow : public slint::platform::WindowAdapter {
public:
    slint::platform::SoftwareRenderer pixels{slint::platform::SoftwareRenderer::RepaintBufferType::NewBuffer};
    slint::PhysicalSize dimensions{slint::Size<uint32_t>{1120, 760}};
    bool visible = false;
    int visibility_changes = 0, redraw_requests = 0;
    void set_visible(bool value) override { visible = value; ++visibility_changes; }
    void request_redraw() override { ++redraw_requests; }
    slint::platform::AbstractRenderer& renderer() override { return pixels; }
    slint::PhysicalSize size() override { return dimensions; }
    void set_size(slint::PhysicalSize value) override {
        dimensions = value;
        window().dispatch_resize_event(slint::LogicalSize({static_cast<float>(value.width), static_cast<float>(value.height)}));
    }
};
class OffscreenPlatform : public slint::platform::Platform {
public:
    OffscreenWindow* surface = nullptr;
    std::mutex mutex;
    std::deque<Task> tasks;
    std::unique_ptr<slint::platform::WindowAdapter> create_window_adapter() override {
        auto result = std::make_unique<OffscreenWindow>();
        surface = result.get();
        return result;
    }
    void run_in_event_loop(Task task) override { std::lock_guard lock(mutex); tasks.push_back(std::move(task)); }
    void pump() {
        std::deque<Task> ready;
        { std::lock_guard lock(mutex); ready.swap(tasks); }
        for (auto& task : ready) std::move(task).run();
        slint::platform::update_timers_and_animations();
    }
};

bool snapshot(OffscreenWindow& surface, const std::filesystem::path& output) {
    const auto size = surface.size();
    std::vector<slint::Rgb8Pixel> pixels(size.width * size.height);
    surface.pixels.render(pixels, size.width);
    const auto background = pixels.front();
    const auto differences = std::count_if(pixels.begin(), pixels.end(), [&](auto p) {
        return p.r != background.r || p.g != background.g || p.b != background.b;
    });
    if (differences < 1000) return false;
    BITMAPFILEHEADER file = {};
    BITMAPINFOHEADER info = {};
    const uint32_t stride = (size.width * 3 + 3) & ~3u;
    file.bfType = 0x4d42; file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + stride * size.height;
    info.biSize = sizeof(info); info.biWidth = static_cast<LONG>(size.width);
    info.biHeight = -static_cast<LONG>(size.height); info.biPlanes = 1; info.biBitCount = 24;
    std::ofstream stream(output, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(&file), sizeof(file));
    stream.write(reinterpret_cast<const char*>(&info), sizeof(info));
    std::vector<char> row(stride, 0);
    for (uint32_t y = 0; y < size.height; ++y) {
        for (uint32_t x = 0; x < size.width; ++x) {
            const auto pixel = pixels[y * size.width + x];
            row[x * 3] = pixel.b; row[x * 3 + 1] = pixel.g; row[x * 3 + 2] = pixel.r;
        }
        stream.write(row.data(), row.size());
    }
    return static_cast<bool>(stream);
}

slint::Rgb8Pixel corner_pixel(OffscreenWindow& surface, uint32_t x = 0, uint32_t y = 0) {
    const auto size = surface.size();
    std::vector<slint::Rgb8Pixel> pixels(size.width * size.height);
    surface.pixels.render(pixels, size.width);
    return pixels[y * size.width + x];
}

size_t dark_title_pixels(OffscreenWindow& surface) {
    const auto size = surface.size();
    std::vector<slint::Rgb8Pixel> pixels(size.width * size.height);
    surface.pixels.render(pixels, size.width);
    size_t dark = 0;
    for (uint32_t y = 80; y < 110; ++y) for (uint32_t x = 450; x < 600; ++x) {
        const auto p = pixels[y * size.width + x];
        if (p.r < 100 && p.g < 100 && p.b < 100) ++dark;
    }
    return dark;
}

uint64_t frame_hash(OffscreenWindow& surface) {
    const auto size = surface.size();
    std::vector<slint::Rgb8Pixel> pixels(size.width * size.height);
    surface.pixels.render(pixels, size.width);
    uint64_t hash = 14695981039346656037ull;
    for (const auto pixel : pixels) {
        for (const auto channel : {pixel.r, pixel.g, pixel.b}) { hash ^= channel; hash *= 1099511628211ull; }
    }
    return hash;
}

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)
int main() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        ("ui-" + std::to_string(GetCurrentProcessId()));
    CHECK(!std::filesystem::exists(root));
    for (const auto name : {"aperture-web", "northwind-dashboard", "relay-services"}) {
        std::filesystem::create_directories(root / "projects" / name);
        std::ofstream marker(root / "projects" / name / "package.json");
        marker << R"({"dependencies":{"react":"19"}})";
    }
    auto config = LauncherConfig::load(root / "settings.json");
    config.projects_root = (root / "projects").wstring();
    config.minimize_to_tray = false; config.global_shortcut = false;
    const auto project = root / "projects" / "aperture-web";
    const auto path = Win32Utils::to_utf8(project.wstring());
    CHECK(config.set_nickname(project.wstring(), L"Aperture"));
    CHECK(config.set_working_now(project.wstring(), true));
    auto platform = std::make_unique<OffscreenPlatform>();
    auto* backend = platform.get();
    slint::platform::set_platform(std::move(platform));
    const auto images = std::filesystem::current_path() / "screenshots";
    std::filesystem::create_directories(images);
    {
        auto app = AppWindow::create();
        wchar_t test_executable[32768]{}; GetModuleFileNameW(nullptr, test_executable, 32768);
        const auto process_helper = (std::filesystem::path(test_executable).parent_path() / "process_fixture.exe").wstring();
        AppController controller(app, config, process_helper);
        controller.initialize(false);
        app->set_motion_enabled(true);
        backend->surface->set_size(slint::PhysicalSize({1120, 760}));
        auto settle = [&](int milliseconds = 260) {
            backend->pump();
            // Conditional Slint trees initialize on their first render.
            corner_pixel(*backend->surface);
            for (int elapsed = 0; elapsed < milliseconds; elapsed += 10) {
                backend->pump(); std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            backend->pump();
        };
        auto await_scan = [&] {
            for (int i = 0; i < 200 && app->get_is_refreshing(); ++i) {
                backend->pump(); std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            backend->pump();
            return !app->get_is_refreshing();
        };
        CHECK(await_scan());
        settle();
        CHECK(app->get_all_count() == 3 && app->get_pinned_count() == 1);
        for (size_t i = 0; i < app->get_other_projects()->row_count(); ++i) {
            const auto row = app->get_other_projects()->row_data(i);
            CHECK(!row->running && !row->has_icon && text(row->default_action_name).empty());
        }
        CHECK(snapshot(*backend->surface, images / "native-grid.bmp"));
        // Tray hiding must go through Slint: its Windows backend invalidates
        // the entire software-rendered surface when it becomes visible again.
        CHECK(backend->surface->visible);
        const auto changes_before_hide = backend->surface->visibility_changes;
        controller.hide_to_tray();
        CHECK(!backend->surface->visible);
        controller.show_and_focus();
        CHECK(backend->surface->visible);
        CHECK(backend->surface->visibility_changes == changes_before_hide + 2);
        const auto restored_frame = frame_hash(*backend->surface);
        for (int cycle = 0; cycle < 8; ++cycle) {
            const bool maximized = cycle % 2 != 0;
            app->window().set_maximized(maximized);
            app->window().set_minimized(true);
            controller.hide_to_tray();
            CHECK(!backend->surface->visible);
            const auto redraws = backend->surface->redraw_requests;
            controller.show_and_focus();
            CHECK(backend->surface->visible && !app->window().is_minimized());
            CHECK(app->window().is_maximized() == maximized);
            CHECK(backend->surface->redraw_requests > redraws);
            CHECK(backend->surface->dimensions.width == 1120 && backend->surface->dimensions.height == 760);
            CHECK(frame_hash(*backend->surface) == restored_frame);
        }
        app->window().set_maximized(false);
        CHECK(snapshot(*backend->surface, images / "native-restored.bmp"));
        const auto resting_edge = corner_pixel(*backend->surface, 400, 269).r;
        app->window().dispatch_pointer_move_event(slint::LogicalPosition({350, 360}));
        settle(220);
        CHECK(corner_pixel(*backend->surface, 400, 269).r != resting_edge);
        CHECK(snapshot(*backend->surface, images / "native-card-hover.bmp"));
        app->window().dispatch_pointer_exit_event();
        settle(220);
        int opened = 0, copied = 0, terminals_opened = 0;
        app->on_open_project([&](slint::SharedString) { ++opened; });
        app->on_copy_path([&](slint::SharedString) { ++copied; });
        app->on_open_terminal([&](slint::SharedString) { ++terminals_opened; });
        auto click = [&](float x, float y) {
            const auto position = slint::LogicalPosition({x, y});
            app->window().dispatch_pointer_press_event(position, slint::PointerEventButton::Left);
            app->window().dispatch_pointer_release_event(position, slint::PointerEventButton::Left);
            backend->pump();
        };
        click(333, 447);
        CHECK(copied == 1 && opened == 0);
        click(350, 360);
        CHECK(opened == 1);
        click(367, 447);
        CHECK(terminals_opened == 1 && opened == 1);
        const auto undimmed = corner_pixel(*backend->surface).r;
        click(515, 447);
        CHECK(app->get_nickname_modal_open() && opened == 1);
        corner_pixel(*backend->surface);
        settle(50);
        const auto entering = corner_pixel(*backend->surface).r;
        CHECK(snapshot(*backend->surface, images / "native-nickname-enter.bmp"));
        settle();
        const auto dimmed = corner_pixel(*backend->surface).r;
        CHECK(undimmed > entering && entering > dimmed);
        CHECK(snapshot(*backend->surface, images / "native-nickname.bmp"));
        controller.hide_to_tray();
        controller.show_and_focus();
        CHECK(app->get_nickname_modal_open() && text(app->get_nickname_input_val()) == "Aperture");
        // Text and empty panel areas must never dismiss the editor.
        click(350, 325);
        CHECK(app->get_nickname_modal_open());
        app->set_nickname_input_val("Aperture workspace");
        click(750, 503);
        CHECK(!app->get_nickname_modal_open() && opened == 1);
        CHECK(LauncherConfig::load(root / "settings.json").get_nickname(project.wstring()) == L"Aperture workspace");
        CHECK(std::filesystem::is_directory(project));
        app->invoke_open_nickname_editor(path.c_str(), "aperture-web", "Aperture workspace");
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(!app->get_nickname_modal_open());
        settle();
        app->invoke_search_changed("APERTURE");
        CHECK(app->get_pinned_projects()->row_count() == 1 && app->get_other_projects()->row_count() == 0);
        app->invoke_search_changed("");
        // The split Actions arrow keeps the existing More/nickname interaction.
        click(487, 447);
        CHECK(app->get_workspace_open() && opened == 1);
        settle();
        CHECK(app->get_workspace_actions()->row_count() == 0);
        CHECK(snapshot(*backend->surface, images / "native-actions-empty.bmp"));
        auto await_state = [&](auto predicate) {
            for (int i = 0; i < 500; ++i) {
                backend->pump();
                if (predicate()) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return false;
        };
        app->invoke_new_action();
        CHECK(app->get_action_editor_open());
        const auto output_event_name = L"Local\\ProjectLauncher-output-test-" + std::to_wstring(GetCurrentProcessId());
        const auto output_event = CreateEventW(nullptr, FALSE, FALSE, output_event_name.c_str());
        CHECK(output_event);
        app->set_draft_name("Development server");
        app->set_draft_command(Win32Utils::to_utf8(IDELauncher::quote_argument(process_helper) + L" --stream " +
            IDELauncher::quote_argument(output_event_name)).c_str());
        app->invoke_save_action();
        CHECK(!app->get_action_editor_open() && app->get_workspace_actions()->row_count() == 1);
        const auto action_id = text(app->get_selected_action_id());
        CHECK(!action_id.empty());
        CHECK(LauncherConfig::load(root / "settings.json").project_actions.begin()->second.front().id == action_id);
        app->invoke_new_action(); app->set_draft_name("Invalid URL"); app->set_draft_command("echo test");
        app->set_draft_url("javascript:alert(1)"); app->invoke_save_action();
        CHECK(app->get_action_editor_open() && config.project_actions.begin()->second.size() == 1);
        app->set_action_editor_open(false);
        // Saving an action must roll back on a failed preferences write.
        app->invoke_edit_action(action_id.c_str()); app->set_draft_name("Should not persist");
        config.settings_file = root / "settings.json" / "cannot-write.json";
        app->invoke_save_action();
        CHECK(app->get_action_editor_open() && config.project_actions.begin()->second.front().name == "Development server");
        config.settings_file = root / "settings.json"; app->set_action_editor_open(false);
        app->set_workspace_path(""); app->set_selected_action_id("");
        app->set_workspace_open(false); settle();
        click(465, 447); // One-click Run on the original Grid card without opening workspace.
        CHECK(opened == 1);
        CHECK(await_state([&] { return app->get_pinned_projects()->row_data(0)->running && app->get_active_server_running(); }));
        CHECK(await_state([&] { return text(app->get_active_server_url()) == "http://localhost:54321"; }));
        settle(100);
        for (size_t i = 0; i < app->get_other_projects()->row_count(); ++i) {
            const auto row = app->get_other_projects()->row_data(i);
            CHECK(!row->running && !row->has_icon);
        }
        CHECK(snapshot(*backend->surface, images / "native-grid-running.bmp"));
        UiTestWindows::opened_url.clear(); UiTestWindows::copied_text.clear();
        click(500, 422); // Open Browser directly from the home RunningServerCard banner.
        CHECK(UiTestWindows::opened_url == L"http://localhost:54321");
        app->invoke_copy_external_url(app->get_active_server_url());
        CHECK(UiTestWindows::copied_text == L"http://localhost:54321");
        click(860, 422); // Stop Server directly from the home RunningServerCard banner.
        CHECK(await_state([&] { return !app->get_active_server_running() && !app->get_pinned_projects()->row_data(0)->running; }));
        UiTestWindows::opened_url.clear(); UiTestWindows::copied_text.clear();
        settle(50);
        click(465, 447); // Run again to test workspace output streaming and workspace stop.
        CHECK(await_state([&] { return app->get_pinned_projects()->row_data(0)->running; }));
        app->invoke_open_workspace(path.c_str());
        CHECK(await_state([&] { return text(app->get_selected_action_url()) == "http://localhost:54321"; }));
        settle(100);
        const auto stable_rows = app->get_workspace_actions();
        const auto stable_cards = app->get_pinned_projects();
        const auto stable_urls = app->get_action_urls();
        SetEvent(output_event);
        CHECK(await_state([&] { return text(app->get_selected_action_output()).find("Controlled output 1") != std::string::npos; }));
        CHECK(app->get_workspace_actions() == stable_rows && app->get_pinned_projects() == stable_cards && app->get_action_urls() == stable_urls);
        app->invoke_edit_action(action_id.c_str());
        CHECK(!app->get_action_editor_open());
        app->invoke_delete_action(action_id.c_str());
        CHECK(config.project_actions.begin()->second.size() == 1);
        app->invoke_copy_action_url(); app->invoke_open_action_url();
        CHECK(UiTestWindows::copied_text == L"http://localhost:54321" && UiTestWindows::opened_url == UiTestWindows::copied_text);
        CHECK(text(app->get_selected_action_output()).size() <= LocalUrlDetector::output_limit);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-actions-running.bmp"));
        controller.hide_to_tray(); backend->pump();
        CHECK(app->get_pinned_projects()->row_data(0)->running);
        controller.show_and_focus();
        app->invoke_stop_action(action_id.c_str());
        CHECK(await_state([&] { return !app->get_workspace_actions()->row_data(0)->active; }));
        CHECK(text(app->get_selected_action_status()).rfind("Stopped", 0) == 0);
        CloseHandle(output_event);
        const auto icon_source = root / "custom icon.svg";
        { std::ofstream svg(icon_source); svg << R"(<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64"><rect width="64" height="64" rx="10" fill="#b35a83"/></svg>)"; }
        UiTestWindows::next_image = icon_source.wstring(); app->invoke_change_project_icon();
        CHECK(await_state([&] { return app->get_workspace_has_icon(); }));
        CHECK(config.get_nickname(project.wstring()) == L"Aperture workspace");
        CHECK(app->get_pinned_projects()->row_data(0)->has_icon && app->get_pinned_projects()->row_data(0)->folder == "aperture-web");
        app->set_workspace_open(false); settle();
        CHECK(snapshot(*backend->surface, images / "native-grid-custom-icon.bmp"));
        app->invoke_open_workspace(path.c_str()); app->invoke_reset_project_icon();
        CHECK(!app->get_workspace_has_icon() && config.project_icons.empty() && std::filesystem::is_regular_file(icon_source));
        // A missing managed icon can still be reset from the panel.
        config.project_icons[Win32Utils::normalize_path(project.wstring())] = L"icons/missing.png";
        app->invoke_open_workspace(path.c_str());
        CHECK(await_state([&] { return !text(app->get_workspace_icon_note()).empty(); }));
        CHECK(app->get_workspace_icon_assigned() && !app->get_workspace_has_icon());
        app->invoke_reset_project_icon();
        app->invoke_edit_action(action_id.c_str());
        app->set_draft_command("npm run dev"); app->invoke_save_action();
        app->invoke_edit_action(action_id.c_str()); settle();
        CHECK(snapshot(*backend->surface, images / "native-actions-editor.bmp"));
        for (const auto size : {slint::PhysicalSize({820, 580}), slint::PhysicalSize({1440, 900})}) {
            backend->surface->set_size(size); settle();
            CHECK(snapshot(*backend->surface, images / ("native-actions-" + std::to_string(size.width) + ".bmp")));
        }
        backend->surface->set_size(slint::PhysicalSize({1120, 760}));
        app->set_action_editor_open(false);
        app->invoke_delete_action(action_id.c_str());
        CHECK(config.project_actions.begin()->second.empty() && app->get_workspace_actions()->row_count() == 0);
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(!app->get_workspace_open());
        app->set_terminal_executable(Win32Utils::to_utf8(process_helper).c_str());
        app->set_terminal_arguments("--directory {path} {command}"); app->invoke_save_terminal();
        CHECK(LauncherConfig::load(root / "settings.json").terminal_executable == process_helper);
        app->invoke_reset_terminal(); CHECK(config.terminal_executable.empty());
        settle();
        click(1044, 192);
        CHECK(app->get_view_mode() == "list");
        CHECK(LauncherConfig::load(root / "settings.json").view_mode == "list");
        CHECK(snapshot(*backend->surface, images / "native-list.bmp"));
        click(853, 308); CHECK(terminals_opened == 2 && opened == 1);
        click(990, 308); CHECK(app->get_workspace_open());
        app->window().dispatch_key_press_event(slint::SharedString("\x1b")); settle(10);
        click(968, 308); CHECK(app->get_workspace_open() && app->get_action_editor_open());
        app->window().dispatch_key_press_event(slint::SharedString("\x1b")); settle(10);
        click(1017, 308); CHECK(app->get_nickname_modal_open() && opened == 1);
        app->window().dispatch_key_press_event(slint::SharedString("\x1b")); settle(10);
        app->invoke_save_nickname(path.c_str(), Win32Utils::to_utf8(L"\u0645\u0634\u0631\u0648\u0639").c_str());
        CHECK(LauncherConfig::load(root / "settings.json").get_nickname(project.wstring()) == L"\u0645\u0634\u0631\u0648\u0639");
        app->invoke_toggle_pin(path.c_str());
        CHECK(app->get_pinned_count() == 0);
        // Configure a real executable as a custom editor, then persist/remove it.
        app->set_custom_name("Test editor");
        wchar_t self[32768] = {}; GetModuleFileNameW(nullptr, self, 32768);
        UiTestWindows::next_executable = self;
        app->invoke_browse_editor();
        CHECK(text(app->get_custom_executable()) == Win32Utils::to_utf8(self));
        app->set_custom_arguments("--new-window {path}");
        app->invoke_save_editor();
        CHECK(config.default_ide == "Test editor" && config.custom_editors.size() == 1);
        CHECK(LauncherConfig::load(root / "settings.json").custom_editors.size() == 1);
        app->set_settings_open(true);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-settings-custom.bmp"));
        controller.hide_to_tray();
        controller.show_and_focus();
        CHECK(app->get_settings_open() && config.default_ide == "Test editor");
        CHECK(dark_title_pixels(*backend->surface) < 10);
        // A screen leaves the sidebar undimmed and navigable.
        CHECK(corner_pixel(*backend->surface).r == undimmed);
        click(80, 128);
        CHECK(!app->get_settings_open());
        app->set_settings_open(true);
        settle();
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(!app->get_settings_open());
        app->invoke_remove_editor();
        CHECK(config.default_ide == "System default" && config.custom_editors.empty());
        app->set_settings_open(true);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-settings.bmp"));
        CHECK(dark_title_pixels(*backend->surface) < 10);
        // Back to projects is a page action, not a dialog dismiss button.
        click(995, 78);
        CHECK(!app->get_settings_open());
        UiTestWindows::integration_allowed = false;
        app->invoke_startup_toggled(true); app->invoke_global_shortcut_toggled(true); app->invoke_tray_toggled(true);
        CHECK(!config.startup && !config.global_shortcut && !config.minimize_to_tray);
        CHECK(!app->get_startup_enabled() && !app->get_global_shortcut_enabled() && !app->get_tray_enabled());
        UiTestWindows::integration_allowed = true;
        app->invoke_startup_toggled(true); app->invoke_global_shortcut_toggled(true); app->invoke_tray_toggled(true);
        CHECK(config.startup && config.global_shortcut && config.minimize_to_tray);
        CHECK(UiTestWindows::startup && UiTestWindows::hotkey && UiTestWindows::tray);
        app->invoke_startup_toggled(false); app->invoke_global_shortcut_toggled(false); app->invoke_tray_toggled(false);
        CHECK(!UiTestWindows::startup && !UiTestWindows::hotkey && !UiTestWindows::tray);
        // A selected individual folder is added, not treated as a new scan root.
        std::filesystem::create_directories(root / "added-folder" / "not-another-project");
        UiTestWindows::next_folder = (root / "added-folder").wstring();
        app->invoke_add_project_clicked();
        CHECK(await_scan() && app->get_all_count() == 4);
        CHECK(config.projects_root == (root / "projects").wstring());
        CHECK(LauncherConfig::load(root / "settings.json").added_projects.size() == 1);
        UiTestWindows::next_folder = (root / "added-folder").wstring();
        app->invoke_add_project_clicked();
        CHECK(await_scan() && app->get_all_count() == 4 && config.added_projects.size() == 1);
        // A failed preferences write rolls the displayed layout back.
        config.settings_file = root / "settings.json" / "cannot-write.json";
        app->set_view_mode("grid"); app->invoke_view_mode_changed("grid");
        CHECK(app->get_view_mode() == "list" && config.view_mode == "list");
        config.settings_file = root / "settings.json";
        // Root switching while a scan is pending must publish only the latest root.
        std::filesystem::create_directories(root / "replacement" / "Only latest");
        app->invoke_refresh_clicked();
        UiTestWindows::next_folder = (root / "replacement").wstring();
        app->invoke_change_projects_directory();
        CHECK(await_scan() && app->get_all_count() == 2);
        app->invoke_search_changed("Only latest");
        CHECK(app->get_other_projects()->row_count() == 1 && app->get_other_projects()->row_data(0)->folder == "Only latest");
        app->invoke_search_changed("");
        for (const auto size : {slint::PhysicalSize({820, 580}), slint::PhysicalSize({960, 640}), slint::PhysicalSize({1440, 900})}) {
            backend->surface->set_size(size);
            CHECK(snapshot(*backend->surface, images / ("native-resize-" + std::to_string(size.width) + ".bmp")));
            app->set_settings_open(true);
            settle();
            CHECK(snapshot(*backend->surface, images / ("native-settings-" + std::to_string(size.width) + ".bmp")));
            app->set_settings_open(false);
        }
        backend->surface->set_size(slint::PhysicalSize({1120, 760}));
        settle();
        // Refresh visibly rotates while active and stops using animation frames.
        app->set_is_refreshing(true);
        const auto refresh_first = frame_hash(*backend->surface);
        settle(70);
        CHECK(frame_hash(*backend->surface) != refresh_first);
        app->set_is_refreshing(false);
        app->set_motion_enabled(false);
        app->invoke_open_nickname_editor(path.c_str(), "aperture-web", "Aperture");
        CHECK(corner_pixel(*backend->surface).r == dimmed);
        app->set_nickname_modal_open(false);
        CHECK(corner_pixel(*backend->surface).r == undimmed);
        app->window().dispatch_pointer_exit_event();
        settle();
        CHECK(!app->window().has_active_animations());
        app->set_motion_enabled(true);
        settle();
        CHECK(!app->window().has_active_animations());
    }
    backend->pump();
    std::filesystem::remove_all(root);
    std::cout << "PASS: offscreen controller discovery, search, views, Unicode nicknames, pins, editor CRUD, Escape, root switching and resizing\n";
}
