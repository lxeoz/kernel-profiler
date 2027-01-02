#include "analysis/moment.h"
#include "analysis/diagnosis_text.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <set>

namespace kprof
{
namespace
{
const GameFrame& frameOf(const Trace& trace, const FrameWindow& window) { return trace.graphics.frames[window.frame]; }

// The first frame that matches, in any swap chain of the program.
struct Found { const FrameWindow* window = nullptr; const SlowFrame* slow = nullptr; };
template <class Match> Found findFrame(const GameStudy& study, Match matches)
{
    for (const SequenceBlame& blame : study.blame.sequences)
    {
        const auto window = std::ranges::find_if(blame.sequence.frames, matches);
        if (window == blame.sequence.frames.end()) continue;
        const auto slow = std::ranges::find(blame.slow, window->frame, [](const SlowFrame& s) { return s.window.frame; });
        return { &*window, slow == blame.slow.end() ? nullptr : &*slow };
    }
    return {};
}

int64_t lengthOf(const FrameWindow& window) { return window.t1 - window.t0; }
}

std::string pieceText(const Trace& trace)
{
    if (!trace.piece || trace.frequency <= 0) return {};
    const auto seconds = [&](int64_t ticks) { return (double)ticks / (double)trace.frequency; };
    return std::format("This is {:.1f} s of a capture of {:.1f} s, cut to send the frame that ended at {:.2f} s. Command lines, accounts and some names were left out.",
        seconds(trace.piece->t1 - trace.piece->t0), seconds(trace.piece->whole), seconds(trace.piece->frame - trace.start));
}

std::optional<Moment> momentOf(const Trace& trace, const GameStudy& study, std::optional<uint32_t> frame, double seconds)
{
    if (!study.hasFrames() || trace.frequency <= 0 || study.process >= trace.processes.size()) return {};
    const SequenceBlame& main = study.frames();
    Found found;
    if (frame) found = findFrame(study, [&](const FrameWindow& w) { return w.frame == *frame; });
    else if (!main.slow.empty())
    {
        found.slow = &*std::ranges::max_element(main.slow, {}, &SlowFrame::excess);
        found.window = &found.slow->window;
    }
    else
        for (const FrameWindow& window : main.sequence.frames)
            if (window.verdict == FrameVerdict::Normal && (!found.window || lengthOf(window) > lengthOf(*found.window))) found.window = &window;
    if (!found.window || lengthOf(*found.window) <= 0) return {};

    const auto side = (int64_t)(std::max(seconds, 0.0) * (double)trace.frequency);
    const FrameWindow& window = *found.window;
    Moment moment{ .frame = window.frame, .slow = found.slow != nullptr, .start = window.t0, .length = lengthOf(window) };
    moment.piece = { .t0 = std::max(window.t0 - side, trace.start), .t1 = std::min(window.t1 + side, trace.end), .whole = trace.end - trace.start,
        .frame = frameOf(trace, window).presentStart, .pid = trace.processes[study.process].pid };
    return moment;
}

std::optional<uint32_t> slowFrameNear(const GameStudy& study, int64_t time)
{
    if (!study.hasFrames() || study.frames().slow.empty()) return {};
    const auto away = [&](const SlowFrame& slow) { return time < slow.window.t0 ? slow.window.t0 - time : std::max<int64_t>(time - slow.window.t1, 0); };
    return std::ranges::min_element(study.frames().slow, {}, away)->window.frame;
}

std::vector<uint32_t> programsBehind(const Trace& trace, const GameStudy& study, const Piece& piece, FrameNamer& namer)
{
    std::set<uint32_t> processes{ study.process };
    const auto add = [&](uint32_t thread) { if (thread < trace.threads.size()) processes.insert(trace.threads[thread].process); };
    WakeChainWalker walker(trace, &namer);
    for (const SequenceBlame& blame : study.blame.sequences)
        for (const FrameWindow& window : blame.sequence.frames)
        {
            if (lengthOf(window) <= 0 || window.t1 < piece.t0 || window.t0 > piece.t1 || isGap(window.verdict)) continue;
            const WakeChain chain = walker.walk(frameOf(trace, window).thread, window.t0, window.t1);
            for (const ChainHop& hop : chain.hops) add(hop.thread);
            for (const ChainSegment& segment : chain.segments) add(segment.thread), add(segment.occupant);
        }
    std::vector<uint32_t> pids;
    for (uint32_t process : processes) if (process < trace.processes.size()) pids.push_back(trace.processes[process].pid);
    return pids;
}

Explanation explanationOf(const Trace& trace, const GameStudy& study, int64_t presentStart, FrameNamer& namer)
{
    const SlowFrame* slow = findFrame(study, [&](const FrameWindow& w) { return frameOf(trace, w).presentStart == presentStart; }).slow;
    if (!slow) return {};
    Explanation out{ .slow = true, .category = slow->category, .doubts = slow->doubts, .lateMs = trace.ms(slow->excess) };
    if (slow->causes.empty() || slow->category == CauseCategory::Unknown)
    {
        out.text = isMostlyUnexplained(*slow) ? "it is not known" : "several causes, and none of them took most of it";
        return out;
    }
    const FrameCause& cause = slow->causes[0];
    out.what = cause.what;
    out.causeMs = trace.ms(cause.excess);
    if (cause.thread < trace.threads.size()) out.tid = trace.threads[cause.thread].tid;
    if (cause.process < trace.processes.size()) out.pid = trace.processes[cause.process].pid;
    const Presenter presenter = presenterOf(trace, *slow);
    out.text = std::format("{}, {}", causeLabel(cause.category, causeTitle(cause, presenter), culpritText(trace, cause.process, cause.thread, cause.routine, cause.category, namer)), timeText(trace, cause.excess));
    return out;
}

bool sameExplanation(const Explanation& a, const Explanation& b)
{
    const auto close = [](double x, double y) { return std::abs(x - y) <= std::max(0.5, 0.05 * std::max(std::abs(x), std::abs(y))); };
    return a.slow == b.slow && a.category == b.category && a.what == b.what && a.pid == b.pid && a.tid == b.tid && a.doubts == b.doubts && close(a.lateMs, b.lateMs) && close(a.causeMs, b.causeMs);
}

size_t otherSlowFrames(const GameStudy& study, const Moment& moment)
{
    if (!study.hasFrames()) return 0;
    return (size_t)std::ranges::count_if(study.frames().slow, [&](const SlowFrame& s) {
        return s.window.frame != moment.frame && s.window.t0 >= moment.piece.t0 && s.window.t1 <= moment.piece.t1;
    });
}
}
