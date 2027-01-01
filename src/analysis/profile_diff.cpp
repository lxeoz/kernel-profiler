#include "analysis/profile_diff.h"
#include "analysis/rate_test.h"
#include "base/text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <numeric>
#include <ranges>
#include <set>
#include <unordered_map>

namespace kprof
{
namespace
{
constexpr size_t kStretches = 20;           // parts of each capture, for RateTest
constexpr size_t kFewestFrames = 20;
constexpr double kHasStacks = 0.5;          // without a stack in this share of the samples, the tree means nothing
constexpr double kWorthMention = 0.01;      // of all the time
constexpr double kNearlyGone = 0.1;         // what is left of a call; drawn as one that still runs, it would be too narrow to notice

// ---- What is compared with what

// The frames of the program itself if it is a game, and otherwise those of the game that was running at the same time.
const StackProfile::Drawing* drawingFor(const StackProfile& profile, const ProfileScope& scope)
{
    const StackProfile::Drawing* own = scope.process ? profile.drawingOf(*scope.process) : nullptr;
    if (own && own->couldBeGame) return own;
    return profile.game() ? profile.game() : own;
}

struct FramesUsed { const StackProfile::Drawing* drawing = nullptr; std::span<const TickRange> frames; };

FramesUsed framesUsed(const StackProfile& profile, const ProfileScope& scope)
{
    FramesUsed used{ drawingFor(profile, scope), {} };
    if (!used.drawing) return used;
    const auto& all = used.drawing->frames;
    const auto first = std::ranges::lower_bound(all, scope.range.t0, {}, &TickRange::t0);
    const auto last = std::ranges::upper_bound(all, scope.range.t1, {}, &TickRange::t1);
    if (first < last) used.frames = { first, last };
    return used;
}

size_t samplesOf(const StackProfile& profile, uint32_t process)
{
    return (size_t)std::ranges::count_if(profile.samples, [&](const StackProfile::Sample& s) { return profile.threads[s.thread].process == process; });
}

// The threads of a process with that name, the busiest first.
std::vector<uint32_t> threadsNamed(const StackProfile& profile, uint32_t process, const std::string& name)
{
    std::map<uint32_t, size_t> samples;
    for (uint32_t i = 0; i < profile.threads.size(); ++i)
        if (profile.threads[i].process == process && profile.threads[i].name == name) samples[i];
    for (const StackProfile::Sample& sample : profile.samples)
        if (auto found = samples.find(sample.thread); found != samples.end()) ++found->second;
    std::vector<uint32_t> threads;
    for (const auto& [thread, count] : samples) threads.push_back(thread);
    std::ranges::stable_sort(threads, std::ranges::greater{}, [&](uint32_t t) { return samples[t]; });
    return threads;
}

std::optional<uint32_t> sameProcess(const StackProfile& profile, uint32_t process, const StackProfile& other, std::string& note)
{
    const std::string& name = profile.processes[process].name;
    std::vector<uint32_t> named;
    for (uint32_t i = 0; i < other.processes.size(); ++i)
        if (equalsNoCase(other.processes[i].name, name)) named.push_back(i);
    const StackProfile::Drawing *game = profile.game(), *otherGame = other.game();
    const bool isGame = game && game->process == process;
    if (named.empty())
    {
        if (!isGame || !otherGame) return {};
        note = std::format("There is no {} in the other capture, so its game is used: {}.", name, other.processes[otherGame->process].name);
        return otherGame->process;
    }
    if (named.size() == 1) return named[0];
    // Started again, or several at once: the game is the one that draws, and of the rest, the one that works most.
    if (isGame && otherGame && std::ranges::contains(named, otherGame->process)) return otherGame->process;
    const uint32_t busiest = *std::ranges::max_element(named, {}, [&](uint32_t p) { return samplesOf(other, p); });
    note = std::format("The other capture has {} programs named {}. The one that worked most is used, with PID {}.", named.size(), name, other.processes[busiest].pid);
    return busiest;
}

// ---- Counts

// The samples to compare: which stretch of the capture each one belongs to, and how much there is to count in each stretch.
struct Counted
{
    std::vector<std::pair<uint32_t, uint32_t>> samples;     // node of the tree and stretch
    std::vector<double> exposure;                           // by stretch, as RateTest needs it
    DiffSide side;
};

Counted countSamples(const StackProfile& profile, const ProfileScope& scope, DiffUnit unit)
{
    std::vector<const StackProfile::Sample*> chosen;
    for (const StackProfile::Sample& sample : profile.samples)
    {
        if (sample.time < scope.range.t0 || sample.time >= scope.range.t1 || (scope.cpu && sample.cpu != *scope.cpu)) continue;
        if (scope.thread ? sample.thread != *scope.thread : scope.process && profile.threads[sample.thread].process != *scope.process) continue;
        chosen.push_back(&sample);
    }
    Counted out;
    size_t bare = 0;
    if (unit == DiffUnit::PerFrame)
    {
        const FramesUsed used = framesUsed(profile, scope);
        const size_t frames = used.frames.size(), stretches = std::min(kStretches, frames / 2);
        if (!stretches || profile.msPerSample <= 0) return out;
        out.exposure.resize(stretches);
        const double each = 1 / (profile.msPerSample * used.drawing->presentedPerRendered());
        for (size_t i = 0; i < frames; ++i) out.exposure[i * stretches / frames] += each;
        size_t frame = 0;
        for (const StackProfile::Sample* sample : chosen)
        {
            while (frame < frames && used.frames[frame].t1 <= sample->time) ++frame;
            if (frame == frames) break;
            if (sample->time < used.frames[frame].t0) continue;
            out.samples.emplace_back(sample->node, (uint32_t)(frame * stretches / frames));
            bare += !sample->stack;
        }
        out.side.frames = frames;
    }
    else if (!chosen.empty())
    {
        const size_t stretches = std::clamp<size_t>(chosen.size() / 2, 1, kStretches);
        out.exposure.resize(stretches);
        const int64_t first = chosen.front()->time;
        const double length = (double)chosen.back()->time - (double)first + 1;
        for (const StackProfile::Sample* sample : chosen)
        {
            const size_t stretch = std::min((size_t)(((double)sample->time - (double)first) / length * (double)stretches), stretches - 1);
            out.exposure[stretch] += 1;
            out.samples.emplace_back(sample->node, (uint32_t)stretch);
            bare += !sample->stack;
        }
    }
    out.side.samples = out.samples.size();
    out.side.withoutStack = out.samples.empty() ? 0 : (double)bare / (double)out.samples.size();
    return out;
}

// ---- Functions

struct ModuleNames
{
    std::set<StackProfile::Module> before, now;
    bool nameless = false;          // on one side, no function has a name
    std::string file;
    // A file can have several versions at once, for programs of 32 and 64 bits, and a capture may contain only one of them.
    bool updated() const { return !before.empty() && !now.empty() && std::ranges::none_of(before, [&](const auto& m) { return now.contains(m); }); }
};

bool withoutModuleNames(std::string_view function) { return function == "(symbols not loaded)" || function == "(binary changed or missing)"; }

// Named after its address, which changes every time the program is built.
bool namedByAddress(std::string_view function)
{
    for (std::string_view prefix : { "sub_", "leaf_" })
        if (function.starts_with(prefix) && function.size() > prefix.size() && function.find_first_not_of("0123456789abcdefABCDEF", prefix.size()) == std::string_view::npos) return true;
    return false;
}

struct SplitName { std::string_view module, function; };
SplitName split(std::string_view name)
{
    const size_t at = name.find('!');
    return at == std::string_view::npos ? SplitName{ {}, name } : SplitName{ name.substr(0, at), name.substr(at + 1) };
}

// One number for each function of both sides.
class FunctionMatcher
{
public:
    // Only the counted functions are used: another program can have its own copy of a file, without names.
    FunctionMatcher(const StackProfile& before, const Counted& countedBefore, const StackProfile& now, const Counted& countedNow, ProfileDiff& diff)
        : used_{ usedFunctions(before, countedBefore), usedFunctions(now, countedNow) }, diff_(diff)
    {
        const StackProfile* profiles[] = { &before, &now };
        for (size_t side : { 0, 1 })
        {
            for (const StackProfile::Module& module : profiles[side]->modules)
            {
                ModuleNames& known = modules_[lowerCase(module.file)];
                known.file = module.file;
                (side ? known.now : known.before).insert({ {}, module.timeDateStamp, module.size });
            }
            for (uint32_t function : used_[side])
                if (const SplitName parts = split(profiles[side]->tree.functionName(function)); withoutModuleNames(parts.function)) modules_[lowerCase(parts.module)].nameless = true;
        }
    }

    // By function of that side; kNoIndex for the ones that were not counted.
    std::vector<uint32_t> numbers(const StackProfile& profile, size_t side)
    {
        std::vector<uint32_t> out(profile.tree.functionCount(), kNoIndex);
        for (uint32_t function : used_[side]) out[function] = numberOf(profile.tree.functionName(function));
        return out;
    }

private:
    static std::vector<uint32_t> usedFunctions(const StackProfile& profile, const Counted& counted)
    {
        const std::vector<CallTreeNode>& nodes = profile.tree.nodes();
        std::vector<bool> seen(nodes.size()), used(profile.tree.functionCount());
        seen[0] = true;
        std::vector<uint32_t> out;
        for (const auto& [sampled, stretch] : counted.samples)
            for (uint32_t node = sampled; !seen[node]; node = nodes[node].parent)
            {
                seen[node] = true;
                if (const uint32_t function = nodes[node].function; !used[function]) used[function] = true, out.push_back(function);
            }
        return out;
    }

    uint32_t numberOf(const std::string& name)
    {
        const SplitName parts = split(name);
        const auto module = modules_.find(lowerCase(parts.module));
        if (module == modules_.end()) return add(name, false);
        const ModuleNames& known = module->second;
        // A module that only ran on one side is not compared with anything, so its names can stay.
        const bool both = !known.before.empty() && !known.now.empty();
        std::string_view group;
        if (both && known.nameless) group = "(all its functions together)";
        else if (known.updated() && namedByAddress(parts.function)) group = "(its functions without a name)";
        if (known.updated() && !std::ranges::contains(diff_.updated, known.file)) diff_.updated.push_back(known.file);
        if (group.empty()) return add(known.file + "!" + std::string(parts.function), withoutModuleNames(parts.function));
        if (!std::ranges::contains(diff_.grouped, known.file)) diff_.grouped.push_back(known.file);
        return add(known.file + "!" + std::string(group), true);
    }

    uint32_t add(const std::string& name, bool group)
    {
        auto [known, added] = numbers_.try_emplace(name, (uint32_t)diff_.names.size());
        if (added)
        {
            diff_.names.push_back(name);
            diff_.groups.push_back(group);
        }
        return known->second;
    }

    std::vector<uint32_t> used_[2];
    ProfileDiff& diff_;
    std::map<std::string, ModuleNames> modules_;
    std::unordered_map<std::string, uint32_t> numbers_;
};

// ---- Both trees in one

using Counts = std::array<uint32_t, kStretches>;
void add(Counts& sum, const Counts& more) { for (size_t i = 0; i < kStretches; ++i) sum[i] += more[i]; }

struct Call
{
    uint32_t parent = kNoIndex, function = kNoIndex;
    Counts own[2]{}, total[2]{};            // before and now
    DiffChange ownChange, totalChange;
    bool gone = false;                      // or as good as gone, with everything that it called
    int64_t nowWidth = 0, goneWidth = 0;
};

// Both trees in one. A call always comes after the one that made it; 0 is the root.
class MergedTree
{
public:
    std::vector<Call> calls{ 1 };

    void add(const StackProfile& profile, const std::vector<uint32_t>& numbers, const std::vector<bool>& groups, const Counted& counted, size_t side, bool alone)
    {
        const std::vector<CallTreeNode>& nodes = profile.tree.nodes();
        std::vector<uint32_t> callOf(nodes.size(), kNoIndex);
        callOf[0] = 0;
        std::vector<uint32_t> way;
        for (const auto& [node, stretch] : counted.samples)
        {
            if (callOf[node] == kNoIndex)
            {
                way.clear();
                for (uint32_t i = node; callOf[i] == kNoIndex; i = nodes[i].parent) way.push_back(i);
                for (uint32_t i : way | std::views::reverse)
                {
                    const uint32_t function = numbers[nodes[i].function], parent = callOf[nodes[i].parent];
                    // A group that calls itself stays as one block, because its functions cannot be told apart.
                    callOf[i] = alone ? find(0, function) : groups[function] && calls[parent].function == function ? parent : find(parent, function);
                }
            }
            ++calls[callOf[node]].own[side][stretch];
        }
    }

    void addUp()
    {
        for (Call& call : calls) call.total[0] = call.own[0], call.total[1] = call.own[1];
        for (size_t i = calls.size(); --i > 0;)
            for (size_t side : { 0, 1 }) kprof::add(calls[calls[i].parent].total[side], calls[i].total[side]);
    }

private:
    uint32_t find(uint32_t parent, uint32_t function)
    {
        auto [known, added] = children_.try_emplace((uint64_t)parent << 32 | function, (uint32_t)calls.size());
        if (added) calls.push_back({ .parent = parent, .function = function });
        return known->second;
    }

    std::unordered_map<uint64_t, uint32_t> children_;
};

// ---- What changed

uint64_t sumOf(const Counts& counts) { return std::accumulate(counts.begin(), counts.end(), uint64_t{ 0 }); }

class Judge
{
public:
    Judge(const Counted& before, const Counted& now) : test_(before.exposure, now.exposure), stretches_{ before.exposure.size(), now.exposure.size() } {}

    // Compares many pairs of counts at once. countsOf(i): the counts of question i, before and now.
    template <class CountsOf, class Answer> void ask(size_t questions, CountsOf countsOf, Answer answer)
    {
        size_t open = 0;
        for (size_t i = 0; i < questions; ++i) open += sumOf(countsOf(i)[0]) + sumOf(countsOf(i)[1]) >= RateTest::kFewest;
        test_.setQuestions(open * kRounds);
        for (size_t i = 0; i < questions; ++i)
        {
            const Counts* pair = countsOf(i);
            const RateTest::Answer a = test_.compare(std::span(pair[0]).first(stretches_[0]), std::span(pair[1]).first(stretches_[1]));
            answer(i, DiffChange{ a.before, a.now, a.needed, a.proven });
        }
    }

private:
    static constexpr size_t kRounds = 4;        // ask() is called for calls and functions, each with its own and its total time
    RateTest test_;
    size_t stretches_[2];
};

void judgeCalls(std::vector<Call>& calls, Judge& judge)
{
    judge.ask(calls.size(), [&](size_t i) { return calls[i].total; }, [&](size_t i, DiffChange change) { calls[i].totalChange = change; });
    judge.ask(calls.size(), [&](size_t i) { return calls[i].own; }, [&](size_t i, DiffChange change) { calls[i].ownChange = change; });
    for (size_t i = 1; i < calls.size(); ++i)
    {
        Call& call = calls[i];
        const Call& caller = calls[call.parent];
        const DiffChange& above = caller.totalChange;
        // If the caller is proven to be gone or new, so is everything that it called, however briefly each part ran.
        if (call.parent && above.proven && (!above.now || !above.before))
            for (DiffChange* change : { &call.totalChange, &call.ownChange }) change->proven |= change->before != change->now;
        call.gone = caller.gone || (call.totalChange.proven && call.totalChange.now <= kNearlyGone * call.totalChange.before);
    }
}

void judgeFunctions(const MergedTree& tree, Judge& judge, ProfileDiff& diff)
{
    const std::vector<Call>& calls = tree.calls;
    struct Sums { Counts own[2]{}, total[2]{}; };
    std::vector<Sums> sums(diff.names.size());
    for (size_t i = 1; i < calls.size(); ++i)
    {
        Sums& sum = sums[calls[i].function];
        for (size_t side : { 0, 1 }) add(sum.own[side], calls[i].own[side]);
        // With recursion, only the outermost call counts. Otherwise the same sample would be added more than once.
        bool inside = false;
        for (uint32_t above = calls[i].parent; above && !inside; above = calls[above].parent) inside = calls[above].function == calls[i].function;
        if (!inside)
            for (size_t side : { 0, 1 }) add(sum.total[side], calls[i].total[side]);
    }
    diff.functions.resize(sums.size());
    for (uint32_t i = 0; i < sums.size(); ++i) diff.functions[i].function = i;
    judge.ask(sums.size(), [&](size_t i) { return sums[i].own; }, [&](size_t i, DiffChange change) { diff.functions[i].own = change; });
    judge.ask(sums.size(), [&](size_t i) { return sums[i].total; }, [&](size_t i, DiffChange change) { diff.functions[i].total = change; });
    std::erase_if(diff.functions, [](const DiffFunction& f) { return !f.total.before && !f.total.now; });
    std::ranges::sort(diff.functions, {}, [&](const DiffFunction& f) -> const std::string& { return diff.names[f.function]; });
    std::erase_if(diff.grouped, [&](const std::string& file) {
        return std::ranges::none_of(diff.functions, [&](const DiffFunction& f) {
            return diff.groups[f.function] && split(diff.names[f.function]).module == file && std::max(f.total.before / diff.whole.before, f.total.now / diff.whole.now) >= kWorthMention;
        });
    });
}

// ---- The drawing

// Copies the calls that have a width to a new child of the root, the widest first.
uint32_t appendRegion(ProfileDiff& diff, const std::vector<Call>& calls, const std::vector<std::vector<uint32_t>>& children, uint32_t name, int64_t Call::* width)
{
    struct Pending { uint32_t call, parent; };
    std::vector<Pending> pending{ { 0, 0 } };
    const uint32_t region = (uint32_t)diff.nodes.size();
    std::vector<uint32_t> last(calls.size(), kNoIndex);         // child already placed, by call
    uint32_t lastRegion = kNoIndex;
    if (diff.nodes[0].firstChild != kNoIndex) lastRegion = diff.nodes[0].firstChild;
    while (!pending.empty())
    {
        const auto [index, parent] = pending.back();
        pending.pop_back();
        const Call& call = calls[index];
        const uint32_t node = (uint32_t)diff.nodes.size();
        std::vector<uint32_t> inside;
        int64_t below = 0;
        for (uint32_t child : children[index])
            if (calls[child].*width > 0) inside.push_back(child), below += calls[child].*width;
        diff.nodes.push_back({ .parent = parent, .subtreeEnd = node + 1, .function = index ? call.function : name, .depth = diff.nodes[parent].depth + 1, .self = call.*width - below, .total = call.*width });
        diff.totals.push_back(call.totalChange);
        diff.owns.push_back(call.ownChange);
        diff.onlyContext.push_back(index && width == &Call::goneWidth && !call.gone);
        uint32_t& before = index ? last[call.parent] : lastRegion;
        (before == kNoIndex ? diff.nodes[parent].firstChild : diff.nodes[before].nextSibling) = node;
        before = node;
        std::ranges::sort(inside, [&](uint32_t a, uint32_t b) {
            return calls[a].*width != calls[b].*width ? calls[a].*width < calls[b].*width : diff.names[calls[a].function] > diff.names[calls[b].function];
        });
        for (uint32_t child : inside) pending.push_back({ child, node });
    }
    for (size_t i = diff.nodes.size(); --i > region;) diff.nodes[diff.nodes[i].parent].subtreeEnd = std::max(diff.nodes[diff.nodes[i].parent].subtreeEnd, diff.nodes[i].subtreeEnd);
    diff.nodes[0].subtreeEnd = (uint32_t)diff.nodes.size();
    diff.nodes[0].total += diff.nodes[region].total;
    return region;
}

void arrange(ProfileDiff& diff, std::vector<Call>& calls)
{
    auto widthOf = [](double value) { return (int64_t)std::llround(value * ProfileDiff::kWidth); };
    for (Call& call : calls)
    {
        call.nowWidth = widthOf(call.ownChange.now);
        call.goneWidth = call.gone ? widthOf(call.ownChange.before) : 0;
        if (!call.gone && !call.totalChange.now) diff.goneUnproven += call.ownChange.before;
    }
    std::vector<std::vector<uint32_t>> children(calls.size());
    for (uint32_t i = 1; i < calls.size(); ++i) children[calls[i].parent].push_back(i);
    for (size_t i = calls.size(); --i > 0;)
    {
        calls[calls[i].parent].nowWidth += calls[i].nowWidth;
        calls[calls[i].parent].goneWidth += calls[i].goneWidth;
    }
    diff.nodes.assign(1, CallTreeNode{ .subtreeEnd = 1 });
    diff.totals.assign(1, calls[0].totalChange);
    diff.owns.assign(1, {});
    diff.onlyContext.assign(1, false);
    const uint32_t name = (uint32_t)diff.names.size();
    diff.names.resize(diff.names.size() + 2);
    diff.groups.resize(diff.names.size());
    if (calls[0].nowWidth > 0) diff.nowNode = appendRegion(diff, calls, children, name, &Call::nowWidth);
    if (calls[0].goneWidth > 0) diff.goneNode = appendRegion(diff, calls, children, name + 1, &Call::goneWidth);
}
}

ScopeMatch matchScope(const StackProfile& profile, const ProfileScope& scope, const StackProfile& other)
{
    ScopeMatch match{ .scope = { .cpu = scope.cpu } };
    if (!scope.process && !scope.thread) return match;
    const uint32_t process = scope.thread ? profile.threads[*scope.thread].process : *scope.process;
    const auto found = sameProcess(profile, process, other, match.note);
    if (!found)
    {
        match.problem = std::format("{} is not in the other capture.", profile.processes[process].name);
        return match;
    }
    match.scope.process = found;
    if (!scope.thread) return match;

    const StackProfile::Thread& thread = profile.threads[*scope.thread];
    if (!thread.name.empty())
    {
        const std::vector<uint32_t> same = threadsNamed(profile, process, thread.name), named = threadsNamed(other, *found, thread.name);
        if (named.empty())
        {
            match.problem = std::format("The other capture has no thread named {} in {}.", thread.name, other.processes[*found].name);
            return match;
        }
        // Several threads with one name are paired by how busy they were.
        const size_t rank = (size_t)(std::ranges::find(same, *scope.thread) - same.begin());
        match.scope.thread = named[std::min(rank, named.size() - 1)];
        if (same.size() > 1 || named.size() > 1)
            match.note = std::format("Several threads are named {}. They are paired by how much they worked, so this may not be the same one.", thread.name);
        return match;
    }
    const StackProfile::Drawing *drawing = profile.drawingOf(process), *otherDrawing = other.drawingOf(*found);
    if (drawing && otherDrawing && drawing->thread == *scope.thread)
    {
        match.scope.thread = otherDrawing->thread;
        match.note = "This thread has no name, but it is the one that presents the frames, so it is compared with the one that does in the other capture.";
        return match;
    }
    match.problem = "This thread has no name, and its number is another one each time the program starts, so there is no telling which one it was in the other capture.";
    return match;
}

std::string whyNotPerFrame(const StackProfile& before, const ProfileScope& beforeScope, const StackProfile& now, const ProfileScope& nowScope)
{
    const FramesUsed a = framesUsed(before, beforeScope), b = framesUsed(now, nowScope);
    if (!a.drawing || !b.drawing) return a.drawing || b.drawing ? "One of the captures has no frames of a game to divide by." : "Neither capture has frames of a game to divide by.";
    const bool ownA = beforeScope.process == a.drawing->process, ownB = nowScope.process == b.drawing->process;
    if (ownA != ownB && !equalsNoCase(before.processes[a.drawing->process].name, now.processes[b.drawing->process].name)) return "The frames of the two captures are not from the same program.";
    if (a.frames.size() < kFewestFrames || b.frames.size() < kFewestFrames) return std::format("There are fewer than {} frames in this part of one of the captures.", kFewestFrames);
    if (before.msPerSample <= 0 || now.msPerSample <= 0) return "The sampling rate changed in the middle of one of the captures, so its samples cannot be turned into time.";
    return {};
}

std::vector<uint32_t> changedFunctions(const ProfileDiff& diff, DiffChange DiffFunction::* part)
{
    std::vector<uint32_t> out;
    for (uint32_t i = 0; i < diff.functions.size(); ++i)
        if ((diff.functions[i].*part).proven) out.push_back(i);
    std::ranges::stable_sort(out, std::ranges::greater{}, [&](uint32_t i) {
        const DiffChange& change = diff.functions[i].*part;
        return std::abs(change.difference()) * (part == &DiffFunction::total ? std::abs(change.strength()) : 1);
    });
    return out;
}

ProfileDiff compareProfiles(const StackProfile& before, const ProfileScope& beforeScope, const StackProfile& now, const ProfileScope& nowScope, DiffUnit unit, std::stop_token stop)
{
    ProfileDiff diff{ .unit = unit };
    if (unit == DiffUnit::PerFrame) diff.problem = whyNotPerFrame(before, beforeScope, now, nowScope);
    if (!diff.problem.empty()) return diff;
    const Counted counted[] = { countSamples(before, beforeScope, unit), countSamples(now, nowScope, unit) };
    diff.before = counted[0].side;
    diff.now = counted[1].side;
    if (!diff.before.samples || !diff.now.samples)
    {
        diff.problem = diff.before.samples || diff.now.samples ? "One of the captures has no samples of this: it hardly used the CPU." : "Neither capture has samples of this: it hardly used the CPU.";
        return diff;
    }
    if (stop.stop_requested()) return diff;

    FunctionMatcher matcher(before, counted[0], now, counted[1], diff);
    const std::vector<uint32_t> numbers[] = { matcher.numbers(before, 0), matcher.numbers(now, 1) };
    const bool stacks[] = { diff.before.withoutStack < kHasStacks, diff.now.withoutStack < kHasStacks };
    diff.noStacks = !stacks[0] || !stacks[1];
    MergedTree tree;
    tree.add(before, numbers[0], diff.groups, counted[0], 0, diff.noStacks);
    tree.add(now, numbers[1], diff.groups, counted[1], 1, diff.noStacks);
    tree.addUp();
    if (stop.stop_requested()) return diff;

    Judge judge(counted[0], counted[1]);
    judgeCalls(tree.calls, judge);
    diff.whole = tree.calls[0].totalChange;
    judgeFunctions(tree, judge, diff);
    for (const Call& call : tree.calls) diff.stacks.push_back({ call.parent, call.function, call.ownChange.before, call.ownChange.now });
    if (!stop.stop_requested()) arrange(diff, tree.calls);
    return diff;
}
}
