#include "analysis/window_focus.h"

#include <algorithm>

namespace kprof
{
std::vector<AwaySpan> awaySpans(const Trace& trace, uint32_t process)
{
    std::vector<AwaySpan> spans;
    const FocusChanges& changes = trace.focus;
    if (changes.empty()) return spans;
    const auto hold = [&](uint32_t holder, int64_t t0, int64_t t1) {
        t0 = std::max(t0, trace.start), t1 = std::min(t1, trace.end);
        if (holder == process || t1 <= t0) return;
        if (!spans.empty() && spans.back().t1 == t0)
        {
            spans.back().t1 = t1;
            if (spans.back().other == kNoIndex) spans.back().other = holder;
        }
        else spans.push_back({ t0, t1, holder });
    };
    hold(changes.front().before, trace.start, changes.front().time);
    for (size_t i = 0; i < changes.size(); ++i) hold(changes[i].now, changes[i].time, i + 1 < changes.size() ? changes[i + 1].time : trace.end);
    return spans;
}

double awayShare(std::span<const AwaySpan> spans, int64_t t0, int64_t t1)
{
    int64_t away = 0;
    for (const AwaySpan& span : spans) away += std::max<int64_t>(0, std::min(span.t1, t1) - std::max(span.t0, t0));
    return t1 > t0 ? (double)away / (double)(t1 - t0) : 0;
}
}
