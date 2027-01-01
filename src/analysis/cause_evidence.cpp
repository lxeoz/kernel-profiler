#include "analysis/cause_evidence.h"
#include "analysis/diagnosis_text.h"
#include "analysis/file_costs.h"
#include "analysis/formatters.h"
#include "analysis/pipeline_use.h"
#include "base/text.h"

#include <algorithm>
#include <format>

namespace kprof
{
namespace
{
constexpr int64_t kMinSamples = 3;              // fewer prove nothing
constexpr uint32_t kUnknownCode = kNoModule - 1;        // code at work that belongs to none of Trace::modules

// Code that every program goes through, whatever it is doing.
constexpr std::string_view kBasic[] = { "ntoskrnl.exe", "hal.dll", "win32k.sys", "win32kbase.sys", "win32kbase_rs.sys", "win32kfull.sys", "fltmgr.sys",
    "ntdll.dll", "kernel32.dll", "kernelbase.dll", "win32u.dll", "user32.dll", "gdi32.dll", "gdi32full.dll", "ucrtbase.dll", "msvcrt.dll",
    "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll", "wow64.dll", "wow64cpu.dll", "wow64win.dll", "wow64base.dll" };

const Known* knownOwner(const Trace& trace, const SlowFrame& slow, const FrameCause& cause)
{
    if (cause.category == CauseCategory::Interrupt)
    {
        const uint32_t module = frameModule(cause.routine);
        return module < trace.modules.size() ? knownModule(narrow(fileNameOf(trace.modules[module].path))) : nullptr;
    }
    if (cause.thread < trace.threads.size())
        if (const Known* thread = knownThread(trace.threads[cause.thread].name)) return thread;
    const uint32_t home = trace.graphics.frames[slow.window.frame].process;
    return cause.process < trace.processes.size() && cause.process != home ? knownProcess(trace.processes[cause.process].name) : nullptr;
}
}

uint32_t callBehind(const SlowFrame& slow, const FrameCause& cause)
{
    if (cause.segments.empty()) return kNoIndex;
    const ChainSegment& longest = slow.chain.segments[cause.segments[0]];
    if (longest.kind == SegmentKind::FileCall) return longest.call;
    for (uint32_t hop = longest.hop; hop != kNoIndex; hop = slow.chain.hops[hop].parent)
        if (slow.chain.hops[hop].call != kNoIndex) return slow.chain.hops[hop].call;
    return kNoIndex;
}

std::string callTitle(const Trace& trace, uint32_t index)
{
    const FileCall& call = trace.fileCalls[index];
    const std::string file = fileTitle(trace, call.file);
    return std::format("{} {}, which took {}{}", callText(call.kind), file.empty() ? "a file" : file, timeText(trace, call.t1 - call.t0), call.failed ? " and failed" : "");
}

std::string mainCauseText(const Trace& trace, const SlowFrame& slow, FrameNamer& namer)
{
    if (slow.category == CauseCategory::Unknown || slow.causes.empty()) return "Without a known cause";
    const Presenter presenter = presenterOf(trace, slow);
    const FrameCause& cause = slow.causes[0];
    std::string who = culpritShortText(trace, presenter, cause, namer);
    if (who.empty() && (cause.category == CauseCategory::Disk || cause.category == CauseCategory::HardFault)) who = filesText(trace, filesOf(trace, slow.chain, cause.segments));
    return std::string(causeTitle(cause, presenter)) + (who.empty() ? "" : ": " + who);
}

std::string fileName(const Trace& trace, uint32_t file)
{
    if (file >= trace.files.size()) return {};
    const std::string name = narrow(fileNameOf(trace.files[file]));
    return name.empty() ? "the disk itself" : name;
}

std::string fileTitle(const Trace& trace, uint32_t file)
{
    return file < trace.files.size() ? withLabel(fileName(trace, file), knownFile(narrow(trace.files[file]))) : std::string();
}

std::string diskTitle(const Trace& trace, uint32_t disk)
{
    if (disk == kNoIndex) return {};
    const std::string* known = trace.setting("disk_" + std::to_string(disk));
    return known ? *known : "Disk " + std::to_string(disk);
}

std::vector<FileShare> filesOf(const Trace& trace, const WakeChain& chain, std::span<const uint32_t> segments)
{
    std::vector<FileShare> files;
    std::vector<std::pair<bool, uint32_t>> seen;        // one operation can explain several segments
    for (uint32_t i : segments)
    {
        const ChainSegment& segment = chain.segments[i];
        const bool call = segment.kind == SegmentKind::FileCall;
        if (!call && segment.kind != SegmentKind::Disk && segment.kind != SegmentKind::HardFault) continue;
        const uint32_t file = call ? trace.fileCalls[segment.call].file : segment.io < trace.schedule.io.size() ? trace.schedule.io[segment.io].file : kNoIndex;
        auto share = std::ranges::find(files, file, &FileShare::file);
        if (share == files.end()) share = files.insert(share, { .file = file });
        share->ticks += segment.t1 - segment.t0;
        const std::pair operation(call, call ? segment.call : segment.io);
        if (std::ranges::contains(seen, operation)) continue;
        seen.push_back(operation);
        ++share->operations;
    }
    std::ranges::stable_sort(files, std::greater{}, &FileShare::ticks);
    return files;
}

uint64_t memoryAskedFor(const Trace& trace, const WakeChain& chain, std::span<const uint32_t> segments)
{
    std::set<uint32_t> waits;           // a set, because an interrupt can split a wait in two segments
    for (uint32_t i : segments)
        if (chain.segments[i].kind == SegmentKind::VideoMemory) waits.insert(chain.segments[i].memoryWait);
    uint64_t bytes = 0;
    for (uint32_t wait : waits) bytes += trace.graphics.memoryWaits[wait].bytes;
    return bytes;
}

std::string filesText(const Trace& trace, std::span<const FileShare> files)
{
    int64_t total = 0;
    for (const FileShare& share : files) total += share.ticks;
    auto named = std::ranges::find_if(files, [](const FileShare& share) { return share.file != kNoIndex; });
    if (named == files.end()) return {};
    const std::string title = fileTitle(trace, named->file);
    if (files.size() == 1) return title;
    if (named->ticks * 2 > total) return "mostly " + title;
    return std::format("{} and {} other {}", title, files.size() - 1, files.size() == 2 ? "file" : "files");
}

StackReader::StackReader(const Trace& trace, FrameNamer& namer) : trace_(trace), namer_(namer)
{
    for (const Module& module : trace.modules)
    {
        ModuleFacts facts{ .name = narrow(fileNameOf(module.path)) };
        facts.known = knownModule(facts.name);
        facts.functions = hasKnownFunctions(facts.name);
        facts.basic = std::ranges::any_of(kBasic, [&](std::string_view basic) { return equalsNoCase(facts.name, basic); });
        modules_.push_back(std::move(facts));
    }
}

std::vector<StackReader::Hit> StackReader::read(const Sample& sample)
{
    const Stack& kernel = stack(sample.kernelStack);
    const Stack& user = stack(sample.userStack);
    std::vector<Hit> hits = kernel.hits;
    for (const Hit& hit : user.hits) if (!std::ranges::contains(hits, hit.activity, &Hit::activity)) hits.push_back(hit);
    if (sample.kernelStack < 0 && sample.userStack < 0)
    {
        const Stack alone = readFrames({ &sample.ip, 1 });
        hits = alone.hits;
        addHook(hits, alone.working);
    }
    addHook(hits, kernel.working != kNoModule ? kernel.working : user.working);
    return hits;
}

std::vector<StackReader::Hit> StackReader::read(int32_t index)
{
    const Stack& found = stack(index);
    std::vector<Hit> hits = found.hits;
    addHook(hits, found.working);
    return hits;
}

const StackReader::Stack& StackReader::stack(int32_t index)
{
    auto [it, added] = stacks_.try_emplace(index);
    if (added && index >= 0 && (size_t)index < trace_.stacks.size()) it->second = readFrames(trace_.stacks[(size_t)index]);
    return it->second;
}

StackReader::Stack StackReader::readFrames(std::span<const Frame> frames)
{
    Stack result;
    auto add = [&](Activity activity, auto what)
    {
        if (activity != Activity::None && !std::ranges::contains(result.hits, activity, &Hit::activity)) result.hits.push_back({ activity, what() });
    };
    for (Frame frame : frames)
    {
        const uint32_t index = frameModule(frame);
        if (index >= modules_.size())
        {
            // Code generated at run time or of an unknown library. It is the one at work, not what called it.
            if (result.working == kNoModule) result.working = kUnknownCode;
            continue;
        }
        const ModuleFacts& module = modules_[index];
        if (result.working == kNoModule && !module.basic) result.working = index;
        if (module.known && !module.known->hook) add(module.known->activity, [&] { return withLabel(module.name, module.known); });
        if (!module.functions) continue;
        const std::string& name = namer_.name(frame);
        if (const KnownFunction* function = knownFunction(name)) add(function->activity, [&] { return name; });
    }
    return result;
}

void StackReader::addHook(std::vector<Hit>& hits, uint32_t module) const
{
    if (module >= modules_.size()) return;
    const ModuleFacts& facts = modules_[module];
    if (facts.known && facts.known->hook && !std::ranges::contains(hits, facts.known->activity, &Hit::activity))
        hits.push_back({ facts.known->activity, withLabel(facts.name, facts.known) });
}

void CauseEvidence::vote(Ballot& ballot, const std::vector<StackReader::Hit>& hits, int64_t weight)
{
    for (const StackReader::Hit& hit : hits)
    {
        Votes& votes = ballot[hit.activity];
        votes.total += weight;
        votes.byWhat[hit.what] += weight;
    }
}

void CauseEvidence::add(const SlowFrame& slow, const FrameCause& cause)
{
    if (const Known* owner = knownOwner(trace_, slow, cause)) owner_ = owner;
    excess_ += cause.excess;
    if (cause.extraInPipelines > 0)
    {
        inPipelines_ += cause.extraInPipelines;
        pipelines_.insert(cause.pipelines.begin(), cause.pipelines.end());
    }
    for (const FileShare& share : filesOf(trace_, slow.chain, cause.segments))
    {
        FileShare& sum = files_[share.file];
        sum.file = share.file;
        sum.operations += share.operations;
        sum.ticks += share.ticks;
    }

    // If most of the time is what any frame takes, the samples show the usual work rather than the extra.
    const bool telling = cause.excess * 2 >= cause.total;
    for (uint32_t i : causeSamples(trace_, slow, cause))
    {
        ++sampled_;
        if (telling) vote(samples_, reader_.read(trace_.samples[i]), 1);
    }
    for (uint32_t i : cause.segments)
    {
        const ChainSegment& segment = slow.chain.segments[i];
        if (segment.kind == SegmentKind::Running || segment.kind == SegmentKind::Ready || segment.kind == SegmentKind::Interrupt) continue;
        const int64_t length = segment.t1 - segment.t0;
        waited_ += length;
        if (!telling || segment.run >= trace_.schedule.runs.size()) continue;
        std::vector<StackReader::Hit> hits = reader_.read(trace_.schedule.runs[segment.run].stack);
        // Every page fault goes through the memory manager, and the category already tells that.
        std::erase_if(hits, [](const StackReader::Hit& hit) { return hit.activity == Activity::Memory; });
        vote(waits_, hits, length);
    }
}

std::vector<FileShare> CauseEvidence::files() const
{
    std::vector<FileShare> files;
    for (const auto& [file, share] : files_) files.push_back(share);
    std::ranges::sort(files, [](const FileShare& a, const FileShare& b) { return a.ticks != b.ticks ? a.ticks > b.ticks : a.file < b.file; });
    return files;
}

std::optional<std::pair<Activity, std::string>> CauseEvidence::winner(const Ballot& ballot, int64_t total)
{
    const Votes* best = nullptr;
    Activity activity = Activity::None;
    for (const auto& [candidate, votes] : ballot)
    {
        if (votes.total * 2 < total || (best && std::pair(votes.total, activity) <= std::pair(best->total, candidate))) continue;
        best = &votes;
        activity = candidate;
    }
    if (!best) return {};
    auto what = std::ranges::max_element(best->byWhat, [](const auto& a, const auto& b) { return a.second != b.second ? a.second < b.second : a.first > b.first; });
    return std::pair(activity, what->first);
}

std::optional<Recognition> CauseEvidence::creatingPipelines() const
{
    if (!inPipelines_ || inPipelines_ * 2 < excess_) return {};
    const bool cached = std::ranges::all_of(pipelines_, [&](uint32_t i) { return trace_.pipelines.builds[i].fromCache(); });
    const std::string what = creatingText(trace_, pipelines_.size(), cached, inPipelines_, excess_);
    return Recognition{ .activity = Activity::Shaders, .text = cached ? std::format("Loading shaders: {}", what) : std::format("{}: {}", activityTitle(Activity::Shaders), what),
        .direct = true, .cached = cached };
}

std::optional<Recognition> CauseEvidence::recognize() const
{
    if (auto creating = creatingPipelines()) return creating;
    if (owner_ && owner_->activity != Activity::None) return Recognition{ owner_->activity, std::format("{}: {}.", activityTitle(owner_->activity), owner_->label) };
    if (sampled_ >= kMinSamples)
        if (auto found = winner(samples_, sampled_))
            return Recognition{ found->first, std::format("{}: {} of {} CPU readings were inside {}.", activityTitle(found->first),
                samples_.at(found->first).total, sampled_, found->second) };
    if (waited_ > 0)
        if (auto found = winner(waits_, waited_))
            return Recognition{ found->first, std::format("{}: the wait was inside {}.", activityTitle(found->first), found->second) };
    // The file can tell what the work was for even when the code that reads it does not.
    if (auto shares = files(); !shares.empty() && shares[0].file != kNoIndex)
        if (const Known* known = knownFile(narrow(trace_.files[shares[0].file])); known && known->activity != Activity::None && shares[0].ticks * 2 >= waited_)
            return Recognition{ known->activity, std::format("{}: the file is part of the {}.", activityTitle(known->activity), known->label) };
    return {};
}

CauseEvidence evidenceOf(const Trace& trace, const SequenceBlame& blame, const CauseTotal& total, StackReader& reader)
{
    CauseEvidence evidence(trace, reader);
    for (const SlowFrame& slow : blame.slow)
        for (const FrameCause& cause : slow.causes)
            if (!cause.induced && idOf(cause) == idOf(total)) evidence.add(slow, cause);
    return evidence;
}
}
