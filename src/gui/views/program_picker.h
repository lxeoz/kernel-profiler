#pragma once
#include "gui/view.h"

#include <string>
#include <vector>

// Chooses which of the programs that drew frames is shown. The views about one program share it. The
// choice is kept in the document, so it applies to all of them and to the report.
//
// Stutters and Frames also follow the selected process, because they are used to explore it. Overview only changes
// when the user chooses here: it is about the game, and a click on a thread of the desktop must not replace it.
namespace kprof::gui
{
struct PickedProgram
{
    uint32_t process = 0;
    uint64_t swapChain = 0;
    uint32_t frames = 0;
    std::string label;
};

class ProgramPicker
{
public:
    void attach(const Document& document);              // only works the first time, so it can be called in every frame
    bool empty() const { return programs_.empty(); }    // no program drew frames, or they were not recorded
    // Whether there is something to choose: another program, or any of them if none looks like a game.
    bool hasChoice() const { return programs_.size() > 1 || (!programs_.empty() && !noGame_.empty()); }
    const PickedProgram& chosen() const { return programs_[chosen_]; }
    size_t index() const { return chosen_; }
    const std::string& noGame() const { return noGame_; }       // why there is no game; empty if there is one

    bool follow(const ViewContext& context);            // follows the shared selection; returns whether its frame changed
    bool draw(ViewContext& context);                    // returns whether another program was chosen
    // For Overview, which only changes when the user chooses. Until then it shows the game, or that there is none.
    void drawPicked(ViewContext& context);
    // If there is no game and nothing was chosen, it says so in place of the view and returns true. Judging
    // the frames of whatever program drew the most would be misleading.
    bool drawNoGame(ViewContext& context);
    bool undecided(const ViewContext& context) const;   // the same, without drawing anything

private:
    void adopt(const ViewContext& context);             // what was chosen in another view
    size_t indexOf(const Document::ProgramPick& program) const;     // programs_.size() if it is not there
    bool drawChoice(ViewContext& context, const std::string& shown, bool none);

    std::vector<PickedProgram> programs_;               // the game first, the desktop at the end
    std::string noGame_;
    bool known_ = false;
    size_t chosen_ = 0;
    std::optional<uint32_t> lastProcess_, lastFrame_;
    std::optional<Document::ProgramPick> lastPick_;
};
}
