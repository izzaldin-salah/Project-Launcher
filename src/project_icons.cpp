#include "project_icons.hpp"
#include "icon_codec.hpp"
#include <windows.h>
#include <objbase.h>

ProjectIconManager::ProjectIconManager(std::filesystem::path path, Completion callback)
    : root(std::move(path)), loaded(std::move(callback)), worker([this] { run(); }) {}
ProjectIconManager::~ProjectIconManager() {
    { std::lock_guard lock(mutex); stopping = true; queue.clear(); }
    changed.notify_one(); worker.join();
}
void ProjectIconManager::request(const std::wstring& metadata) {
    if (metadata.empty()) return;
    { std::lock_guard lock(mutex);
      if (stopping || cache.contains(metadata) || pending.contains(metadata)) return;
      pending.insert(metadata); queue.push_back({Kind::Load, metadata, metadata, {}}); }
    changed.notify_one();
}
void ProjectIconManager::request_external(const std::wstring& key, std::filesystem::path source_file) {
    if (key.empty() || source_file.empty()) return;
    { std::lock_guard lock(mutex);
      if (stopping || cache.contains(key) || pending.contains(key)) return;
      pending.insert(key); queue.push_back({Kind::LoadExternal, key, std::move(source_file), {}}); }
    changed.notify_one();
}
void ProjectIconManager::import_file(std::filesystem::path source, Completion completion) {
    { std::lock_guard lock(mutex);
      if (stopping) return;
      queue.push_back({Kind::Import, source.wstring(), std::move(source), std::move(completion)}); }
    changed.notify_one();
}
void ProjectIconManager::remove_managed(const std::wstring& metadata) {
    { std::lock_guard lock(mutex);
      if (stopping) return;
      queue.push_back({Kind::Remove, metadata, metadata, {}}); }
    changed.notify_one();
}
std::optional<IconResult> ProjectIconManager::cached(const std::wstring& metadata) const {
    std::lock_guard lock(mutex);
    const auto found = cache.find(metadata);
    if (found == cache.end()) return {};
    return found->second;
}
IconResult ProjectIconManager::decode(const std::filesystem::path& path) { return IconCodec::decode(path); }
std::filesystem::path ProjectIconManager::find_repo_icon(const std::filesystem::path& project_dir) {
    std::error_code ec;
    if (project_dir.empty() || !std::filesystem::is_directory(project_dir, ec)) return {};
    static const wchar_t* CANDIDATES[] = {
        // Web / Vite / Next.js / Nuxt / SvelteKit / Astro
        L"public/favicon.svg",
        L"public/favicon.png",
        L"public/favicon.ico",
        L"public/apple-touch-icon.png",
        L"public/logo.svg",
        L"public/logo.png",
        L"app/icon.svg",
        L"app/icon.png",
        L"app/favicon.ico",
        L"src/app/icon.svg",
        L"src/app/icon.png",
        L"src/app/favicon.ico",
        L"src/favicon.svg",
        L"src/favicon.png",
        L"src/favicon.ico",
        L"static/favicon.svg",
        L"static/favicon.png",
        L"static/favicon.ico",
        // Desktop / Native / Assets
        L"assets/favicon.svg",
        L"assets/app.ico",
        L"assets/icon.svg",
        L"assets/icon.png",
        L"assets/logo.svg",
        L"assets/logo.png",
        L"assets/images/logo.png",
        L"src-tauri/icons/128x128.png",
        L"src-tauri/icons/icon.png",
        L"src-tauri/icons/icon.ico",
        // Flutter / Mobile
        L"web/favicon.png",
        L"web/icons/Icon-192.png",
        L"android/app/src/main/res/mipmap-xxxhdpi/ic_launcher.png",
        L"windows/runner/resources/app_icon.ico",
        // Root fallbacks
        L"favicon.svg",
        L"favicon.png",
        L"favicon.ico",
        L"icon.svg",
        L"icon.png",
        L"logo.svg",
        L"logo.png",
        L"app.ico"
    };
    for (const wchar_t* rel : CANDIDATES) {
        const auto candidate = project_dir / rel;
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
        ec.clear();
    }
    return {};
}
std::filesystem::path ProjectIconManager::managed_path(const std::wstring& metadata) const {
    const std::filesystem::path relative(metadata);
    if (relative.is_absolute() || relative.has_root_name() || relative.parent_path() != L"icons"
        || relative.extension() != L".png" || relative.filename() == L"..") return {};
    return root / relative;
}
void ProjectIconManager::run() {
    for (;;) {
        Request request;
        { std::unique_lock lock(mutex); changed.wait(lock, [&] { return stopping || !queue.empty(); });
          if (stopping) return;
          request = std::move(queue.front()); queue.pop_front(); }
        const auto key = request.key;
        if (request.kind == Kind::Remove) {
            const auto file = managed_path(key);
            if (!file.empty()) { std::error_code ec; std::filesystem::remove(file, ec); }
            { std::lock_guard lock(mutex); cache.erase(key); }
            continue;
        }
        IconResult result;
        if (request.kind == Kind::Load) {
            const auto file = managed_path(key);
            if (file.empty()) result.error = "Invalid managed icon assignment.";
            else { ++decodes; result = decode(file); }
            result.metadata = key;
        } else if (request.kind == Kind::LoadExternal) {
            ++decodes;
            result = decode(request.path);
            result.metadata = key;
        } else {
            ++decodes; result = decode(request.path);
            if (result.pixels) {
                GUID id{}; wchar_t name[40]{};
                std::error_code ec;
                std::filesystem::create_directories(root / "icons", ec);
                if (ec || FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, 40)) result.error = "The icon folder could not be created.";
                else {
                    result.metadata = L"icons/" + std::wstring(name + 1, 36) + L".png";
                    const auto destination = managed_path(result.metadata);
                    auto temporary = destination; temporary += L".tmp";
                    if (!IconCodec::save_png(temporary, *result.pixels) ||
                        !MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) {
                        result.error = "The managed icon copy could not be saved.";
                        std::filesystem::remove(temporary, ec);
                    }
                }
            }
        }
        if (!result.error.empty()) result.pixels.reset();
        { std::lock_guard lock(mutex);
          pending.erase(key);
          if (!result.metadata.empty()) cache[result.metadata] = result;
          while (cache.size() > 256) {
              auto item = cache.begin();
              if (item->first == result.metadata) ++item;
              cache.erase(item);
          }
          if (stopping) return; }
        if (request.kind == Kind::Import) { if (request.completion) request.completion(result); }
        else if (loaded) loaded(result);
    }
}
