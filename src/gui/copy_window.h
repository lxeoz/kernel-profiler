#pragma once
#include "gui/file_writing.h"

#include <filesystem>
#include <utility>

namespace kprof::gui
{
// The dialog that saves a copy of the open capture with the names of its functions, to open it on another PC.
// It says what the copy will hold before saving anything. Lives as long as the document.
class CopyWindow
{
public:
    void open() { opening_ = true; }
    void draw(Document& document, const NamingOptions& naming);
    // True once after the save button is clicked. The caller then asks for the file, outside the frame, and calls save.
    bool wantsFile() { return std::exchange(wantsFile_, false); }
    void save(std::filesystem::path file) { writing_.start(std::move(file)); }
    bool settled() const { return !opening_ && !writing_.working(); }

private:
    void drawProgress(Document& document, const NamingOptions& naming);

    bool opening_ = false, wantsFile_ = false;
    FileWriting writing_;
};
}
