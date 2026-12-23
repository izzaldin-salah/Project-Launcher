#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct LocalUrl {
    std::string url;
    bool local = false;
};

// Streaming ANSI normalization and URL extraction. No network requests are made.
class LocalUrlDetector {
public:
    static constexpr size_t output_limit = 65536;
    static std::optional<LocalUrl> validate(std::string value, bool allow_public = true);
    void append(std::string_view bytes);
    void flush();
    const std::string& output() const { return recent; }
    const std::vector<LocalUrl>& urls() const { return found; }
    std::optional<LocalUrl> preferred() const;
private:
    enum class Escape { Plain, Esc, Csi, Osc, OscEsc } escape = Escape::Plain;
    std::string recent, token;
    std::vector<LocalUrl> found;
    void finish_token();
};
