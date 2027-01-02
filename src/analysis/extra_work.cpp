#include "analysis/extra_work.h"
#include "analysis/formatters.h"
#include "analysis/function_ids.h"
#include "analysis/known_software.h"
#include "analysis/rate_test.h"
#include "analysis/system_series.h"
#include "base/text.h"

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace kprof
{
namespace
{
constexpr size_t kStretches = 40;           // for RateTest. With few frames, each one is a stretch
constexpr double kWorthTelling = 0.3;       // of the extra time
constexpr double kAsGood = 0.7;             // a function explains it as well as its caller if it has this much of the extra time of the caller
constexpr double kPartOf = 0.8;             // of the samples of a function that also have another one further out, for it to be a part of it
constexpr double kEverywhere = 0.95;        // of the time that the thread ran
constexpr double kSampled = 0.5;            // of the time that it ran, to trust the samples
constexpr double kFewExtraSamples = 30;
constexpr size_t kFewestNormal = 8;         // frames that did not run it, to say so
constexpr size_t kMostTold = 3;

// Where a program starts. That it took longer is the same as saying that the thread did.
bool isStart(const std::string& name)
{
    const std::string text = functionText(name);
    return std::ranges::contains(std::array<std::string_view, 4>{ "main", "wmain", "WinMain", "wWinMain" }, std::string_view(text).substr(0, text.find('(')));
}
// Without symbols the name is made up from its address, which still tells one function from another.
bool isFunction(const std::string& name) { const std::string text = functionText(name); return !name.starts_with('?') && !text.empty() && text[0] != '('; }

bool hardlyRuns(double usualMs, double nowMs) { return usualMs < 0.05 * nowMs && usualMs < 0.1; }

struct Window
{
    int64_t t0 = 0, t1 = 0;
    double weight = 1;
    std::vector<WorkSpan> work;             // by time
};

// The samples of the slow frames, or those of the normal ones.
struct Side
{
    std::vector<double> frames;             // in each stretch
    double weight = 0, running = 0;         // of the frames, and the ms that they ran by weight
    double sampled = 0;                     // samples by weight

    struct Taken
    {
        uint32_t sample = 0;
        uint32_t stretch = 0;
        double weight = 1;
        bool inPath = true;                 // the frame was waiting for it
    };
    std::vector<Taken> taken;
};

class Comparison
{
public:
    Comparison(const Trace& trace, FrameNamer& namer) : trace_(trace), namer_(namer), ids_(namer) {}

    Side samplesOf(std::span<const Window> windows, const std::set<uint32_t>& threads) const
    {
        Side side;
        side.frames.assign(std::min(windows.size(), kStretches), 0);
        for (size_t i = 0; i < windows.size(); ++i)
        {
            const Window& window = windows[i];
            const auto stretch = (uint32_t)(i * side.frames.size() / windows.size());
            ++side.frames[stretch];
            side.weight += window.weight;
            for (const WorkSpan& span : window.work) side.running += window.weight * trace_.ms(span.t1 - span.t0);
            size_t next = 0;
            for (auto sample = std::ranges::lower_bound(trace_.samples, window.t0, {}, &Sample::time); sample != trace_.samples.end() && sample->time < window.t1; ++sample)
            {
                while (next < window.work.size() && window.work[next].t1 <= sample->time) ++next;
                if (sample->inInterrupt) continue;
                const bool inPath = next < window.work.size() && window.work[next].t0 <= sample->time && window.work[next].thread == sample->thread;
                if (!inPath && !threads.contains(sample->thread)) continue;
                side.taken.push_back({ (uint32_t)(sample - trace_.samples.begin()), stretch, window.weight, inPath });
                if (inPath) side.sampled += window.weight;
            }
        }
        return side;
    }

    // What a sample was running, innermost first and once each: the functions, and the module at work as one more.
    const std::vector<uint32_t>& running(uint32_t index)
    {
        const Sample& sample = trace_.samples[index];
        const auto [it, added] = known_.try_emplace(std::tuple(sample.ip, sample.kernelStack, sample.userStack));
        std::vector<uint32_t>& list = it->second;
        if (!added) return list;
        bool working = false;
        const auto visit = [&](Frame frame, bool returns) {
            for (uint32_t id : ids_(frame, returns)) if (!std::ranges::contains(list, 2 * id)) list.push_back(2 * id);
            if (working || frameModule(frame) >= trace_.modules.size() || isSystemFunction(namer_.name(frame))) return;
            working = true;
            list.push_back(2 * frameModule(frame) + 1);
        };
        visit(sample.ip, false);
        for (int32_t stack : { sample.kernelStack, sample.userStack })
        {
            if (stack < 0 || (size_t)stack >= trace_.stacks.size()) continue;
            bool called = false;            // every address but the first is where a call will return to
            for (Frame frame : trace_.stacks[(size_t)stack]) visit(frame, std::exchange(called, true));
        }
        return list;
    }
    static bool isModule(uint32_t id) { return id % 2; }
    std::string name(uint32_t id) const { return isModule(id) ? narrow(fileNameOf(trace_.modules[id / 2].path)) : std::string(ids_.name(id / 2)); }

private:
    const Trace& trace_;
    FrameNamer& namer_;
    FunctionIds ids_;
    std::map<std::tuple<Frame, int32_t, int32_t>, std::vector<uint32_t>> known_;
};

struct Counts
{
    std::vector<uint32_t> usual, now;       // samples by stretch
    double usualWeight = 0, nowWeight = 0;
    uint64_t total = 0;
};
using AllCounts = std::unordered_map<uint32_t, Counts>;

AllCounts countAll(Comparison& comparison, const Side& usual, const Side& now, bool onlyInPath)
{
    AllCounts all;
    for (const bool slow : { false, true })
        for (const Side::Taken& taken : (slow ? now : usual).taken)
        {
            if (onlyInPath && !taken.inPath) continue;
            for (uint32_t id : comparison.running(taken.sample))
            {
                Counts& counts = all[id];
                if (counts.usual.empty()) counts.usual.resize(usual.frames.size()), counts.now.resize(now.frames.size());
                ++(slow ? counts.now : counts.usual)[taken.stretch];
                (slow ? counts.nowWeight : counts.usualWeight) += taken.weight;
                ++counts.total;
            }
        }
    return all;
}

// A function or a module that ran for longer, and what runs inside what.
struct Candidate
{
    uint32_t id = 0;
    std::string name;
    double usualMs = 0, nowMs = 0;
    bool eligible = false;                  // a function of a program, whose name says something that the thread does not
    uint32_t seen = 0, working = 0;         // samples in the slow frames, and those where it was the innermost function of a program
    std::vector<uint32_t> within;           // by candidate: samples with that one further out

    double grewMs() const { return nowMs - usualMs; }
    bool isNew() const { return hardlyRuns(usualMs, nowMs); }
};

bool isPartOf(const std::vector<Candidate>& all, size_t inner, size_t outer)
{
    return inner != outer && (double)all[inner].within[outer] >= kPartOf * all[inner].seen && all[inner].within[outer] > all[outer].within[inner];
}

void nest(std::vector<Candidate>& all, Comparison& comparison, const Side& now)
{
    for (Candidate& candidate : all) candidate.within.resize(all.size());
    const auto find = [&](uint32_t id) { const auto at = std::ranges::lower_bound(all, id, {}, &Candidate::id); return at != all.end() && at->id == id ? (size_t)(at - all.begin()) : all.size(); };
    std::unordered_map<uint32_t, bool> ofProgram;
    std::vector<size_t> here;
    for (const Side::Taken& taken : now.taken)
    {
        if (!taken.inPath) continue;
        here.clear();
        bool working = false;
        for (uint32_t id : comparison.running(taken.sample))
        {
            const size_t at = find(id);
            if (at < all.size())
            {
                for (size_t inner : here) ++all[inner].within[at];
                here.push_back(at);
                ++all[at].seen;
            }
            if (working || Comparison::isModule(id)) continue;
            const auto [known, added] = ofProgram.try_emplace(id);
            if (added) { const std::string name = comparison.name(id); known->second = isFunction(name) && !isSystemFunction(name); }
            if (!known->second) continue;
            working = true;
            if (at < all.size()) ++all[at].working;
        }
    }
}

// What is new in these frames says more than a helper that it calls and that others also call in the normal ones.
bool saysMore(const Candidate& outer, const Candidate& inner) { return outer.isNew() && !inner.isNew(); }

// The deepest functions that explain the extra time as well as what calls them, by how much they grew. None is part of another.
std::vector<size_t> choose(const std::vector<Candidate>& all)
{
    std::vector<size_t> chosen;
    for (size_t i = 0; i < all.size(); ++i)
    {
        if (!all[i].eligible) continue;
        double most = all[i].grewMs();
        for (size_t outer = 0; outer < all.size(); ++outer) if (all[outer].eligible && isPartOf(all, i, outer)) most = std::max(most, all[outer].grewMs());
        bool better = false;
        for (size_t inner = 0; inner < all.size() && !better; ++inner) better = all[inner].eligible && isPartOf(all, inner, i) && !saysMore(all[i], all[inner]) && all[inner].grewMs() >= kAsGood * most;
        if (!better) chosen.push_back(i);
    }
    const auto grew = [&](size_t i) { return all[i].grewMs(); };
    std::ranges::stable_sort(chosen, std::ranges::greater{}, grew);
    // Several parts stand for a function if together they explain it as well. Otherwise, it stands for them.
    for (size_t i = 0; i < chosen.size();)
    {
        const size_t whole = chosen[i];
        double explained = 0;
        for (size_t part : chosen)
        {
            const bool deeper = std::ranges::any_of(chosen, [&](size_t between) { return isPartOf(all, part, between) && isPartOf(all, between, whole); });
            if (isPartOf(all, part, whole) && !deeper && !saysMore(all[whole], all[part])) explained += all[part].grewMs();
        }
        if (explained >= kAsGood * all[whole].grewMs()) { chosen.erase(chosen.begin() + (ptrdiff_t)i); continue; }
        std::erase_if(chosen, [&](size_t part) { return isPartOf(all, part, whole); });
        ++i;
    }
    // One that is called from several places can have only a part of its time in each of the others. Who called it says more, if that
    // explains it as well. What is left that was mostly told already is not told again.
    const auto shared = [&](size_t a, size_t b) { return all[a].within[b] + all[b].within[a]; };
    std::erase_if(chosen, [&](size_t helper) {
        double explained = 0;
        for (size_t caller : chosen) if (caller != helper && all[helper].within[caller] * 2 >= all[caller].seen) explained += all[caller].grewMs();
        return explained >= kAsGood * all[helper].grewMs();
    });
    for (size_t i = 1; i < chosen.size();)
    {
        uint32_t told = 0;
        for (size_t j = 0; j < i; ++j) told += shared(chosen[i], chosen[j]);
        if (told * 2 >= all[chosen[i]].seen) chosen.erase(chosen.begin() + (ptrdiff_t)i);
        else ++i;
    }
    // Without a function to name, at least whose code it was. Each sample has a single module at work.
    if (chosen.empty())
    {
        for (size_t i = 0; i < all.size(); ++i) if (Comparison::isModule(all[i].id)) chosen.push_back(i);
        std::ranges::stable_sort(chosen, std::ranges::greater{}, grew);
    }
    if (chosen.size() > kMostTold) chosen.resize(kMostTold);
    return chosen;
}

std::vector<WorkSpan> ofOwners(const Trace& trace, std::span<const WorkSpan> all, std::span<const WorkOwner> owners)
{
    std::vector<WorkSpan> work;
    for (const WorkSpan& span : all) if (std::ranges::contains(owners, WorkOwner{ span.category, trace.processOf(span.thread) })) work.push_back(span);
    return work;
}

std::string msText(double ms) { return std::format("{:.1f} ms", ms); }

double medianOf(std::vector<double>& values)
{
    const auto middle = values.begin() + (ptrdiff_t)(values.size() / 2);
    std::ranges::nth_element(values, middle);
    return *middle;
}
}

ExtraWork findExtraWork(const Trace& trace, const SequenceBlame& blame, std::span<const SlowFrame* const> slow, std::span<const WorkOwner> owners, FrameNamer& namer)
{
    ExtraWork result{ .frames = slow.size() };
    if (slow.empty() || owners.empty() || trace.samples.empty() || trace.mixedIntervals || !trace.interval100ns) return result;

    // Each normal frame weighs as much as the slow ones that were compared with it, so that the usual is that of the moments when
    // those happened and not that of other parts of the game.
    std::vector<Window> nowWindows, usualWindows;
    std::map<uint32_t, double> weights;
    for (const SlowFrame* frame : slow)
    {
        if (frame->comparedWith.empty()) continue;
        nowWindows.push_back({ frame->window.t0, frame->window.t1, 1, ofOwners(trace, workIn(frame->chain), owners) });
        for (uint32_t other : frame->comparedWith) weights[other] += 1.0 / (double)frame->comparedWith.size();
    }
    for (const auto& [frame, weight] : weights)
    {
        const auto normal = std::ranges::lower_bound(blame.normal, frame, {}, &NormalFrame::frame);
        if (normal != blame.normal.end() && normal->frame == frame) usualWindows.push_back({ normal->t0, normal->t1, weight, ofOwners(trace, normal->work, owners) });
    }
    if (nowWindows.empty() || usualWindows.empty()) return result;

    std::set<uint32_t> threads;
    for (const auto* windows : { &nowWindows, &usualWindows })
        for (const Window& window : *windows) for (const WorkSpan& span : window.work) threads.insert(span.thread);
    Comparison comparison(trace, namer);
    const Side usual = comparison.samplesOf(usualWindows, threads), now = comparison.samplesOf(nowWindows, threads);
    const double usualMs = usual.running / usual.weight, nowMs = now.running / now.weight, extraMs = nowMs - usualMs, interval = trace.sampleMs();
    if (extraMs <= 0) return result;
    result.fewSamples = extraMs / interval * (double)nowWindows.size() < kFewExtraSamples;
    if (now.sampled * interval < kSampled * now.running || usual.sampled * interval < kSampled * usual.running) return result;

    // How long they ran is known exactly, so the samples only have to divide that time.
    const double msNow = nowMs / now.sampled, msUsual = usual.sampled > 0 ? usualMs / usual.sampled : interval / usual.weight;
    const AllCounts counts = countAll(comparison, usual, now, true);
    std::vector<uint32_t> tested;
    for (const auto& [id, count] : counts) if (count.total >= RateTest::kFewest) tested.push_back(id);
    std::ranges::sort(tested);
    RateTest test(usual.frames, now.frames);
    test.setQuestions(tested.size());
    // How much a function varies cannot be known from a single frame if the normal ones never ran it. But what that frame did is a
    // fact, and nothing else is said of it: that many samples in it and none in the others are not chance.
    const auto compare = [&](const Counts& count) {
        RateTest::Answer answer = test.compare(count.usual, count.now);
        answer.proven |= nowWindows.size() == 1 && usualWindows.size() >= kFewestNormal && answer.now >= (double)RateTest::kFewest && answer.before == 0;
        return answer;
    };
    std::vector<Candidate> grown;
    for (uint32_t id : tested)
    {
        const Counts& count = counts.at(id);
        Candidate candidate{ .id = id, .usualMs = count.usualWeight * msUsual, .nowMs = count.nowWeight * msNow };
        if (candidate.grewMs() < kWorthTelling * extraMs) continue;
        // The test counts each normal frame once, and the time does it by weight: both have to agree.
        const RateTest::Answer answer = compare(count);
        if (!answer.proven || answer.now <= answer.before || candidate.grewMs() < answer.needed * interval) continue;
        candidate.name = comparison.name(id);
        grown.push_back(std::move(candidate));
    }
    nest(grown, comparison, now);
    for (Candidate& candidate : grown)
    {
        // What is in every sample says nothing that the thread itself does not say, unless the work is its own.
        const bool everywhere = candidate.nowMs >= kEverywhere * nowMs && candidate.usualMs >= kEverywhere * usualMs;
        candidate.eligible = !Comparison::isModule(candidate.id) && isFunction(candidate.name) && !isSystemFunction(candidate.name) && !isStart(candidate.name)
            && (!everywhere || candidate.working * 2 >= candidate.seen);
    }
    const std::vector<size_t> chosen = choose(grown);
    if (chosen.empty()) return result;
    result.fewSamples = false;

    // The thread that presents is in the path whenever it runs, but the others also work while the frame waits for something else.
    const bool alone = std::ranges::all_of(owners, [](const WorkOwner& owner) { return owner.category == CauseCategory::OwnCpu; });
    const AllCounts whole = alone ? AllCounts() : countAll(comparison, usual, now, false);
    test.setQuestions(chosen.size());
    for (size_t i : chosen)
    {
        const Candidate& candidate = grown[i];
        GrownWork work{ .name = candidate.name, .module = Comparison::isModule(candidate.id), .usualMs = candidate.usualMs, .nowMs = candidate.nowMs, .longer = alone };
        if (!alone)
        {
            const Counts& count = whole.at(candidate.id);
            work.longer = compare(count).proven && count.nowWeight * msNow - count.usualWeight * msUsual >= kAsGood * work.grewMs();
        }
        double most = candidate.grewMs() / 2;
        for (size_t inner = 0; !work.module && inner < grown.size(); ++inner)
            if (!Comparison::isModule(grown[inner].id) && isNamed(grown[inner].name) && isSystemFunction(grown[inner].name) && isPartOf(grown, inner, i) && grown[inner].grewMs() >= most)
                most = grown[inner].grewMs(), work.inside = grown[inner].name;
        result.grown.push_back(std::move(work));
    }
    return result;
}

bool GrownWork::isNew() const { return hardlyRuns(usualMs, nowMs); }

std::string extraWorkText(const ExtraWork& work, std::string_view frames)
{
    if (work.grown.empty()) return {};
    const auto nameOf = [](const GrownWork& grown) {
        if (grown.module) return "the code of " + withLabel(grown.name, knownModule(grown.name));
        const std::string function = functionText(grown.name);
        const std::string_view module = moduleOf(grown.name);
        return isNamed(grown.name) ? function : std::format("a function of {} without a known name ({})", module.empty() ? "the program" : module, function);
    };
    const bool longer = std::ranges::all_of(work.grown, &GrownWork::longer);
    std::string text;
    for (size_t i = 0; i < work.grown.size(); ++i)
    {
        const GrownWork& grown = work.grown[i];
        const std::string name = nameOf(grown), more = msText(grown.grewMs());
        const std::string compared = grown.isNew() ? "in normal ones it hardly runs" : std::format("{} instead of {}", msText(grown.nowMs), msText(grown.usualMs));
        text += !i ? "" : i + 1 == work.grown.size() ? ", and " : ", ";
        text += i ? std::format("{} {} more", name, more) : longer ? std::format("{} took {} more than usual", name, more) : std::format("the wait for {} was {} longer than usual", name, more);
        text += std::format(" ({}{})", compared, grown.inside.empty() ? "" : "; most of it was inside " + functionText(grown.inside));
    }
    text = std::format("{}, {}.", frames, text);
    if (!longer) text += " It may not have taken longer itself: in other frames it can run while they wait for something else.";
    return text;
}

std::string slowerProcessorText(const Trace& trace, const SequenceBlame& blame, std::span<const SlowFrame* const> slow, uint32_t thread)
{
    constexpr double kClearlySlower = 0.9;
    constexpr size_t kFewest = 3;           // frames, and also readings, because each one covers many frames
    if (trace.system.speeds.empty() || slow.size() < kFewest) return {};
    std::vector<std::vector<const ProcessorSpeed*>> byCpu(trace.cpus);
    for (const ProcessorSpeed& speed : trace.system.speeds) if (speed.cpu < byCpu.size()) byCpu[speed.cpu].push_back(&speed);
    const auto runs = trace.schedule.ofThread(thread);

    struct Speeds
    {
        std::vector<double> frames;
        std::set<const ProcessorSpeed*> readings;
        bool enough() const { return frames.size() >= kFewest && readings.size() >= kFewest; }
    };
    // In each frame, that of the CPUs where the thread ran.
    const auto add = [&](Speeds& speeds, const FrameWindow& frame) {
        double sum = 0, time = 0;
        for (auto next = std::ranges::partition_point(runs, [&](uint32_t i) { return trace.schedule.runs[i].t1 <= frame.t0; }); next != runs.end() && trace.schedule.runs[*next].t0 < frame.t1; ++next)
        {
            const Run& run = trace.schedule.runs[*next];
            if (run.cpu >= byCpu.size()) continue;
            const int64_t from = std::max(run.t0, frame.t0), to = std::min(run.t1, frame.t1);
            const auto& readings = byCpu[run.cpu];
            const auto after = std::ranges::upper_bound(readings, from, {}, &ProcessorSpeed::t0);
            if (after == readings.begin() || (*std::prev(after))->t1 <= from) continue;
            speeds.readings.insert(*std::prev(after));
            sum += (double)(to - from) * (*std::prev(after))->percent;
            time += (double)(to - from);
        }
        if (time > 0) speeds.frames.push_back(sum / time);
    };
    Speeds here, normal;
    for (const SlowFrame* frame : slow) add(here, frame->window);
    if (!here.enough()) return {};
    for (const FrameWindow& frame : blame.sequence.frames) if (frame.verdict == FrameVerdict::Normal) add(normal, frame);
    if (!normal.enough()) return {};
    const double now = medianOf(here.frames), usual = medianOf(normal.frames);
    if (now > kClearlySlower * usual) return {};
    return std::format("Around these frames the processor was at {}, and around the normal ones at {}.", speedText(trace, (uint64_t)(now + 0.5)), speedText(trace, (uint64_t)(usual + 0.5)));
}
}
