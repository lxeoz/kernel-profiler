#include "gui/clipboard_image.h"

#include <cstring>
#include <memory>
#include <span>

namespace kprof::gui
{
namespace
{
using GlobalBlock = std::unique_ptr<void, decltype(&GlobalFree)>;

GlobalBlock blockOf(std::span<const uint8_t> bytes)
{
    GlobalBlock block(GlobalAlloc(GMEM_MOVEABLE, bytes.size()), GlobalFree);
    void* memory = block ? GlobalLock(block.get()) : nullptr;
    if (!memory) return { nullptr, GlobalFree };
    memcpy(memory, bytes.data(), bytes.size());
    GlobalUnlock(block.get());
    return block;
}

struct OpenedClipboard
{
    bool open = false;
    explicit OpenedClipboard(HWND owner)
    {
        // Programs that keep a history of the clipboard lock it for a moment after each change.
        constexpr int kTries = 10;
        for (int i = 0; i < kTries && !(open = OpenClipboard(owner)); ++i) Sleep(20);
    }
    ~OpenedClipboard() { if (open) CloseClipboard(); }
};

// Windows becomes the owner of the memory if it accepts it; otherwise it is freed here.
bool put(UINT format, GlobalBlock& block)
{
    if (!format || !SetClipboardData(format, block.get())) return false;
    (void)block.release();
    return true;
}
}

std::vector<uint8_t> dibOf(const Image& image)
{
    const size_t row = ((size_t)image.width * 3 + 3) / 4 * 4;       // rows are aligned to 4 bytes
    BITMAPINFOHEADER header{ .biSize = sizeof(header), .biWidth = (LONG)image.width, .biHeight = (LONG)image.height, .biPlanes = 1, .biBitCount = 24, .biCompression = BI_RGB, .biSizeImage = (DWORD)(row * image.height) };
    std::vector<uint8_t> bytes(sizeof(header) + row * image.height);
    memcpy(bytes.data(), &header, sizeof(header));
    for (size_t y = 0; y < image.height; ++y)
    {
        const uint8_t* from = image.rgba.data() + (image.height - 1 - y) * image.width * 4;
        uint8_t* to = bytes.data() + sizeof(header) + y * row;
        for (size_t x = 0; x < image.width; ++x, from += 4, to += 3) to[0] = from[2], to[1] = from[1], to[2] = from[0];
    }
    return bytes;
}

Result<void> copyImage(HWND owner, const Image& image)
{
    // Everything is prepared before emptying the clipboard.
    auto png = pngOf(image);
    if (!png) return std::unexpected(png.error());
    GlobalBlock pngBlock = blockOf(*png), dibBlock = blockOf(dibOf(image));
    if (!pngBlock || !dibBlock) return fail("There is not enough memory to copy the image.");

    const OpenedClipboard clipboard(owner);
    if (!clipboard.open) return fail("Another program is using the clipboard. Try again.");
    if (!EmptyClipboard()) return fail("Could not copy the image: " + describeWin32(GetLastError()));
    // Programs take the first format that they understand.
    const bool first = put(RegisterClipboardFormatW(L"PNG"), pngBlock);
    const DWORD error = GetLastError();
    if (!put(CF_DIB, dibBlock) && !first) return fail("Could not copy the image: " + describeWin32(error));
    return {};
}
}
