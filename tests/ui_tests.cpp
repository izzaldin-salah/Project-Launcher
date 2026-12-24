// Exercise the production controller and rendered Slint tree without a desktop
// window, global shortcut, login entry or access to the system clipboard.
#define PROJECT_LAUNCHER_NO_ENTRYPOINT
#include "win32_utils.hpp"
#include <utility>
namespace UiTestWindows {
using namespace Win32Utils;
std::wstring next_folder, next_executable, next_image, copied_text, opened_url, opened_explorer;
std::string last_hotkey_spec;
bool integration_allowed = true, startup = false, hotkey = false, tray = false;
bool set_run_at_startup(bool enabled) { if (!integration_allowed) return false; startup = enabled; return true; }
bool register_global_hotkey(HWND, const std::string& spec = "Ctrl+Alt+L") {
    if (!integration_allowed) return false;
    hotkey = true;
    last_hotkey_spec = spec;
    return true;
}
void unregister_global_hotkey(HWND) { hotkey = false; }
bool add_tray_icon(HWND, UINT, const wchar_t*) { if (!integration_allowed) return false; tray = true; return true; }
bool remove_tray_icon(HWND) { tray = false; return true; }
bool copy_to_clipboard(const std::wstring& text, HWND) { copied_text = text; return true; }
bool open_http_url(const std::wstring& text, HWND) { opened_url = text; return true; }
bool open_in_explorer(const std::wstring& folder, HWND) { opened_explorer = folder; return true; }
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
#include <cmath>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <iostream>

class OffscreenWindow : public slint::platform::WindowAdapter {
public:
    using BufferType = slint::platform::SoftwareRenderer::RepaintBufferType;
    explicit OffscreenWindow(BufferType type) : pixels(type) {}
    slint::platform::SoftwareRenderer pixels;
    slint::PhysicalSize dimensions{slint::Size<uint32_t>{1280, 820}};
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
    OffscreenWindow::BufferType buffer_type = OffscreenWindow::BufferType::NewBuffer;
    std::mutex mutex;
    std::deque<Task> tasks;
    std::unique_ptr<slint::platform::WindowAdapter> create_window_adapter() override {
        auto result = std::make_unique<OffscreenWindow>(buffer_type);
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
    for (uint32_t y = 8; y < 32; ++y) for (uint32_t x = 450; x < 650; ++x) {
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
        if (std::string(name) == "aperture-web") {
            marker << R"({"description":"Local developer workspace organizer with instant stack detection and live Git status.","dependencies":{"react":"19","typescript":"5","@supabase/supabase-js":"2"},"devDependencies":{"tailwindcss":"4","vite":"6"}})";
            std::ofstream docker(root / "projects" / name / "Dockerfile");
            docker << "FROM node:22-alpine\n";
            std::ofstream envf(root / "projects" / name / ".env.local");
            envf << "VITE_SUPABASE_URL=https://abcdefghijklmnop.supabase.co\n";
            std::ofstream fbrc(root / "projects" / name / ".firebaserc");
            fbrc << R"({"projects":{"default":"aperture-prod"}})";
        } else {
            marker << R"({"dependencies":{"react":"19"}})";
        }
    }
    auto config = LauncherConfig::load(root / "settings.json");
    CHECK(!config.onboarding_completed);
    config.onboarding_completed = true;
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
        backend->surface->set_size(slint::PhysicalSize({1280, 820}));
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
        CHECK(app->get_unread_notification_count() == 0 && app->get_inbox_items()->row_count() == 0);
        CHECK(app->get_working_projects()->row_count() == 1 && app->get_visible_projects()->row_count() == 3);
        for (size_t i = 0; i < app->get_visible_projects()->row_count(); ++i) {
            const auto row = app->get_visible_projects()->row_data(i);
            CHECK(!row->running && !row->has_icon && text(row->default_action_name).empty());
        }
        CHECK(snapshot(*backend->surface, images / "native-grid.bmp"));
        // React is present in the stack filters and on project cards in both views.
        auto react_icon_colors = [&] {
            const auto size = backend->surface->size();
            std::vector<slint::Rgb8Pixel> pixels(size.width * size.height);
            backend->surface->pixels.render(pixels, size.width);
            bool sidebar = false, cards = false;
            for (size_t i = 0; i < pixels.size(); ++i) {
                const auto p = pixels[i];
                if (p.r == 0x38 && p.g == 0xBD && p.b == 0xF8) {
                    if (i % size.width < 268) sidebar = true;
                    else cards = true;
                }
            }
            return std::pair(sidebar, cards);
        };
        auto check_icon_choices = [&] {
            CHECK(react_icon_colors() == std::make_pair(false, true));
            app->invoke_colored_sidebar_icons_toggled(true);
            CHECK(react_icon_colors() == std::make_pair(true, true));
            app->invoke_colored_project_icons_toggled(false);
            CHECK(react_icon_colors() == std::make_pair(true, false));
            app->invoke_colored_sidebar_icons_toggled(false);
            CHECK(react_icon_colors() == std::make_pair(false, false));
            const auto saved = LauncherConfig::load(root / "settings.json");
            CHECK(!saved.colored_sidebar_icons && !saved.colored_project_icons);
            app->invoke_colored_project_icons_toggled(true);
            CHECK(react_icon_colors() == std::make_pair(false, true));
            return 0;
        };
        CHECK(check_icon_choices() == 0);
        // Verify seamless full-height 2-column split (268px #151918 sidebar + #F8F8F7 right pane, zero top-left cutout)
        {
            const auto sb_top = corner_pixel(*backend->surface, 134, 2);
            const auto pane_top_left = corner_pixel(*backend->surface, 270, 2);
            CHECK(sb_top.r == 0x15 && sb_top.g == 0x19 && sb_top.b == 0x18);
            CHECK(pane_top_left.r == 0xF8 && pane_top_left.g == 0xF8 && pane_top_left.b == 0xF7);
        }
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
            CHECK(backend->surface->dimensions.width == 1280 && backend->surface->dimensions.height == 820);
            CHECK(frame_hash(*backend->surface) == restored_frame);
        }
        app->window().set_maximized(false);
        CHECK(snapshot(*backend->surface, images / "native-restored.bmp"));

        // Locate card top/bottom #EAEBEB borders dynamically using #FAFAFA <-> #FFFFFF surface transitions.
        auto find_card_top_y = [&](uint32_t x, uint32_t y_from, uint32_t y_to) {
            const auto sz = backend->surface->size();
            std::vector<slint::Rgb8Pixel> px(sz.width * sz.height);
            backend->surface->pixels.render(px, sz.width);
            for (uint32_t y = std::max(y_from, 4u); y < std::min(y_to, sz.height - 4); ++y) {
                const auto p = px[y * sz.width + x];
                const auto above = px[(y - 4) * sz.width + x];
                const auto below = px[(y + 4) * sz.width + x];
                if (p.r < 245 && p.g < 245 && p.b < 245 &&
                    above.r >= 248 && above.r <= 252 && below.r >= 254) {
                    return y;
                }
            }
            return y_from;
        };
        auto find_card_bot_y = [&](uint32_t x, uint32_t y_from, uint32_t y_to) {
            const auto sz = backend->surface->size();
            std::vector<slint::Rgb8Pixel> px(sz.width * sz.height);
            backend->surface->pixels.render(px, sz.width);
            for (uint32_t y = std::max(y_from, 4u); y < std::min(y_to, sz.height - 8); ++y) {
                const auto p = px[y * sz.width + x];
                const auto above = px[(y - 4) * sz.width + x];
                const auto below4 = px[(y + 4) * sz.width + x];
                const auto below8 = px[(y + 8) * sz.width + x];
                if (p.r >= 210 && p.r < 245 && p.g >= 210 && p.g < 245 && p.b >= 210 && p.b < 245 &&
                    above.r >= 254 && below4.r >= 248 && below4.r <= 252 &&
                    below8.r >= 248 && below8.r <= 252) {
                    return y;
                }
            }
            return y_from;
        };
        const auto wn_top_y = find_card_top_y(580, 90, 210);
        const auto wn_bot_y = find_card_bot_y(580, wn_top_y + 60, 260);
        const auto card_top_y = find_card_top_y(580, wn_bot_y + 72, 440);
        const auto card_bot_y = find_card_bot_y(580, card_top_y + 180, card_top_y + 260);
        const float hover_y = static_cast<float>(card_top_y + 74);
        const auto resting_edge = corner_pixel(*backend->surface, 580, card_top_y).r;
        app->window().dispatch_pointer_move_event(slint::LogicalPosition({450.f, hover_y}));
        settle(220);
        CHECK(corner_pixel(*backend->surface, 580, card_top_y).r != resting_edge);
        CHECK(snapshot(*backend->surface, images / "native-card-hover.bmp"));
        app->window().dispatch_pointer_exit_event();
        settle(220);

        // Verify real AppController::open_in_explorer invokes Win32Utils::open_in_explorer and records Recent activity
        UiTestWindows::opened_explorer.clear();
        app->invoke_open_in_explorer(path.c_str());
        CHECK(Win32Utils::same_path(UiTestWindows::opened_explorer, project.wstring()));
        CHECK(!config.recent_projects.empty() && Win32Utils::same_path(config.recent_projects.front(), project.wstring()));

        // Verify Git remote opener normalizes and opens URL via Win32Utils::open_http_url
        UiTestWindows::opened_url.clear();
        app->invoke_open_git_remote("git@github.com:izzaldin-salah/Project-Launcher.git");
        CHECK(UiTestWindows::opened_url == L"https://github.com/izzaldin-salah/Project-Launcher");

        // Verify Sort modes ("recent", "dirty", "name") persist to settings.json and reorder visible projects
        const auto relay_path = Win32Utils::normalize_path((root / "projects" / "relay-services").wstring());
        CHECK(config.add_recent(relay_path));
        app->invoke_sort_mode_changed("recent");
        CHECK(app->get_sort_mode() == "recent" && LauncherConfig::load(root / "settings.json").sort_mode == "recent");
        CHECK(app->get_visible_projects()->row_count() >= 2
            && text(app->get_visible_projects()->row_data(0)->folder) == "relay-services");
        app->invoke_sort_mode_changed("dirty");
        CHECK(app->get_sort_mode() == "dirty" && LauncherConfig::load(root / "settings.json").sort_mode == "dirty");
        app->invoke_sort_mode_changed("name");
        CHECK(app->get_sort_mode() == "name" && LauncherConfig::load(root / "settings.json").sort_mode == "name");
        CHECK(text(app->get_visible_projects()->row_data(0)->folder) == "aperture-web");

        int opened = 0, explorer_opened = 0, copied = 0, terminals_opened = 0;
        app->on_open_project([&](slint::SharedString) { ++opened; });
        app->on_open_in_explorer([&](slint::SharedString) { ++explorer_opened; });
        app->on_copy_path([&](slint::SharedString) { ++copied; });
        app->on_open_terminal([&](slint::SharedString) { ++terminals_opened; });
        auto click = [&](float x, float y) {
            const auto position = slint::LogicalPosition({x, y});
            app->window().dispatch_pointer_press_event(position, slint::PointerEventButton::Left);
            app->window().dispatch_pointer_release_event(position, slint::PointerEventButton::Left);
            backend->pump();
        };

        // Card 0 footer buttons: Open Editor / Terminal / Copy / Actions + clickable path (404px card: x=312..716)
        const float footer_y = static_cast<float>(card_bot_y - 31);
        click(602.f, footer_y); // Copy path button on Card 0
        CHECK(copied == 1 && opened == 0 && explorer_opened == 0);
        click(380.f, static_cast<float>(card_top_y + 54)); // Clickable monospace path copies path
        CHECK(copied == 2 && opened == 0 && explorer_opened == 0);
        click(410.f, hover_y); // Click card body -> Open project folder in File Explorer
        CHECK(explorer_opened == 1 && opened == 0);
        click(390.f, footer_y); // Click "Open in <IDE>" button -> Open project in IDE
        CHECK(opened == 1 && explorer_opened == 1);
        click(564.f, footer_y); // Open terminal button on Card 0
        CHECK(terminals_opened == 1 && opened == 1 && explorer_opened == 1);

        // Frameless top-bar Maximize/Restore button toggle + unfocused icon dim check
        CHECK(!app->get_window_maximized());
        click(1212.f, 18.f);
        CHECK(app->get_window_maximized() && app->window().is_maximized());
        click(1212.f, 18.f);
        CHECK(!app->get_window_maximized() && !app->window().is_maximized());
        const auto focused_frame = frame_hash(*backend->surface);
        app->set_window_focused(false);
        settle(40);
        CHECK(frame_hash(*backend->surface) != focused_frame);
        app->set_window_focused(true);
        settle(40);

        // Customize Modal open via Pencil icon on Card 0 top-right (680, card_top_y + 34) + backdrop fade animation
        const auto undimmed = corner_pixel(*backend->surface, 1275, 5).r;
        click(680.f, static_cast<float>(card_top_y + 34));
        CHECK(app->get_customize_modal_open() && opened == 1);
        corner_pixel(*backend->surface, 1275, 5);
        settle(50);
        const auto entering = corner_pixel(*backend->surface, 1275, 5).r;
        CHECK(snapshot(*backend->surface, images / "native-customize-enter.bmp"));
        settle();
        const auto dimmed = corner_pixel(*backend->surface, 1275, 5).r;
        CHECK(undimmed > entering && entering > dimmed);
        CHECK(snapshot(*backend->surface, images / "native-customize.bmp"));
        controller.hide_to_tray();
        controller.show_and_focus();
        CHECK(app->get_customize_modal_open() && text(app->get_customize_nickname_val()) == "Aperture");
        // Empty modal interior must never dismiss the editor.
        click(640, 260);
        CHECK(app->get_customize_modal_open());
        app->set_customize_nickname_val("Aperture workspace");
        // Verify inline link validation, auto-https bookmark normalization, and per-project editor override
        app->invoke_customize_add_link("Bad", "javascript:alert(1)");
        CHECK(!text(app->get_customize_link_error()).empty() && app->get_customize_links()->row_count() == 0);
        app->invoke_customize_add_link("Figma", "figma.com/file/aperture");
        CHECK(text(app->get_customize_link_error()).empty() && app->get_customize_links()->row_count() == 1
            && text(app->get_customize_links()->row_data(0)->url) == "https://figma.com/file/aperture");
        app->invoke_save_customization(path.c_str(), "Aperture workspace", "Cursor");
        settle();
        CHECK(!app->get_customize_modal_open() && opened == 1);
        {
            const auto reloaded = LauncherConfig::load(root / "settings.json");
            CHECK(reloaded.get_nickname(project.wstring()) == L"Aperture workspace");
            CHECK(reloaded.get_project_editor(project.wstring()) == "Cursor");
            const auto saved_links = reloaded.get_project_links(project.wstring());
            CHECK(saved_links.size() == 1 && saved_links[0].label == "Figma" && saved_links[0].url == "https://figma.com/file/aperture");
        }
        CHECK(text(app->get_visible_projects()->row_data(0)->editor_label) == "Cursor");
        // Reset editor override back to global default after verifying card label & persistence
        app->invoke_open_customize_modal(path.c_str());
        app->invoke_save_customization(path.c_str(), "Aperture workspace", "");
        CHECK(LauncherConfig::load(root / "settings.json").get_project_editor(project.wstring()).empty());
        CHECK(std::filesystem::is_directory(project));
        app->invoke_open_customize_modal(path.c_str());
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(!app->get_customize_modal_open());
        settle();

        // Case-insensitive search, Esc clears search, & stack filter chips
        app->invoke_search_changed("APERTURE");
        CHECK(app->get_visible_projects()->row_count() == 1);
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(text(app->get_search_query()).empty() && app->get_visible_projects()->row_count() == 3);
        app->invoke_stack_filter_changed("React");
        CHECK(app->get_visible_projects()->row_count() == 3);
        app->invoke_stack_filter_changed("All");
        settle();

        // Quick Actions Drawer via Card 0 footer "Actions" button
        click(659.f, footer_y);
        CHECK(app->get_workspace_open() && opened == 1);
        settle();
        // Sidebar STACKS shows primary stack only (React: 3, omitting secondary TypeScript), sorted by highest count first;
        // companion utilities stay inside the Actions drawer
        CHECK(app->get_stack_counts()->row_count() == 1
            && text(app->get_stack_counts()->row_data(0)->name) == "React"
            && app->get_stack_counts()->row_data(0)->count == 3);
        CHECK(app->get_workspace_tools()->row_count() == 6);
        CHECK(text(app->get_workspace_tools()->row_data(0)->name) == "Supabase"
            && text(app->get_workspace_tools()->row_data(0)->url) == "https://supabase.com/dashboard/project/abcdefghijklmnop");
        CHECK(text(app->get_workspace_tools()->row_data(1)->name) == "Firebase"
            && text(app->get_workspace_tools()->row_data(1)->url) == "https://console.firebase.google.com/project/aperture-prod/overview");
        CHECK(text(app->get_workspace_tools()->row_data(2)->url).empty());
        CHECK(text(app->get_workspace_tools()->row_data(5)->name) == "Figma"
            && text(app->get_workspace_tools()->row_data(5)->url) == "https://figma.com/file/aperture");
        CHECK(app->get_workspace_actions()->row_count() == 0);
        CHECK(snapshot(*backend->surface, images / "native-drawer-empty.bmp"));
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

        // Start action via start_primary_script / WorkingNow spotlight, test live streaming & WorkingNow Stop without switching pages
        app->set_workspace_path(""); app->set_selected_action_id("");
        app->set_workspace_open(false); settle();
        app->invoke_start_primary_script(path.c_str());
        CHECK(await_state([&] {
            return app->get_working_projects()->row_data(0)->running && app->get_running_processes()->row_count() == 1;
        }));
        CHECK(await_state([&] {
            return text(app->get_running_processes()->row_data(0)->url) == "http://localhost:54321"
                && text(app->get_working_projects()->row_data(0)->running_url) == "http://localhost:54321";
        }));
        app->set_workspace_open(false);
        settle(100);
        for (size_t i = 0; i < app->get_visible_projects()->row_count(); ++i) {
            const auto row = app->get_visible_projects()->row_data(i);
            if (text(row->path) == path) CHECK(row->running);
            else CHECK(!row->running && !row->has_icon);
        }
        CHECK(snapshot(*backend->surface, images / "native-grid-running.bmp"));
        UiTestWindows::opened_url.clear(); UiTestWindows::copied_text.clear();
        app->invoke_open_external_url(app->get_running_processes()->row_data(0)->url);
        CHECK(UiTestWindows::opened_url == L"http://localhost:54321");
        app->invoke_copy_external_url(app->get_running_processes()->row_data(0)->url);
        CHECK(UiTestWindows::copied_text == L"http://localhost:54321");
        // Stop directly from WorkingNowCard spotlight Stop button
        click(1097.f, static_cast<float>(wn_top_y + 66));
        CHECK(await_state([&] {
            return app->get_running_processes()->row_count() == 0 && !app->get_working_projects()->row_data(0)->running;
        }));
        UiTestWindows::opened_url.clear(); UiTestWindows::copied_text.clear();
        settle(50);

        // Run again to test Drawer console output streaming, Bell Activity Popover, Dev Servers page, and Stop
        controller.clear_toasts();
        app->invoke_open_workspace(path.c_str());
        app->invoke_run_action(action_id.c_str());
        CHECK(await_state([&] { return text(app->get_selected_action_url()) == "http://localhost:54321"; }));
        CHECK(text(app->get_toast_message()) == "Started \"Development server\""
            && text(app->get_toast_detail()) == "Listening on http://localhost:54321");
        settle(360);
        CHECK(snapshot(*backend->surface, images / "native-toast-server-started.bmp"));
        const auto stable_rows = app->get_workspace_actions();
        const auto stable_cards = app->get_visible_projects();
        const auto stable_urls = app->get_action_urls();
        SetEvent(output_event);
        CHECK(await_state([&] { return text(app->get_selected_action_output()).find("Controlled output 1") != std::string::npos; }));
        CHECK(app->get_workspace_actions() == stable_rows && app->get_visible_projects() == stable_cards && app->get_action_urls() == stable_urls);
        app->invoke_edit_action(action_id.c_str());
        CHECK(!app->get_action_editor_open());
        app->invoke_delete_action(action_id.c_str());
        CHECK(config.project_actions.begin()->second.size() == 1);
        app->invoke_copy_external_url(app->get_selected_action_url());
        app->invoke_open_external_url(app->get_selected_action_url());
        CHECK(UiTestWindows::copied_text == L"http://localhost:54321" && UiTestWindows::opened_url == UiTestWindows::copied_text);
        UiTestWindows::copied_text.clear();
        app->invoke_copy_action_logs();
        CHECK(Win32Utils::to_utf8(UiTestWindows::copied_text).find("Controlled output 1") != std::string::npos);
        CHECK(text(app->get_selected_action_output()).size() <= LocalUrlDetector::output_limit);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-drawer-running.bmp"));

        // Test Dev Servers full page while server is actively streaming (running project first + searchable picker)
        app->set_workspace_open(false);
        click(134, 178); // Sidebar -> Dev Servers
        CHECK(app->get_active_section() == "servers");
        CHECK(app->get_server_projects()->row_count() == 3 && app->get_server_projects()->row_data(0)->running);
        app->invoke_server_project_query_changed("northwind");
        CHECK(app->get_server_projects()->row_count() == 1
            && text(app->get_server_projects()->row_data(0)->folder) == "northwind-dashboard");
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(text(app->get_server_project_query()).empty() && app->get_server_projects()->row_count() == 3);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-servers-running.bmp"));
        // Test Actionable Attention Inbox Bell Popover + unread badge clears on click + Open URL CTA works
        CHECK(app->get_unread_notification_count() > 0 && app->get_inbox_items()->row_count() >= 1);
        CHECK(text(app->get_inbox_items()->row_data(0)->action_label) == "Open"
            && text(app->get_inbox_items()->row_data(0)->detail) == "http://localhost:54321");
        click(233, 35);
        CHECK(app->get_activity_open() && app->get_unread_notification_count() == 0);
        settle();
        CHECK(corner_pixel(*backend->surface, 1275, 5).r == undimmed);
        CHECK(snapshot(*backend->surface, images / "native-activity-popover.bmp"));
        UiTestWindows::opened_url.clear();
        app->invoke_inbox_action_clicked(app->get_inbox_items()->row_data(0)->id);
        CHECK(!app->get_activity_open() && UiTestWindows::opened_url == L"http://localhost:54321");

        // Clear logs, hide/show preserving running server, then stop from Dev Servers
        app->invoke_clear_action_logs();
        CHECK(text(app->get_selected_action_output()).empty());
        controller.hide_to_tray(); backend->pump();
        CHECK(app->get_visible_projects()->row_data(0)->running);
        controller.show_and_focus();
        app->invoke_stop_action(action_id.c_str());
        CHECK(await_state([&] { return !app->get_workspace_actions()->row_data(0)->active; }));
        CHECK(text(app->get_selected_action_status()).rfind("Stopped", 0) == 0);
        CHECK(app->get_toast_visible() && text(app->get_toast_message()) == "Server process stopped cleanly"
            && text(app->get_toast_detail()) == "Development server (port 54321)");
        settle(360);
        CHECK(snapshot(*backend->surface, images / "native-toast-server-stopped.bmp"));
        CloseHandle(output_event);

        // Deleting a saved action shows an Undo toast (4000ms) that restores it cleanly
        controller.clear_toasts();
        app->invoke_delete_action(action_id.c_str());
        CHECK(config.project_actions.begin()->second.empty());
        CHECK(app->get_toasts()->row_count() == 1
            && text(app->get_toasts()->row_data(0)->title) == "Action removed"
            && text(app->get_toasts()->row_data(0)->action_label) == "Undo"
            && app->get_toasts()->row_data(0)->duration_ms == 4500);
        app->invoke_toast_action_clicked(app->get_toasts()->row_data(0)->id);
        CHECK(config.project_actions.begin()->second.size() == 1
            && config.project_actions.begin()->second.front().id == action_id);

        // Custom SVG image icon upload/reset + missing managed icon recovery via CustomizeModal
        click(134, 90); // Back to All Projects
        settle();
        const auto icon_source = root / "custom icon.svg";
        { std::ofstream svg(icon_source); svg << R"(<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64"><rect width="64" height="64" rx="10" fill="#b35a83"/></svg>)"; }
        UiTestWindows::next_image = icon_source.wstring();
        app->invoke_open_customize_modal(path.c_str());
        app->invoke_choose_project_icon_for(path.c_str());
        CHECK(await_state([&] { return app->get_customize_has_image(); }));
        CHECK(config.get_nickname(project.wstring()) == L"Aperture workspace");
        CHECK(app->get_visible_projects()->row_data(0)->has_icon && app->get_visible_projects()->row_data(0)->folder == "aperture-web");
        app->set_customize_modal_open(false); settle();
        CHECK(snapshot(*backend->surface, images / "native-grid-custom-icon.bmp"));
        app->invoke_reset_project_icon_for(path.c_str());
        CHECK(!app->get_customize_has_image() && config.project_icons.empty() && std::filesystem::is_regular_file(icon_source));
        // Zero-effort auto-detected repo favicon loads automatically without manual upload
        {
            const auto nw = root / "projects" / "northwind-dashboard";
            const auto nw_utf8 = Win32Utils::to_utf8(nw.wstring());
            std::filesystem::create_directories(nw / "public");
            { std::ofstream fsvg(nw / "public" / "favicon.svg"); fsvg << R"(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><circle cx="16" cy="16" r="14" fill="#15803D"/></svg>)"; }
            app->invoke_open_customize_modal(nw_utf8.c_str());
            CHECK(await_state([&] { return app->get_customize_has_image() && text(app->get_customize_icon_source()) == "auto"; }));
            app->set_customize_modal_open(false);
        }
        // A missing managed icon can still be reset cleanly.
        config.project_icons[Win32Utils::normalize_path(project.wstring())] = L"icons/missing.png";
        app->invoke_open_workspace(path.c_str());
        CHECK(await_state([&] { return !text(app->get_workspace_icon_note()).empty(); }));
        CHECK(app->get_workspace_icon_assigned() && !app->get_workspace_has_icon());
        app->invoke_reset_project_icon_for(path.c_str());

        // Action editor screenshot & responsive Drawer widths
        app->invoke_edit_action(action_id.c_str());
        app->set_draft_command("npm run dev"); app->invoke_save_action();
        app->invoke_edit_action(action_id.c_str()); settle();
        CHECK(snapshot(*backend->surface, images / "native-actions-editor.bmp"));
        for (const auto size : {slint::PhysicalSize({820, 580}), slint::PhysicalSize({1440, 900})}) {
            backend->surface->set_size(size); settle();
            CHECK(snapshot(*backend->surface, images / ("native-drawer-" + std::to_string(size.width) + ".bmp")));
            if (size.width == 820) {
                const auto before_scroll = frame_hash(*backend->surface);
                app->window().dispatch_pointer_scroll_event(slint::LogicalPosition({500.f, 300.f}), 0.f, -240.f);
                settle(40);
                CHECK(frame_hash(*backend->surface) != before_scroll);
                app->window().dispatch_pointer_scroll_event(slint::LogicalPosition({500.f, 300.f}), 0.f, 240.f);
                settle(40);
            }
        }
        backend->surface->set_size(slint::PhysicalSize({1280, 820}));
        // Escape closes inline "+ Add Command" editor first without dismissing the whole Actions drawer
        CHECK(app->get_action_editor_open() && app->get_workspace_open());
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(!app->get_action_editor_open() && app->get_workspace_open());
        app->invoke_delete_action(action_id.c_str());
        CHECK(config.project_actions.begin()->second.empty() && app->get_workspace_actions()->row_count() == 0);
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(!app->get_workspace_open());

        // List View switch & List Row interactions
        click(1024.f, 62.f); // Segmented switcher "List"
        CHECK(app->get_view_mode() == "list");
        CHECK(LauncherConfig::load(root / "settings.json").view_mode == "list");
        settle();
        CHECK(snapshot(*backend->surface, images / "native-list.bmp"));
        CHECK(check_icon_choices() == 0);
        const int list_exp_before = explorer_opened, list_ed_before = opened;
        click(450.f, static_cast<float>(card_top_y + 35)); // List row body -> File Explorer
        CHECK(explorer_opened == list_exp_before + 1 && opened == list_ed_before);
        app->invoke_open_workspace(path.c_str());
        CHECK(app->get_workspace_open());
        app->window().dispatch_key_press_event(slint::SharedString("\x1b")); settle(10);
        app->invoke_open_customize_modal(path.c_str());
        app->invoke_save_customization(path.c_str(), Win32Utils::to_utf8(L"\u0645\u0634\u0631\u0648\u0639").c_str(), "");
        CHECK(LauncherConfig::load(root / "settings.json").get_nickname(project.wstring()) == L"\u0645\u0634\u0631\u0648\u0639");
        app->invoke_toggle_pin(path.c_str());
        CHECK(app->get_pinned_count() == 0);

        // Watch Folders page + adding extra folder
        click(134, 222); // Sidebar -> Watch Folders
        CHECK(app->get_active_section() == "folders");
        settle();
        CHECK(snapshot(*backend->surface, images / "native-folders.bmp"));
        std::filesystem::create_directories(root / "added-folder" / "not-another-project");
        UiTestWindows::next_folder = (root / "added-folder").wstring();
        app->invoke_add_project_clicked();
        CHECK(await_scan() && app->get_all_count() == 4);
        CHECK(config.projects_root == (root / "projects").wstring());
        CHECK(LauncherConfig::load(root / "settings.json").added_projects.size() == 1);
        controller.clear_toasts();
        UiTestWindows::next_folder = (root / "added-folder").wstring();
        app->invoke_add_project_clicked();
        CHECK(await_scan() && app->get_all_count() == 4 && config.added_projects.size() == 1);
        CHECK(app->get_toast_visible() && text(app->get_toast_message()) == "Folder already watched");
        // Removing a watched folder offers an Undo toast (4000ms) that restores it cleanly
        controller.clear_toasts();
        app->invoke_remove_folder_path(Win32Utils::to_utf8((root / "added-folder").wstring()).c_str());
        CHECK(await_scan() && config.added_projects.empty());
        CHECK(app->get_toasts()->row_count() == 1
            && text(app->get_toasts()->row_data(0)->action_label) == "Undo"
            && app->get_toasts()->row_data(0)->duration_ms == 4500);
        app->invoke_toast_action_clicked(app->get_toasts()->row_data(0)->id);
        CHECK(await_scan() && app->get_all_count() == 4 && config.added_projects.size() == 1);

        // Settings / Preferences page + Custom Editor CRUD + Terminal + Windows Integrations
        controller.clear_toasts();
        click(134, 266); // Sidebar -> Settings
        CHECK(app->get_active_section() == "settings");
        settle();
        CHECK(snapshot(*backend->surface, images / "native-settings.bmp"));
        CHECK(dark_title_pixels(*backend->surface) < 10);
        // Right canvas remains undimmed on pages (sidebar stays visible & navigable)
        CHECK(corner_pixel(*backend->surface, 1275, 5).r == undimmed);

        app->set_custom_name("Test editor");
        wchar_t self[32768] = {}; GetModuleFileNameW(nullptr, self, 32768);
        UiTestWindows::next_executable = self;
        app->invoke_browse_editor();
        CHECK(text(app->get_custom_executable()) == Win32Utils::to_utf8(self));
        app->set_custom_arguments("--new-window {path}");
        app->invoke_save_editor();
        CHECK(config.default_ide == "Test editor" && config.custom_editors.size() == 1);
        CHECK(LauncherConfig::load(root / "settings.json").custom_editors.size() == 1);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-settings-custom.bmp"));
        controller.hide_to_tray();
        controller.show_and_focus();
        CHECK(app->get_active_section() == "settings" && config.default_ide == "Test editor");
        CHECK(app->get_animations_enabled() && config.animations_enabled);
        controller.clear_toasts();
        app->invoke_animations_toggled(false);
        CHECK(!app->get_animations_enabled() && !config.animations_enabled && !app->get_motion_enabled());
        CHECK(!app->get_toast_visible()); // Quiet toggle: no noisy toast when the switch already reflects the state
        CHECK(!LauncherConfig::load(root / "settings.json").animations_enabled);
        app->invoke_animations_toggled(true);
        CHECK(app->get_animations_enabled() && config.animations_enabled && !app->get_toast_visible());
        CHECK(LauncherConfig::load(root / "settings.json").animations_enabled);
        app->set_motion_enabled(true);

        CHECK(app->get_terminal_shell() == "powershell" && !app->get_custom_terminal_saved());
        app->invoke_terminal_shell_changed("cmd");
        CHECK(app->get_terminal_shell() == "cmd" && config.terminal_shell == "cmd" && !app->get_custom_terminal_saved());
        CHECK(LauncherConfig::load(root / "settings.json").terminal_shell == "cmd");
        app->set_terminal_executable(Win32Utils::to_utf8(process_helper).c_str());
        app->set_terminal_arguments("--directory {path} {command}");
        app->invoke_save_terminal();
        CHECK(app->get_custom_terminal_saved());
        CHECK(LauncherConfig::load(root / "settings.json").terminal_executable == process_helper);
        CHECK(LauncherConfig::load(root / "settings.json").terminal_shell == "cmd");
        // Switching back to PowerShell while a custom terminal is saved clears the custom override cleanly
        app->invoke_terminal_shell_changed("powershell");
        CHECK(!app->get_custom_terminal_saved() && config.terminal_executable.empty() && config.terminal_shell == "powershell");
        app->set_terminal_executable(Win32Utils::to_utf8(process_helper).c_str());
        app->invoke_save_terminal();
        CHECK(app->get_custom_terminal_saved());
        app->invoke_reset_terminal();
        CHECK(!app->get_custom_terminal_saved() && config.terminal_executable.empty());
        app->invoke_terminal_shell_changed("cmd");
        CHECK(config.terminal_shell == "cmd");
        app->window().dispatch_pointer_scroll_event(slint::LogicalPosition({700.f, 400.f}), 0.f, -520.f);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-settings-terminal-cmd.bmp"));
        app->invoke_terminal_shell_changed("powershell");
        CHECK(app->get_terminal_shell() == "powershell" && LauncherConfig::load(root / "settings.json").terminal_shell == "powershell");
        settle();
        CHECK(snapshot(*backend->surface, images / "native-settings-terminal-ps.bmp"));
        app->window().dispatch_pointer_scroll_event(slint::LogicalPosition({700.f, 400.f}), 0.f, 520.f);
        settle();
        app->invoke_remove_editor();
        CHECK(config.default_ide == "System default" && config.custom_editors.empty());

        UiTestWindows::integration_allowed = false;
        app->invoke_startup_toggled(true); app->invoke_global_shortcut_toggled(true); app->invoke_tray_toggled(true);
        CHECK(!config.startup && !config.global_shortcut && !config.minimize_to_tray);
        CHECK(!app->get_startup_enabled() && !app->get_global_shortcut_enabled() && !app->get_tray_enabled());
        UiTestWindows::integration_allowed = true;
        app->invoke_startup_toggled(true); app->invoke_global_shortcut_toggled(true); app->invoke_tray_toggled(true);
        CHECK(config.startup && config.global_shortcut && config.minimize_to_tray);
        CHECK(UiTestWindows::startup && UiTestWindows::hotkey && UiTestWindows::tray);
        CHECK(UiTestWindows::last_hotkey_spec == "Ctrl+Alt+L" && text(app->get_global_shortcut_keys()) == "Ctrl+Alt+L");

        // The Slint fallback must minimize normally even when a tray icon is registered.
        app->invoke_window_minimize_clicked();
        CHECK(backend->surface->visible && app->window().is_minimized());
        app->window().set_minimized(false);

        // Custom global shortcut recording, inline error validation, rollback on unavailable hotkey, and reset
        controller.clear_toasts();
        app->set_recording_shortcut(true);
        app->invoke_global_shortcut_recording_changed(true);
        CHECK(!UiTestWindows::hotkey && text(app->get_shortcut_error()).empty());
        // Bare modifier stays silent; bare key shows inline error under Global shortcut (no toast spam)
        app->invoke_global_shortcut_recorded(true, false, false, "\x11");
        CHECK(app->get_recording_shortcut() && config.global_shortcut_keys == "Ctrl+Alt+L" && text(app->get_shortcut_error()).empty());
        app->invoke_global_shortcut_recorded(false, false, false, "a");
        CHECK(app->get_recording_shortcut() && config.global_shortcut_keys == "Ctrl+Alt+L"
            && !text(app->get_shortcut_error()).empty() && !app->get_toast_visible());
        // Valid custom shortcut registers, saves, clears inline error, and updates UI
        app->invoke_global_shortcut_recorded(false, true, false, " ");
        CHECK(!app->get_recording_shortcut() && text(app->get_shortcut_error()).empty()
            && UiTestWindows::hotkey && UiTestWindows::last_hotkey_spec == "Alt+Space");
        CHECK(config.global_shortcut_keys == "Alt+Space" && text(app->get_global_shortcut_keys()) == "Alt+Space");
        CHECK(LauncherConfig::load(root / "settings.json").global_shortcut_keys == "Alt+Space");
        app->window().dispatch_pointer_scroll_event(slint::LogicalPosition({700.f, 400.f}), 0.f, -520.f);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-settings-custom-shortcut.bmp"));
        app->window().dispatch_pointer_scroll_event(slint::LogicalPosition({700.f, 400.f}), 0.f, 520.f);
        settle();
        // Unavailable shortcut shows inline error and rolls back without overwriting saved preference
        controller.clear_toasts();
        UiTestWindows::integration_allowed = false;
        app->invoke_global_shortcut_recorded(true, false, true, "k");
        CHECK(config.global_shortcut_keys == "Alt+Space" && text(app->get_global_shortcut_keys()) == "Alt+Space"
            && !text(app->get_shortcut_error()).empty() && !app->get_toast_visible());
        UiTestWindows::integration_allowed = true;
        // Reset restores default Ctrl+Alt+L and clears inline error
        app->invoke_global_shortcut_reset();
        CHECK(text(app->get_shortcut_error()).empty());
        CHECK(config.global_shortcut_keys == "Ctrl+Alt+L" && text(app->get_global_shortcut_keys()) == "Ctrl+Alt+L");
        CHECK(UiTestWindows::hotkey && UiTestWindows::last_hotkey_spec == "Ctrl+Alt+L");
        CHECK(LauncherConfig::load(root / "settings.json").global_shortcut_keys == "Ctrl+Alt+L");

        // TrayOverlay preview when global shortcut pressed and tray isn't registered yet
        app->invoke_tray_toggled(false);
        CHECK(!UiTestWindows::tray);
        app->invoke_minimize_to_tray_requested();
        CHECK(app->get_tray_overlay_open());
        settle();
        CHECK(snapshot(*backend->surface, images / "native-tray-overlay.bmp"));
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(!app->get_tray_overlay_open());
        app->invoke_startup_toggled(false); app->invoke_global_shortcut_toggled(false);
        CHECK(!UiTestWindows::startup && !UiTestWindows::hotkey);

        // Return to All Projects via Sidebar nav
        click(134, 90);
        CHECK(app->get_active_section() == "all");

        // Top-center Sonner 3-card toast stack: verify REAL enter animation, 3-card depth stacking, deduplication,
        // middle-truncated monospace path, hover-to-expand, action button + real exit animation, Esc dismiss, and Bell suppression
        controller.clear_toasts();
        settle(40);
        const auto frame_before_toast = frame_hash(*backend->surface);
        int toast_action_hits = 0;
        controller.push_toast("Path copied to clipboard", path, AppController::ToastKind::Success);
        CHECK(app->get_toasts()->row_count() == 1
            && app->get_toasts()->row_data(0)->duration_ms == 2400
            && app->get_toasts()->row_data(0)->detail_mono
            && app->get_toasts()->row_data(0)->stack_depth == 0);
        // Frame 0 mounts hidden above the top edge; pump 35ms for enter-timer, render to trigger 0->1 transition, then advance 70ms mid-flight!
        corner_pixel(*backend->surface);
        const auto f0 = frame_hash(*backend->surface);
        CHECK(f0 == frame_before_toast);
        settle(35);
        corner_pixel(*backend->surface);
        const auto f1 = frame_hash(*backend->surface);
        CHECK(f1 != frame_before_toast);
        settle(70);
        const auto f2 = frame_hash(*backend->surface);
        CHECK(app->window().has_active_animations());
        CHECK(f2 != frame_before_toast && f2 != f1);
        CHECK(snapshot(*backend->surface, images / "native-toast-mid-enter.bmp"));
        settle(360);
        const auto frame_settled_toast = frame_hash(*backend->surface);
        CHECK(frame_settled_toast != f2 && !app->window().has_active_animations());

        // Deduplicating an identical active toast bumps generation in-place instead of duplicating
        controller.push_toast("Path copied to clipboard", path, AppController::ToastKind::Success);
        CHECK(app->get_toasts()->row_count() == 1 && app->get_toasts()->row_data(0)->generation == 2);

        // Stacking up to 3 visible Sonner cards (oldest -> newest in model, stack_depth = 2, 1, 0)
        controller.push_toast("Editor unavailable", "Install it or choose another editor.", AppController::ToastKind::Warning);
        controller.push_toast("Removed from Working now", path, AppController::ToastKind::Info, "Undo", [&] { ++toast_action_hits; });
        CHECK(app->get_toasts()->row_count() == 3);
        CHECK(app->get_toasts()->row_data(0)->stack_depth == 2);
        CHECK(app->get_toasts()->row_data(1)->stack_depth == 1);
        CHECK(app->get_toasts()->row_data(2)->stack_depth == 0 && app->get_toasts()->row_data(2)->duration_ms == 4500);
        settle(420);
        const auto frame_stacked = frame_hash(*backend->surface);
        CHECK(snapshot(*backend->surface, images / "native-sonner-stacked.bmp"));

        // Hovering the front toast fans out all 3 cards cleanly (hover-to-expand)
        app->window().dispatch_pointer_move_event(slint::LogicalPosition({640.f, 44.f}));
        settle(320);
        const auto frame_expanded = frame_hash(*backend->surface);
        CHECK(frame_expanded != frame_stacked);
        CHECK(snapshot(*backend->surface, images / "native-sonner-expanded.bmp"));
        app->window().dispatch_pointer_exit_event();
        settle(320);

        // 4th toast evicts the oldest so stack stays capped at 3 active cards
        controller.push_toast("Update download failed", "SHA-256 verification mismatch", AppController::ToastKind::Error);
        CHECK(app->get_toasts()->row_data(0)->exiting && app->get_toasts()->row_data(3)->duration_ms == 3600);
        settle(260);
        CHECK(app->get_toasts()->row_count() == 3);

        // Escape dismisses the front toast cleanly
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(app->get_toasts()->row_data(2)->exiting);
        settle(260);
        CHECK(app->get_toasts()->row_count() == 2);

        // Action button on the front Undo toast runs callback, triggers real 200ms exit animation, then removes it
        const auto frame_before_exit = frame_hash(*backend->surface);
        const int undo_toast_id = app->get_toasts()->row_data(1)->id;
        app->invoke_toast_action_clicked(undo_toast_id);
        CHECK(toast_action_hits == 1 && app->get_toasts()->row_data(1)->exiting);
        corner_pixel(*backend->surface);
        const auto anim_exit_0 = app->window().has_active_animations();
        settle(40);
        const auto frame_mid_exit = frame_hash(*backend->surface);
        const auto anim_exit_1 = app->window().has_active_animations();
        CHECK(anim_exit_0 && anim_exit_1 && frame_mid_exit != frame_before_exit);
        settle(240);
        CHECK(app->get_toasts()->row_count() == 1);
        controller.clear_toasts();
        CHECK(app->get_toasts()->row_count() == 0);

        // Opening Bell Activity Popover clears any floating toast and marks unread notifications read
        CHECK(app->get_unread_notification_count() > 0);
        controller.push_toast("Copied path", path, AppController::ToastKind::Success);
        CHECK(app->get_toasts()->row_count() == 1);
        click(233, 35);
        CHECK(app->get_activity_open() && app->get_toasts()->row_count() == 0 && app->get_unread_notification_count() == 0);
        settle();
        CHECK(corner_pixel(*backend->surface, 1275, 5).r == undimmed);
        CHECK(snapshot(*backend->surface, images / "native-notification-center.bmp"));
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(!app->get_activity_open() && app->get_unread_notification_count() == 0);
        settle();

        // Onboarding 3-step preferences flow (empty folder start, real inline folder browser, editor, terminal, finish & skip)
        app->invoke_open_onboarding();
        CHECK(app->get_onboarding_open() && app->get_onboarding_step() == 1 && app->get_onboarding_folders()->row_count() == 0);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-onboarding-step1.bmp"));
        app->invoke_onboarding_open_picker();
        CHECK(app->get_onboarding_picker_open());
        app->invoke_onboarding_picker_navigate(Win32Utils::to_utf8(root.wstring()).c_str());
        CHECK(app->get_onboarding_picker_entries()->row_count() >= 1);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-onboarding-picker.bmp"));
        app->invoke_onboarding_picker_confirm(Win32Utils::to_utf8((root / "projects").wstring()).c_str());
        CHECK(!app->get_onboarding_picker_open() && app->get_onboarding_folders()->row_count() == 1);
        app->invoke_onboarding_picker_confirm(Win32Utils::to_utf8((root / "added-folder").wstring()).c_str());
        CHECK(app->get_onboarding_folders()->row_count() == 2);
        app->set_onboarding_step(2);
        settle();
        CHECK(snapshot(*backend->surface, images / "native-onboarding-step2.bmp"));
        app->set_onboarding_step(3);
        app->set_onboarding_terminal_id("cmd");
        settle();
        CHECK(snapshot(*backend->surface, images / "native-onboarding-step3.bmp"));
        app->invoke_onboarding_finish();
        CHECK(!app->get_onboarding_open() && config.onboarding_completed && config.terminal_shell == "cmd");
        CHECK(LauncherConfig::load(root / "settings.json").onboarding_completed);
        CHECK(await_scan());
        app->invoke_terminal_shell_changed("powershell");
        app->invoke_open_onboarding();
        CHECK(app->get_onboarding_open());
        app->window().dispatch_key_press_event(slint::SharedString("\x1b"));
        CHECK(!app->get_onboarding_open());
        settle();

        // A failed preferences write rolls the displayed layout and terminal shell back.
        config.settings_file = root / "settings.json" / "cannot-write.json";
        app->set_view_mode("grid"); app->invoke_view_mode_changed("grid");
        CHECK(app->get_view_mode() == "list" && config.view_mode == "list");
        app->set_terminal_shell("cmd"); app->invoke_terminal_shell_changed("cmd");
        CHECK(app->get_terminal_shell() == "powershell" && config.terminal_shell == "powershell");
        config.settings_file = root / "settings.json";

        // Root switching while a scan is pending must publish only the latest root.
        std::filesystem::create_directories(root / "replacement" / "Only latest");
        app->invoke_refresh_clicked();
        UiTestWindows::next_folder = (root / "replacement").wstring();
        app->invoke_change_projects_directory();
        CHECK(await_scan() && app->get_all_count() == 2);
        app->invoke_search_changed("Only latest");
        CHECK(app->get_visible_projects()->row_count() == 1 && app->get_visible_projects()->row_data(0)->folder == "Only latest");
        app->invoke_search_changed("");

        // Multi-row grid stress test (13 projects = 5 rows x 3 cols, 3 pinned, multiple stacks): verify ZERO card stacking or overlap!
        for (int i = 0; i < 13; ++i) {
            const auto dir = root / "multirow" / ("proj-" + std::string(i < 10 ? "0" : "") + std::to_string(i));
            std::filesystem::create_directories(dir);
            if (i % 5 == 0) {
                std::ofstream m(dir / "package.json");
                m << R"({"description":"Interactive dashboard with live hot-reloading and modular widgets.","dependencies":{"react":"19","next":"15","typescript":"5"},"scripts":{"build":"next build","dev":"next dev","lint":"eslint"}})";
            }
            else if (i % 5 == 1) { std::ofstream m(dir / "Cargo.toml"); m << "[package]\nname=\"crate" + std::to_string(i) + "\"\ndescription=\"Low-latency native Rust service compiled for desktop targets.\"\n"; }
            else if (i % 5 == 2) { std::ofstream m(dir / "go.mod"); m << "module ex" + std::to_string(i) + "\n"; }
            else if (i % 5 == 3) { std::ofstream m(dir / "pyproject.toml"); m << "[project]\nname=\"py" + std::to_string(i) + "\"\n"; }
            else { std::ofstream m(dir / "pubspec.yaml"); m << "name: fl" + std::to_string(i) + "\n"; }
            if (i < 3) config.set_working_now(dir.wstring(), true);
        }
        UiTestWindows::next_folder = (root / "multirow").wstring();
        app->invoke_change_projects_directory();
        CHECK(await_scan() && app->get_all_count() == 14 && app->get_pinned_count() == 3);
        CHECK(app->get_working_projects()->row_count() == 3);
        CHECK(text(app->get_working_projects()->row_data(0)->default_action_name) == "dev");
        app->set_view_mode("grid"); app->invoke_view_mode_changed("grid");
        backend->surface->set_size(slint::PhysicalSize({1280, 820}));
        settle();
        CHECK(snapshot(*backend->surface, images / "native-grid-multirow.bmp"));
        const auto m_wn_top = find_card_top_y(1000, 90, 220);
        const auto m_wn_bot = find_card_bot_y(1000, m_wn_top + 165, 420);
        const auto m_row0_top = find_card_top_y(1000, m_wn_bot + 72, 480);
        const auto m_row0_bot = find_card_bot_y(1000, m_row0_top + 140, 720);
        const auto m_row1_top = find_card_top_y(1000, m_row0_bot + 5, 760);
        CHECK(m_row0_top >= m_wn_bot + 60);
        CHECK(m_row0_bot >= m_row0_top + 165);
        CHECK(m_row1_top >= m_row0_bot + 12);
        backend->surface->set_size(slint::PhysicalSize({1440, 900}));
        settle();
        CHECK(snapshot(*backend->surface, images / "native-grid-multirow-1440.bmp"));
        app->set_view_mode("list"); app->invoke_view_mode_changed("list");
        backend->surface->set_size(slint::PhysicalSize({1280, 820}));

        // Switch back to replacement root for resize & animation checks.
        UiTestWindows::next_folder = (root / "replacement").wstring();
        app->invoke_change_projects_directory();
        CHECK(await_scan());

        for (const auto size : {slint::PhysicalSize({820, 580}), slint::PhysicalSize({960, 640}), slint::PhysicalSize({1440, 900})}) {
            backend->surface->set_size(size); settle();
            CHECK(snapshot(*backend->surface, images / ("native-resize-" + std::to_string(size.width) + ".bmp")));
            click(134, 266);
            settle();
            CHECK(snapshot(*backend->surface, images / ("native-settings-" + std::to_string(size.width) + ".bmp")));
            click(134, 90);
        }
        backend->surface->set_size(slint::PhysicalSize({1280, 820}));
        settle();

        // Refresh visibly rotates while active and stops using animation frames.
        app->set_is_refreshing(true);
        const auto refresh_first = frame_hash(*backend->surface);
        settle(70);
        CHECK(frame_hash(*backend->surface) != refresh_first);
        app->set_is_refreshing(false);

        // Reduced motion mode snaps modal backdrop without intermediate fade frames and leaves zero active animations.
        controller.clear_toasts();
        app->set_motion_enabled(false);
        app->invoke_open_customize_modal(Win32Utils::to_utf8((root / "replacement" / "Only latest").wstring()).c_str());
        CHECK(corner_pixel(*backend->surface, 1275, 5).r == dimmed);
        app->set_customize_modal_open(false);
        CHECK(corner_pixel(*backend->surface, 1275, 5).r == undimmed);
        app->window().dispatch_pointer_exit_event();
        settle();
        CHECK(!app->window().has_active_animations());
        app->set_motion_enabled(true);
        settle();
        CHECK(!app->window().has_active_animations());

        // In-App Updater UI flow (offline mock hooks: toggle, up-to-date, update available toast + Settings banner, SHA-256 mismatch, verified download + silent installer launch)
        {
            const std::string mock_installer_bytes = "abc";
            const std::string mock_installer_sha = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
            std::string mock_release_tag = "v" + AppUpdater::current_version();
            std::string mock_download_bytes = mock_installer_bytes;
            bool launched_installer = false;
            bool launched_silent = false;
            std::filesystem::path launched_path;

            auto hooks = std::make_shared<AppUpdater::Hooks>();
            hooks->is_installed_app = [] { return true; };
            hooks->http_get_text = [&](const std::string& url, std::string& out_body, std::string&) {
                if (url.find("SHA256SUMS.txt") != std::string::npos) {
                    out_body = mock_installer_sha + " *Launchdeck-Setup-Windows-x64.exe\n";
                    return true;
                }
                out_body = std::string(R"({"tag_name":")") + mock_release_tag + R"(","html_url":"https://github.com/izzaldin-salah/Project-Launcher/releases/tag/)" + mock_release_tag
                    + R"(","draft":false,"prerelease":false,"body":"New features and polish","assets":[)"
                    + R"({"name":"Launchdeck-Setup-Windows-x64.exe","size":36700160,"browser_download_url":"https://github.com/izzaldin-salah/Project-Launcher/releases/download/)" + mock_release_tag + R"(/Launchdeck-Setup-Windows-x64.exe"},)"
                    + R"({"name":"SHA256SUMS.txt","size":128,"browser_download_url":"https://github.com/izzaldin-salah/Project-Launcher/releases/download/)" + mock_release_tag + R"(/SHA256SUMS.txt"}]})";
                return true;
            };
            hooks->http_download_file = [&](const std::string&, const std::filesystem::path& dest,
                                            const AppUpdater::ProgressCallback& progress, const std::atomic_bool&,
                                            std::string&) {
                std::ofstream out(dest, std::ios::binary);
                out << mock_download_bytes;
                if (progress) progress(mock_download_bytes.size(), mock_download_bytes.size(), 100);
                return true;
            };
            hooks->launch_installer = [&](const std::filesystem::path& p, bool silent, std::string&) {
                launched_installer = true;
                launched_silent = silent;
                launched_path = p;
                return true;
            };
            controller.set_updater_hooks(hooks);

            // Toggle persistence
            CHECK(app->get_auto_check_updates() && config.auto_check_updates);
            app->invoke_auto_check_updates_toggled(false);
            CHECK(!app->get_auto_check_updates() && !LauncherConfig::load(root / "settings.json").auto_check_updates);
            app->invoke_auto_check_updates_toggled(true);
            CHECK(app->get_auto_check_updates() && LauncherConfig::load(root / "settings.json").auto_check_updates);

            // 1. Up-to-date check
            app->invoke_check_for_updates();
            CHECK(await_state([&] { return !controller.is_update_busy() && text(app->get_update_state()) == "up_to_date"; }));

            // 2. Newer version detected -> toast with Update action + unread bell event + Settings banner
            mock_release_tag = "v9.9.0";
            const int unread_before = app->get_unread_notification_count();
            app->invoke_check_for_updates();
            CHECK(await_state([&] { return !controller.is_update_busy() && text(app->get_update_state()) == "available"; }));
            CHECK(text(app->get_update_version()) == "9.9.0");
            CHECK(app->get_unread_notification_count() == unread_before + 1);
            CHECK(app->get_toasts()->row_count() == 1 && text(app->get_toasts()->row_data(0)->action_label) == "Update");
            click(134, 266); // Navigate to Settings
            CHECK(app->get_active_section() == "settings");
            settle();
            CHECK(snapshot(*backend->surface, images / "native-settings-update-available.bmp"));

            // 3. Loading spinner toast + in-place morph test + tampered download rejected by SHA-256 check
            controller.clear_toasts();
            const int loading_id = controller.push_toast("Downloading Launchdeck v9.9.0\xE2\x80\xA6",
                                                         "Verifying SHA-256 signature from GitHub Releases",
                                                         AppController::ToastKind::Loading);
            CHECK(loading_id > 0 && app->get_toasts()->row_count() == 1
                && text(app->get_toasts()->row_data(0)->variant) == "loading"
                && app->get_toasts()->row_data(0)->duration_ms == 0);
            settle(360);
            CHECK(snapshot(*backend->surface, images / "native-toast-loading.bmp"));
            controller.update_toast(loading_id, "Update verified \xC2\xB7 v9.9.0",
                                    "SHA-256 matched. Ready to restart and install.",
                                    AppController::ToastKind::Success);
            CHECK(app->get_toasts()->row_count() == 1
                && app->get_toasts()->row_data(0)->id == loading_id
                && text(app->get_toasts()->row_data(0)->variant) == "success"
                && app->get_toasts()->row_data(0)->duration_ms == 2400);
            controller.clear_toasts();

            mock_download_bytes = "bad-bytes";
            app->invoke_download_and_install_update();
            CHECK(await_state([&] { return !controller.is_update_busy() && text(app->get_update_state()) == "available"; }));
            CHECK(!launched_installer && text(app->get_update_status_text()).find("SHA-256") != std::string::npos);

            // 4. Verified download passes SHA-256, morphs toast in-place to Update verified, and launches silent installer
            controller.clear_toasts();
            mock_download_bytes = mock_installer_bytes;
            app->invoke_download_and_install_update();
            CHECK(await_state([&] { return !controller.is_update_busy() && text(app->get_update_state()) == "installing"; }));
            CHECK(launched_installer && launched_silent && std::filesystem::exists(launched_path));
            CHECK(text(app->get_toast_message()) == "Update verified \xC2\xB7 v9.9.0"
                && text(app->get_toast_type()) == "success");
            settle(360);
            CHECK(snapshot(*backend->surface, images / "native-settings-update-installing.bmp"));

            // Hybrid smooth scroll verification in Settings:
            // 1. Notched mouse wheel (-120px) glides smoothly via VSync exponential decay and blends rapid ticks
            backend->surface->set_size(slint::PhysicalSize({1280, 720}));
            settle(120);
            const float scroll_before = app->get_main_scroll_y();
            backend->surface->window().dispatch_pointer_scroll_event(slint::LogicalPosition({760.f, 400.f}), 0.f, -120.f);
            settle(20);
            const float scroll_mid = app->get_main_scroll_y();
            CHECK(scroll_mid < scroll_before - 5.f && scroll_mid > scroll_before - 105.f);
            // Rapid 2nd wheel notch mid-glide blends continuously to target without resetting
            backend->surface->window().dispatch_pointer_scroll_event(slint::LogicalPosition({760.f, 400.f}), 0.f, -60.f);
            settle(360);
            corner_pixel(*backend->surface);
            backend->pump();
            const float scroll_settled = app->get_main_scroll_y();
            CHECK(scroll_settled <= scroll_mid && scroll_settled <= scroll_before - 170.f);
            CHECK(!app->window().has_active_animations());

            // 2. Precision touchpad small delta (+8px upward) bypasses glide and passes 1:1 natively with zero active animations
            const float tp_before = app->get_main_scroll_y();
            backend->surface->window().dispatch_pointer_scroll_event(slint::LogicalPosition({760.f, 400.f}), 0.f, 8.f);
            settle(10);
            const float tp_after = app->get_main_scroll_y();
            CHECK(std::abs((tp_after - tp_before) - 8.f) < 1.5f);
            CHECK(!app->window().has_active_animations());
            settle(180); // let touchpad gesture cooldown finish

            // FPS HUD toggles cleanly on/off and leaves zero active animations when hidden
            app->set_fps_overlay_visible(true);
            settle(280);
            CHECK(text(app->get_fps_label()).find("FPS") != std::string::npos);
            CHECK(snapshot(*backend->surface, images / "native-fps-hud.bmp"));
            app->set_fps_overlay_visible(false);
            settle(80);
            CHECK(!app->window().has_active_animations());
        }
    }
    {
        // First-launch onboarding regression: missing default root must NOT trigger a scan error toast while onboarding is open
        auto fresh_config = LauncherConfig::load(root / "fresh-settings.json");
        CHECK(!fresh_config.onboarding_completed);
        fresh_config.projects_root = (root / "missing-first-run-root").wstring();
        fresh_config.minimize_to_tray = false; fresh_config.global_shortcut = false;
        auto fresh_app = AppWindow::create();
        AppController fresh_controller(fresh_app, fresh_config);
        fresh_controller.initialize(false);
        for (int elapsed = 0; elapsed < 260; elapsed += 10) {
            backend->pump(); std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(fresh_app->get_onboarding_open());
        CHECK(!fresh_app->get_toast_visible() && fresh_app->get_toasts()->row_count() == 0);
        // Skipping onboarding when default folder does not exist must still stay quiet
        fresh_app->invoke_onboarding_skip();
        for (int elapsed = 0; elapsed < 160; elapsed += 10) {
            backend->pump(); std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(!fresh_app->get_onboarding_open());
        CHECK(!fresh_app->get_toast_visible() && fresh_app->get_toasts()->row_count() == 0);
    }
    {
        // Simulate Windows discarding a minimized window while the software
        // renderer still believes the previous frame is in its buffer.
        backend->buffer_type = OffscreenWindow::BufferType::ReusedBuffer;
        auto app = AppWindow::create();
        app->set_motion_enabled(false);
        app->show();
        auto& surface = *backend->surface;
        surface.set_size(slint::PhysicalSize({1280, 820}));
        backend->pump();
        const auto size = surface.size();
        std::vector<slint::Rgb8Pixel> frame(size.width * size.height);
        surface.pixels.render(frame, size.width);
        surface.pixels.render(frame, size.width);
        const auto expected = frame;
        std::fill(frame.begin(), frame.end(), slint::Rgb8Pixel{});
        app->invoke_invalidate_surface();
        surface.pixels.render(frame, size.width);
        CHECK(std::equal(frame.begin(), frame.end(), expected.begin(), [](auto a, auto b) {
            return a.r == b.r && a.g == b.g && a.b == b.b;
        }));
        app->hide();
    }
    backend->pump();
    std::filesystem::remove_all(root);
    std::cout << "PASS: offscreen controller discovery, search, views, Unicode customization, actions, Dev Servers, Watch Folders, Settings, TrayOverlay and resizing\n";
}
