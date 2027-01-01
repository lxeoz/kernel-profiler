#pragma once
#include "base/error.h"
#include <cstdint>
#include <filesystem>
#include <vector>

namespace kprof::gui
{
struct Image
{
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;          // 4 bytes per pixel, no padding between rows
};

// Both need COM.
Result<void> savePng(const Image& image, const std::filesystem::path& file);
Result<std::vector<uint8_t>> pngOf(const Image& image);         // the same file, in memory
}
