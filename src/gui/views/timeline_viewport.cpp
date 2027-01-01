#include "gui/views/timeline_viewport.h"

#include <algorithm>
#include <cmath>

namespace kprof::gui::timeline
{
namespace
{
constexpr double kNarrowestPixel = 5e-8;        // seconds; a run of a microsecond then takes 20 pixels
}

void Viewport::attach(TimeRange whole, int64_t frequency)
{
    whole_ = whole;
    whole_.t1 = std::max(whole.t1, whole.t0 + 1);
    frequency_ = std::max<int64_t>(frequency, 1);
}

double Viewport::widest() const { return (double)whole_.length() / std::max(width_, 1); }
double Viewport::narrowest() const { return std::min((double)frequency_ * kNarrowestPixel, widest()); }

void Viewport::resize(int width)
{
    width = std::max(width, 1);
    if (width != width_)
    {
        const bool all = !width_ || showsAll();
        width_ = width;
        if (all) ticksPerPixel_ = widest();
        settle();
    }
    if (auto wanted = std::exchange(pending_, {})) show(wanted->first, wanted->second);
}

void Viewport::settle()
{
    ticksPerPixel_ = std::clamp(ticksPerPixel_, narrowest(), widest());
    left_ = std::clamp(left_, 0.0, std::max(0.0, (double)whole_.length() / ticksPerPixel_ - width_));
    column_ = (int64_t)std::floor(left_);
    pixelsPerTick_ = 1 / ticksPerPixel_;
}

ColumnRange Viewport::columns(double ticksPerPixel) const
{
    if (ticksPerPixel == ticksPerPixel_) return { column_, column_ + width_ };
    const double ratio = ticksPerPixel_ / ticksPerPixel;
    return { (int64_t)std::floor((double)column_ * ratio), (int64_t)std::ceil((double)(column_ + width_) * ratio) };
}

TimeRange Viewport::times(ColumnRange columns, double ticksPerPixel) const
{
    auto at = [&](int64_t column) { return whole_.t0 + (int64_t)((double)column * ticksPerPixel + 0.5); };
    return { at(columns.first), at(columns.last) };
}

void Viewport::pan(double pixels)
{
    left_ += pixels;
    settle();
}

void Viewport::zoom(double factor, double x)
{
    const double time = (left_ + x) * ticksPerPixel_;
    ticksPerPixel_ = std::clamp(ticksPerPixel_ * factor, narrowest(), widest());
    left_ = time / ticksPerPixel_ - x;
    settle();
}

void Viewport::show(TimeRange range, double share)
{
    if (!width_)
    {
        pending_ = { range, share };
        return;
    }
    const double middle = (double)(range.t0 - whole_.t0) + (double)range.length() / 2;
    ticksPerPixel_ = std::clamp((double)range.length() / (share * width_), narrowest(), widest());
    left_ = middle / ticksPerPixel_ - width_ / 2.0;
    settle();
}
}
