#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <vector>

struct IconPixels {
    unsigned width = 0, height = 0;
    std::vector<unsigned char> rgba;
};
struct IconResult {
    std::wstring metadata;
    std::shared_ptr<const IconPixels> pixels;
    std::string error;
};
class ProjectIconManager {
public:
    using Completion = std::function<void(const IconResult&)>;
    ProjectIconManager(std::filesystem::path profile_directory, Completion loaded);
    ~ProjectIconManager();
    void request(const std::wstring& metadata);
    void request_external(const std::wstring& key, std::filesystem::path source_file);
    void import_file(std::filesystem::path source, Completion);
    void remove_managed(const std::wstring& metadata);
    std::optional<IconResult> cached(const std::wstring&) const;
    size_t decode_count() const { return decodes.load(); }
    static IconResult decode(const std::filesystem::path&);
    static std::filesystem::path find_repo_icon(const std::filesystem::path& project_dir);
private:
    enum class Kind { Load, LoadExternal, Import, Remove };
    struct Request { Kind kind; std::wstring key; std::filesystem::path path; Completion completion; };
    std::filesystem::path root;
    Completion loaded;
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::deque<Request> queue;
    std::set<std::wstring> pending;
    std::map<std::wstring, IconResult> cache;
    std::atomic<size_t> decodes{0};
    bool stopping = false;
    std::thread worker;
    std::filesystem::path managed_path(const std::wstring&) const;
    void run();
};
