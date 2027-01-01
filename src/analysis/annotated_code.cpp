#include "analysis/annotated_code.h"
#include "analysis/function_costs.h"
#include "base/text.h"

#include <algorithm>
#include <map>
#include <unordered_map>

namespace kprof
{
namespace
{
constexpr size_t kStopCheckEvery = 4096;    // samples between two looks at the stop token

// Counts samples in groups that overlap: each sample counts once in each group.
class Counter
{
public:
    explicit Counter(size_t groups) : costs(groups), last_(groups, UINT32_MAX) {}

    void self(uint32_t group, uint32_t sample) { ++costs[group].self; total(group, sample); }
    void total(uint32_t group, uint32_t sample)
    {
        if (last_[group] == sample) return;
        last_[group] = sample;
        ++costs[group].total;
    }

    std::vector<CodeCost> costs;

private:
    std::vector<uint32_t> last_;            // last sample counted in each group
};

// Walks the addresses of a sample. Many samples share a stack, so what `translate` appends for each
// stack is kept.
template <class Translate> class StackCache
{
public:
    StackCache(const Trace& trace, Translate translate) : trace_(trace), translate_(std::move(translate)) {}

    template <class Visit> void visit(const Sample& sample, Visit visit)
    {
        for (int32_t stack : { sample.kernelStack, sample.userStack })
        {
            if (stack < 0 || (size_t)stack >= trace_.stacks.size()) continue;
            auto [known, added] = found_.try_emplace(stack);
            if (added)
            {
                // Every address but the first is where a call will return to.
                bool called = false;
                for (Frame frame : trace_.stacks[stack]) translate_(frame, std::exchange(called, true), known->second);
                std::ranges::sort(known->second);
                known->second.erase(std::ranges::unique(known->second).begin(), known->second.end());
            }
            for (uint32_t item : known->second) visit(item);
        }
    }

private:
    const Trace& trace_;
    Translate translate_;
    std::unordered_map<int32_t, std::vector<uint32_t>> found_;
};

// Finds the copies of a function by its name.
class CopyFinder
{
public:
    CopyFinder(FrameNamer& namer, CodeProvider& provider, const std::string& function) : namer_(namer), provider_(provider), function_(function) {}

    // Position in copies of the one that holds that address; kNoIndex if it is not the function.
    uint32_t operator()(Frame frame, bool returnAddress)
    {
        auto [known, added] = known_[returnAddress].try_emplace(frame, kNoIndex);
        if (!added) return known->second;
        const bool itself = namer_.name(frame) == function_;
        if (!itself && !std::ranges::contains(namer_.inlined(frame, returnAddress), function_)) return kNoIndex;
        const Frame start = provider_.functionStart(frame);
        auto found = std::ranges::find(copies, start, &CodeCopy::start);
        if (found == copies.end()) found = copies.insert(copies.end(), { start, itself ? std::string() : namer_.name(frame), {} });
        return known->second = (uint32_t)(found - copies.begin());
    }

    std::vector<CodeCopy> copies;

private:
    FrameNamer& namer_;
    CodeProvider& provider_;
    const std::string& function_;
    std::unordered_map<Frame, uint32_t> known_[2];
};

std::vector<CodeCopy> findCopies(const Trace& trace, std::span<const uint32_t> samples, FrameNamer& namer, CodeProvider& provider,
    const std::string& function, std::stop_token stop)
{
    CopyFinder find(namer, provider, function);
    StackCache stacks(trace, [&](Frame frame, bool returnAddress, std::vector<uint32_t>& out) {
        if (uint32_t copy = find(frame, returnAddress); copy != kNoIndex) out.push_back(copy);
    });
    std::vector<uint32_t> last;             // last sample counted in each copy
    for (uint32_t n = 0; n < samples.size(); ++n)
    {
        if (n % kStopCheckEvery == 0 && stop.stop_requested()) return {};
        const Sample& sample = trace.samples[samples[n]];
        auto count = [&](uint32_t copy) {
            if (copy >= last.size()) last.resize(copy + 1, UINT32_MAX);
            if (std::exchange(last[copy], n) != n) ++find.copies[copy].cost.total;
        };
        if (const uint32_t own = find(sample.ip, false); own != kNoIndex)
        {
            ++find.copies[own].cost.self;
            count(own);
        }
        stacks.visit(sample, count);
    }
    // The function may be outside the selection or only in the stacks of waits. Its code can be shown without samples.
    if (find.copies.empty())
    {
        for (const auto& stack : trace.stacks)
        {
            if (stop.stop_requested()) return {};
            bool called = false;
            for (Frame frame : stack) find(frame, std::exchange(called, true));
        }
        for (const Sample& sample : trace.samples) find(sample.ip, false);
        for (const Interrupt& interrupt : trace.interrupts) find(interrupt.routine, false);
    }
    if (find.copies.empty())
        if (auto start = provider.findFunction(function)) find.copies.push_back({ *start, {}, {} });
    std::ranges::stable_sort(find.copies, std::ranges::greater{}, [](const CodeCopy& c) { return std::pair(c.cost.self, c.cost.total); });
    return std::move(find.copies);
}

// Groups the instructions by source line. An instruction belongs to the line it comes from and, if it
// was inlined, to each line it was inlined into.
struct LineGroups
{
    std::vector<LineCost> lines;
    std::vector<std::vector<uint32_t>> ofInstruction;   // the innermost first

    explicit LineGroups(const FunctionCode& code) : ofInstruction(code.instructions.size())
    {
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> known;
        for (size_t i = 0; i < code.instructions.size(); ++i)
            for (uint32_t place = code.instructions[i].place; place < code.places.size();)
            {
                const SourcePlace& p = code.places[place];
                if (p.file != kNoIndex)
                {
                    auto [it, added] = known.try_emplace({ p.file, p.line }, (uint32_t)lines.size());
                    if (added) lines.push_back({ p.file, p.line, {} });
                    ofInstruction[i].push_back(it->second);
                }
                if (p.caller >= place) break;           // a caller comes before what it calls; otherwise this might never end
                place = p.caller;
            }
    }
};
}

uint32_t AnnotatedCode::hottest() const
{
    auto best = std::ranges::max_element(instructions, {}, &CodeCost::self);
    return best == instructions.end() || !best->self ? kNoIndex : (uint32_t)(best - instructions.begin());
}

const LineCost* AnnotatedCode::lineCost(uint32_t file, uint32_t line) const
{
    auto found = std::ranges::lower_bound(lines, std::pair(file, line), {}, [](const LineCost& l) { return std::pair(l.file, l.line); });
    return found != lines.end() && found->file == file && found->line == line ? &*found : nullptr;
}

bool AnnotatedCode::cameFrom(uint32_t instruction, uint32_t inlined) const
{
    for (uint32_t place = code->instructions[instruction].place; place < code->places.size();)
    {
        if (code->places[place].inlined == inlined) return true;
        if (code->places[place].caller >= place) return false;
        place = code->places[place].caller;
    }
    return false;
}

AnnotatedCode annotateCode(const Trace& trace, std::span<const uint32_t> samples, FrameNamer& namer, CodeProvider& provider,
    const std::string& function, std::optional<Frame> copy, std::stop_token stop)
{
    AnnotatedCode out;
    out.samples = samples.size();
    out.copies = findCopies(trace, samples, namer, provider, function, stop);
    if (stop.stop_requested()) return out;
    if (out.copies.empty())
    {
        out.error = "This function was not found in any file of this PC.";
        return out;
    }
    if (copy)
        if (auto wanted = std::ranges::find(out.copies, *copy, &CodeCopy::start); wanted != out.copies.end()) out.copy = (size_t)(wanted - out.copies.begin());
    out.code = provider.code(out.copies[out.copy].start, out.error, stop);
    if (!out.code) return out;

    const FunctionCode& code = *out.code;
    const uint32_t module = frameModule(code.start), count = (uint32_t)code.instructions.size();
    // The last group is the whole function.
    Counter instructions(count + 1);
    LineGroups groups(code);
    Counter lines(groups.lines.size());
    auto indexOf = [&](Frame frame) { return frameModule(frame) == module ? code.indexOf(frameRva(frame)) : kNoIndex; };
    auto addTotals = [&](uint32_t instruction, uint32_t sample) {
        instructions.total(instruction, sample);
        instructions.total(count, sample);
        for (uint32_t line : groups.ofInstruction[instruction]) lines.total(line, sample);
    };
    StackCache stacks(trace, [&](Frame frame, bool returnAddress, std::vector<uint32_t>& out) {
        if (returnAddress && !frameRva(frame)) return;
        if (uint32_t index = indexOf(frame - returnAddress); index != kNoIndex) out.push_back(index);
    });
    for (uint32_t n = 0; n < samples.size(); ++n)
    {
        if (n % kStopCheckEvery == 0 && stop.stop_requested()) return out;
        const Sample& sample = trace.samples[samples[n]];
        if (const uint32_t index = indexOf(sample.ip); index != kNoIndex)
        {
            out.misplaced += code.instructions[index].rva != frameRva(sample.ip);
            instructions.self(index, n);
            instructions.self(count, n);
            if (const auto& own = groups.ofInstruction[index]; !own.empty()) lines.self(own.front(), n);
            addTotals(index, n);
        }
        stacks.visit(sample, [&](uint32_t index) { addTotals(index, n); });
    }
    out.cost = instructions.costs.back();
    instructions.costs.pop_back();
    out.instructions = std::move(instructions.costs);
    for (size_t i = 0; i < groups.lines.size(); ++i)
        if (lines.costs[i].total) out.lines.push_back({ groups.lines[i].file, groups.lines[i].line, lines.costs[i] });
    std::ranges::sort(out.lines, {}, [](const LineCost& l) { return std::pair(l.file, l.line); });
    return out;
}

std::vector<uint32_t> countByInstruction(const FunctionCode& code, std::span<const Frame> addresses)
{
    std::vector<uint32_t> out(code.instructions.size());
    for (Frame frame : addresses)
        if (frameModule(frame) == frameModule(code.start))
            if (const uint32_t index = code.indexOf(frameRva(frame)); index != kNoIndex) ++out[index];
    return out;
}

std::vector<std::string> matchFunctions(const Trace& trace, std::span<const uint32_t> samples, FrameNamer& namer, std::string_view text)
{
    std::vector<FunctionCost> costs = functionCosts(trace, samples, namer);
    std::ranges::stable_sort(costs, std::ranges::greater{}, [](const FunctionCost& f) { return std::pair(f.self, f.total); });
    auto withoutModule = [](std::string_view name) { return name.substr(name.find('!') + 1); };
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
    std::vector<std::string> out;
    for (const FunctionCost& f : costs)
        if (equalsNoCase(f.name, text) || equalsNoCase(withoutModule(f.name), text)) out.push_back(f.name);
    if (!out.empty()) return out;
    for (const FunctionCost& f : costs)
        if (!std::ranges::search(f.name, text, {}, lower, lower).empty()) out.push_back(f.name);
    return out;
}
}
