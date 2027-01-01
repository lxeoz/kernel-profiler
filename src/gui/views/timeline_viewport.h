#pragma once
#include "session/selection.h"

// Which part of the capture is on screen. It does no drawing.
namespace kprof::gui::timeline
{
// A range of whole pixels from the start of the capture, at some zoom. The end is exclusive.
struct ColumnRange
{
    int64_t first = 0, last = 0;
    int64_t count() const { return last - first; }
    bool operator==(const ColumnRange&) const = default;
};

// Positions are in pixels from the start of the capture at the current zoom, rounded to whole pixels.
// That way, panning moves the picture without grouping the small spans in a different way, and nothing
// flickers.
class Viewport
{
public:
    void attach(TimeRange whole, int64_t frequency);
    void resize(int width);                     // call it once per frame, before anything else

    int width() const { return width_; }
    double ticksPerPixel() const { return ticksPerPixel_; }
    TimeRange whole() const { return whole_; }
    TimeRange visible() const { return { timeAt(0), timeAt(width_) }; }
    bool showsAll() const { return ticksPerPixel_ >= widest(); }

    double xOf(int64_t time) const { return (double)(time - whole_.t0) * pixelsPerTick_ - (double)column_; }
    int64_t timeAt(double x) const { return whole_.t0 + (int64_t)(((double)column_ + x) * ticksPerPixel_ + 0.5); }

    // The columns of another zoom that cover what is on screen, and the time range of some columns.
    ColumnRange columns(double ticksPerPixel) const;
    TimeRange times(ColumnRange columns, double ticksPerPixel) const;

    void pan(double pixels);                    // positive = later
    void zoom(double factor, double x);         // factor < 1 zooms in; the time under x stays in place
    void show(TimeRange range, double share);   // centered, filling that share of the width
    void showAll() { show(whole_, 1); }

private:
    double widest() const;
    double narrowest() const;
    void settle();

    TimeRange whole_;
    int64_t frequency_ = 1;
    int width_ = 0;
    double ticksPerPixel_ = 1, pixelsPerTick_ = 1;
    double left_ = 0;                           // with decimals, so that slow drags add up
    int64_t column_ = 0;                        // left_ rounded, which is what is shown
    std::optional<std::pair<TimeRange, double>> pending_;   // from a show() before the width was known
};
}
