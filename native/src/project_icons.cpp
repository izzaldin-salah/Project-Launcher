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
      pending.insert(metadata); queue.push_back({Kind::Load, metadata, {}}); }
    changed.notify_one();
}
void ProjectIconManager::import_file(std::filesystem::path source, Completion completion) {
    { std::lock_guard lock(mutex);
      if (stopping) return;
      queue.push_back({Kind::Import, std::move(source), std::move(completion)}); }
    changed.notify_one();
}
void ProjectIconManager::remove_managed(const std::wstring& metadata) {
    { std::lock_guard lock(mutex);
      if (stopping) return;
      queue.push_back({Kind::Remove, metadata, {}}); }
    changed.notify_one();
}
std::optional<IconResult> ProjectIconManager::cached(const std::wstring& metadata) const {
    std::lock_guard lock(mutex);
    const auto found = cache.find(metadata);
    if (found == cache.end()) return {};
    return found->second;
}
IconResult ProjectIconManager::decode(const std::filesystem::path& path) { return IconCodec::decode(path); }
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
        const auto key = request.path.wstring();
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
