#pragma once
#include "gui/image_file.h"
#include <windows.h>
#include <cstdint>
#include <vector>

namespace kprof::gui
{
// Replaces the content of the clipboard with an image: as a PNG, which browsers and chats look for, and as a bitmap, which every
// Windows program understands. Needs COM. If it fails before writing anything, the clipboard keeps what it had.
Result<void> copyImage(HWND owner, const Image& image);

// The bitmap in the format of the clipboard (CF_DIB): a header and the rows from bottom to top.
std::vector<uint8_t> dibOf(const Image& image);
}
