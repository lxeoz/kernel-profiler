#pragma once
#include "gui/theme.h"
#include "gui/view.h"
#include "gui/views/network_data.h"

// What was received and sent over time, in two plots with their own scale, one under the other.
namespace kprof::gui
{
class NetworkChart
{
public:
    // The height without any traffic: only the time axis is left, and it still accepts the same gestures.
    static float emptyHeight();
    static bool hasTraffic(const NetworkData& data);
    // Dragging over it chooses a range, and a double click goes back to the whole capture.
    void draw(ViewContext& context, const NetworkData& data, float height);

private:
    struct Plot
    {
        float top = 0, bottom = 0;
        double highest = 1;                 // bytes per second at the top edge
    };
    // most: bytes in the highest point of the plot
    Plot drawPlot(const NetworkData& data, bool sent, double most, float top, float height) const;
    void drawTimes(const Trace& trace, float y) const;
    void drawPauses(const Trace& trace, const NetworkData& data, const Plot& received) const;
    void drawTooltip(const Trace& trace, const NetworkData& data) const;
    void trackPointer(ViewContext& context);

    float x(int64_t time) const { return left_ + (float)((double)(time - shown_.t0) / (double)shown_.length()) * (right_ - left_); }
    int64_t timeAt(float x) const { return shown_.t0 + (int64_t)((double)(x - left_) / (double)(right_ - left_) * (double)shown_.length()); }

    float title_ = 0, left_ = 0, right_ = 0;
    double partSeconds_ = 1;                // duration of each point
    TimeRange shown_;
    bool dragging_ = false;
    int64_t from_ = 0, to_ = 0;
};
ImU32 trafficColor(bool sent);
}
