#pragma once
#include "gui/theme.h"
#include "gui/view.h"
#include "gui/views/frames_data.h"
#include "gui/views/timeline_viewport.h"

// The charts of the Frames view, one above the other and with the same time axis.
namespace kprof::gui
{
class FrameCharts
{
public:
    // What the user selects in them goes to the shared selection. They grow, up to a limit, to fill `height`.
    void draw(ViewContext& context, const SharedFrames& data, const FrameStats& stats, float height);

private:
    struct Line
    {
        ImU32 color;
        std::string name;
        FrameValue value;
    };
    struct Plot
    {
        float top = 0, bottom = 0;
        double highest = 0;                 // at the top edge, in ms or FPS
        bool fps = false;                   // in FPS the longest frames are the lowest points
        double yOf(double ms) const { return yOfValue(!fps ? ms : ms > 0 ? 1000 / ms : highest); }
        double yOfValue(double value) const { return bottom - std::min(value / highest, 1.0) * (bottom - top); }
    };
    enum class Gesture : uint8_t { None, Pressed, Pan, Range };

    void drawControls();
    Plot beginPlot(const char* id, const std::vector<Line>& lines, const CauseTally* slow, float height, double highest, bool fps = false);
    void drawLine(const Plot& plot, const Line& line) const;
    void drawTypical(const Plot& plot, double ms) const;
    void labelTypical(const Plot& plot, double ms) const;       // on top of the rest
    void drawSlow(const Plot& plot) const;
    void drawLimits(const FrameStats& stats);
    void drawTimes() const;
    void drawMarks(const ViewContext& context, float top, float bottom) const;
    void drawTooltip(const ViewContext& context, const FrameFacts& facts) const;
    void trackPointer(ViewContext& context);
    void handleKeys(ViewContext& context);
    void click(const ViewContext& context) const;
    void select(const ViewContext& context, const FrameFacts& frame) const;
    void showFrames();
    void reveal(const ViewContext& context);

    // Positions in the frames of the first visible one and past the last one. And whether a whole block starts
    // at a position and is visible.
    std::pair<size_t, size_t> visible() const;
    const FrameBlock* blockAt(size_t frame, size_t last) const;
    const FrameFacts* at(int64_t time) const;       // the one in progress at that time
    float x(int64_t time) const { return left_ + (float)view_.xOf(time); }

    timeline::Viewport view_;
    SharedFrames data_;
    const Trace* trace_ = nullptr;          // only while drawing
    float left_ = 0, right_ = 0;
    float natural_ = 0;                     // height of everything the last time, without the extra height of the plots
    bool fps_ = false;                      // the main chart shows FPS instead of ms
    Gesture gesture_ = Gesture::None;
    ImGuiID pressed_ = 0;
    bool pressedRight_ = false, hovered_ = false, focused_ = false;
    int64_t anchor_ = 0;
    TimeRange seenRange_;
    std::optional<uint32_t> known_;         // the program shown last time
    std::optional<uint32_t> lastFrame_;
};

ImU32 limitColor(FrameLimit limit);
void drawDistribution(const Distribution& distribution, size_t frames, float height);
}
