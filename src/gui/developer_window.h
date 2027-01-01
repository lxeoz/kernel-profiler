#pragma once
#include "gui/file_writing.h"

#include <windows.h>
#include <filesystem>
#include <optional>
#include <utility>

namespace kprof::gui
{
// The dialog that makes a small file about one slow frame, for the player to attach when reporting a problem to the developer
// of the game. It says what the file will hold before saving it, and sends nothing. Lives as long as the document.
class DeveloperWindow
{
public:
    void open(std::optional<uint32_t> frame) { opening_ = true, frame_ = frame; }       // in Graphics::frames; without it, the worst one
    void draw(Document& document, const NamingOptions& naming);
    // True once after the save button is clicked. The caller then calls askWhere, outside the frame.
    bool wantsFile() { return std::exchange(wantsFile_, false); }
    void askWhere(HWND window, const std::filesystem::path& capture);
    void save(std::filesystem::path file) { writing_.start(std::move(file)); }
    bool settled() const { return !opening_ && !writing_.working(); }

private:
    void drawChoices();
    void drawProgress(Document& document, const NamingOptions& naming);

    bool opening_ = false, wantsFile_ = false;
    std::optional<uint32_t> frame_;
    int around_ = 5;                        // seconds
    FileWriting writing_;
};
}
