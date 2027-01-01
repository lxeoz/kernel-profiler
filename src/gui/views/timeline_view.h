#pragma once
#include "analysis/cause_group.h"
#include "gui/views/copy_button.h"
#include "gui/views/timeline_menu.h"
#include "gui/views/timeline_overlay.h"

// The Timeline view: frames, GPU, CPUs and threads on the same time axis. timeline.cpp has the
// background calculations and the layout, timeline_input.cpp the mouse and the keyboard, and
// timeline_draw.cpp the drawing. The content of the lanes comes from timeline_data, and they are
// painted by timeline_paint, _frames and _overlay.
namespace kprof::gui::timeline
{
constexpr float kLabelWidth = 200;
constexpr double kKeyZoom = 1.5;
constexpr double kFrameShare = 0.45, kFitShare = 0.9;   // of the width, to show a frame with some context or to fill the view with it

class TimelineView final : public View
{
public:
    void draw(ViewContext& context) override;
    bool settled() const override { return !lanes_.catchingUp(); }

private:
    enum class Place : uint8_t { None, Ruler, Frames, Path, Lanes };
    enum class Gesture : uint8_t { None, Pressed, Pan, Range, Cancelled };
    enum class HitKind : uint8_t { None, Frame, Segment, Run, Gap, Interrupt, Packet, Io, Burst, Plot, Limit, SoundCut, Pipeline };

    // What is under the mouse. item is an index in the trace, except for Frame (position in the
    // strip) and Segment (position in the path).
    struct Hit
    {
        HitKind kind = HitKind::None;
        uint32_t item = kNoIndex;
        LaneSpan span;
        const Row* row = nullptr;
        Band band;
    };
    // The positions on screen in this frame.
    struct Layout
    {
        ImVec2 origin;
        float labelWidth = 0, left = 0, right = 0;
        Band overview, ruler, frames, path, lanes;      // lanes: the visible part
        float rowsTop = 0;                              // position of the first row, with the scroll applied
    };
    // A figure drawn over the time scale.
    struct RulerLabel
    {
        float x0 = 0, x1 = 0;
        std::string text;
    };
    // The calculations are repeated when the symbols are ready, because timers are recognized by name.
    struct ExplainKey
    {
        uint32_t index = 0;
        bool symbolsBusy = false;
        bool operator==(const ExplainKey&) const = default;
    };

    void prepare(ViewContext& context);
    void prepareFrame(ViewContext& context);
    void followSelection(ViewContext& context);
    void place(ImVec2 space);
    void drawToolbar(ViewContext& context);

    void trackPointer(ViewContext& context, Place place);
    void drag(ViewContext& context);
    void click(ViewContext& context);
    void openMenu(ViewContext& context);
    void clickLabel(ViewContext& context, const Row& row);
    void wheel();
    void keyboard(ViewContext& context);
    void overviewInput();
    void fitSelection(const ViewContext& context);
    void fit(const ViewContext& context, const Hit& hit);
    void stepSlowFrame(const ViewContext& context, int direction);

    Hit pick(ImVec2 mouse);
    const LaneSpan* spanUnder(const LaneIndex& lane, double x, double reach);       // valid until the next call
    std::optional<TimeRange> extentOf(const Trace& trace, const Hit& hit) const;

    void paintLanes(ViewContext& context);
    void paintRow(ViewContext& context, const Row& row, Band band);
    void paintHeader(const Trace& trace, const Row& row, Band band);
    void paintLabel(ViewContext& context, const Row& row, Band band);
    void paintPinned(ViewContext& context);
    void paintCursor(const Trace& trace);
    std::optional<RulerLabel> labelOfRange(const Trace& trace, TimeRange range) const;
    std::optional<RulerLabel> labelOfPointer(const Trace& trace) const;
    void writeLabel(std::string_view label, std::string_view detail, float x, Band band, ImU32 color, bool strong = false);
    void drawTooltip(ViewContext& context);
    void drawLabelTooltip(const Trace& trace, const Row& row);
    ImU32 plotColor(RowKind kind) const;
    ImU32 runColor(const Trace& trace, uint32_t run) const;

    const FrameWindow* selectedWindow() const { return strip_ && selectedFrame_ ? &strip_->windows[*selectedFrame_] : nullptr; }

    Query<int, SystemLanes> systemQuery_;
    Query<uint32_t, ProcessLanes> processQuery_;
    Query<std::vector<uint32_t>, std::vector<ThreadLane>> involvedQuery_;
    struct Explained
    {
        uint32_t process = kNoIndex;
        FrameBlame blame;
        SlowCauses causes;
    };
    static Explained explain(const AnalysisContext& context, uint32_t process);

    Query<ExplainKey, Explained> explainQuery_;
    Query<ExplainKey, WakeChain> chainQuery_;

    // Valid only during the current frame.
    const SystemLanes* system_ = nullptr;
    const ProcessLanes* process_ = nullptr;
    const FrameStrip* strip_ = nullptr;
    const SlowCauses* causes_ = nullptr;        // of the slow frames of strip_
    std::optional<uint32_t> selectedFrame_;     // position in the strip
    FramePath path_;
    bool incomplete_ = false;                   // the lanes or the explanation of the frame are still being calculated
    RowList rows_;
    Layout layout_;
    Hit hit_;
    Place hovered_ = Place::None;
    std::vector<ImU32> processColors_;
    std::optional<uint32_t> brightThread_;
    std::pair<std::optional<uint32_t>, std::optional<uint32_t>> colorsFor_;     // the process and thread that the colors were chosen for
    uint64_t look_ = 0;                         // changes with the colors

    Viewport view_;
    LaneCache lanes_;
    std::vector<LaneSpan> near_, frames_;       // the spans under the mouse, and the frames on screen
    std::array<uint64_t, 3> generations_{};
    LanePainter painter_;
    RowOptions options_;
    CopyButton copyRange_;
    float labelWidth_ = kLabelWidth;            // at 96 DPI
    bool attached_ = false;

    // The selection in the last frame. If the current one is different, another view changed it.
    std::optional<uint32_t> seenFrame_, seenThread_;
    TimeRange seenRange_;
    std::optional<uint32_t> scrollToThread_;
    enum class Focus : uint8_t { None, Run, Frame, Range } focus_ = Focus::None;     // what was selected last
    uint32_t run_ = kNoIndex;                   // the selected run, which is not part of the shared selection
    bool runOnCpu_ = false;

    Gesture gesture_ = Gesture::None;
    Place pressedAt_ = Place::None;
    bool pressedRight_ = false, pressedLabel_ = false;
    int64_t anchor_ = 0;
    TimeRange rangeBefore_;
    CodeMenu menu_;
    float scroll_ = 0;                          // pending vertical scroll, in pixels
};
}
