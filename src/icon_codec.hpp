#pragma once
#include "project_icons.hpp"
namespace IconCodec {
IconResult decode(const std::filesystem::path&);
bool save_png(const std::filesystem::path&, const IconPixels&);
}
