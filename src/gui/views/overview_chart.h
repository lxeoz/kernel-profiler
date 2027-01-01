#pragma once
#include "analysis/cause_group.h"
#include "analysis/game_study.h"
#include "gui/view.h"
#include "gui/views/chart_parts.h"

#include <optional>
#include <string>
#include <vector>

// The whole capture at a glance: how long every frame took, with the slow ones in the color of their cause.
namespace kprof::gui
{
// Summed up in a fixed number of columns, so that an hour takes no more memory than a minute.
struct GameChart
{
    struct Column
    {
        float low = 0, high = 0, last = 0;      // ms; high = 0 without frames
        bool broken = false;                    // no frames for a while before it
    };
    struct Slow
    {
        uint32_t frame = kNoIndex;              // in Graphics::frames
        int64_t t0 = 0, t1 = 0;
        double ms = 0, usual = 0;
        CauseGroup group = CauseGroup::Unknown;
        std::string cause;                      // in one line
    };
    std::vector<Column> columns;                // from the start of the capture to its end
    std::vector<Slow> slow;                     // by time
    CauseTally byCause{};
    uint32_t process = kNoIndex;
    double usual = 0;                           // ms
    double top = 0;                             // of the scale, in ms; longer frames are cut
    int64_t start = 0;                          // of the capture
    double seconds = 1, tick = 1;               // length of the capture, and of one tick of its clock
};
GameChart gameChart(const Trace& trace, const GameStudy& study, FrameNamer& namer);     // only with hasFrames()

// Where and at what size to draw, so that the chart can also be painted outside a window.
struct ChartPen
{
    ImDrawList* list = nullptr;
    float unit = 1;                             // pixels for each pixel at 96 DPI
    float textSize = 0;                         // in pixels
};
// Paints the chart and its scales between two points, without interaction. Returns how many marks each cause has: a slow frame
// that would be covered by the mark of a longer one gets none.
CauseTally paintGameChart(const ChartPen& pen, const GameChart& chart, ImVec2 from, ImVec2 to);

// lit: highlight only the slow frames with this cause.
void drawGameChart(ViewContext& context, const GameChart& chart, std::optional<CauseGroup> lit);
}
