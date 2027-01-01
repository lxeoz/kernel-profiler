#pragma once
#include "gui/renderer.h"
#include "gui/views/card_picture.h"
#include "session/query.h"

#include <filesystem>
#include <optional>
#include <string>

namespace kprof::gui
{
// The dialog that makes an image of the result, to paste in a chat. It shows that very image, so that nothing is shared without having
// been seen. Lives as long as the document.
class ShareWindow
{
public:
    void open() { opening_ = true; }
    void draw(Document& document, Renderer& renderer);
    // Outside the frame: renders what the last one laid out. Returns whether another frame is needed.
    bool render(Renderer& renderer);

    // A button was clicked: the caller then calls act(), outside the frame.
    bool wantsToAct() const { return wanted_ != Action::None; }
    // Copies the image to the clipboard or saves it in a file that the user chooses. The dialog starts with the folder and name of the capture.
    void act(HWND window, const std::filesystem::path& capture);

    bool settled() const { return !opening_ && (!shown_ || (!working_ && !pending_)); }
    void nameOnlyTheGame() { onlyGame_ = true; }
    const Image& image() const { return image_; }           // empty if there is none

private:
    enum class Action : uint8_t { None, Copy, Save };
    struct Cards { ResultCard relevant, onlyGame; KernelNamesNote names; };        // both, so that choosing between them takes no time

    void drawPreview(Renderer& renderer, float width);
    void close(Renderer& renderer);

    bool opening_ = false, shown_ = false, onlyGame_ = false;
    bool working_ = false;              // calculating the content
    bool pending_ = false;              // the content is ready and the image is not
    bool waited_ = false;               // the names of the functions of Windows were not there from the start
    int failures_ = 0;                  // in a row, of the graphics card
    std::optional<std::pair<uint64_t, bool>> made_;         // what the image was made from: the generation of cards_, and onlyGame_
    CardList list_;                     // laid out in a frame, and kept until it is rendered
    Image image_;
    std::string problem_, said_, error_;
    std::filesystem::path saved_;
    Action wanted_ = Action::None;
    Query<std::optional<Document::ProgramPick>, Cards> cards_;
};
}
