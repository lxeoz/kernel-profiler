#pragma once
#include "gui/theme.h"
#include "gui/view.h"
#include "gui/views/stutters_report.h"

// The explanation of one frame: how long each part took compared with a normal frame, and the chain
// of causes, where every step links to its evidence.
namespace kprof::gui
{
// Text that wraps at the edge of the window.
void paragraph(std::string_view value, ImU32 color);

class StutterDetails
{
public:
    void draw(ViewContext& context, const SharedReport& report, size_t sequence, size_t slow);

private:
    struct Key
    {
        uint32_t frame = kNoIndex;
        SharedReport report;
        bool operator==(const Key&) const = default;
    };
    struct Told
    {
        uint32_t frame = kNoIndex;
        FrameStory story;
    };

    void drawCause(ViewContext& context, const SlowFrame& slow, const CauseStory& cause, bool main);
    void drawStep(ViewContext& context, const SlowFrame& slow, const StoryStep& step, bool last);
    static void drawStack(const std::vector<std::string>& stack);
    static void drawFunctions(ViewContext& context, const CauseStory& cause);

    Query<Key, Told> story_;
};
}
