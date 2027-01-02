#include "analysis/slow_digest.h"
#include "analysis/cause_evidence.h"
#include "analysis/cause_kind.h"
#include "analysis/finding_rules.h"
#include "analysis/known_software.h"
#include "analysis/program_choice.h"
#include "base/text.h"

#include <format>
#include <map>

namespace kprof
{
namespace
{
struct Cause
{
    std::string key, title;
};

std::string moduleOf(const Trace& trace, Frame routine)
{
    const uint32_t module = frameModule(routine);
    return module < trace.modules.size() ? narrow(fileNameOf(trace.modules[module].path)) : std::string();
}

// Like the titles of the findings, but without the number of frames, which depends on the other captures.
Cause describe(const Trace& trace, uint32_t home, FindingKind kind, const CauseTotal& total, bool cached)
{
    const bool known = total.process < trace.processes.size();
    if (known && total.process != home && programKind(trace.processes[total.process].name) == ProgramKind::Profiler)
        return { std::string(findingKey(FindingKind::Profiler)), "Recording itself took the CPU from the game" };
    const std::string base(findingKey(kind));
    auto fixed = [&](const char* title) { return Cause{ base, title }; };
    auto ofProgram = [&](std::string_view before, std::string_view after) {
        const bool namesake = known && home < trace.processes.size() && equalsNoCase(trace.processes[total.process].name, trace.processes[home].name);
        const std::string name = (namesake ? before.empty() ? "Another " : "another " : "") + programName(trace, total.process);
        return Cause{ base + ":" + groupOf(trace, kind, total.process, total.routine, total.what), std::format("{}{}{}", before, name, after) };
    };
    switch (kind)
    {
    case FindingKind::Shaders:           return cached ? Cause{ base + ":loading", "Loading shaders that were already compiled" } : fixed("Compiling shaders");
    case FindingKind::GarbageCollection: return fixed("The game stopped to clean up its memory");
    case FindingKind::MemoryWork:        return fixed("Getting memory from Windows");
    case FindingKind::Overlay:           return fixed("An overlay or a recorder inside the game");
    case FindingKind::SecurityScan:      return fixed("Security software checking the game");
    case FindingKind::OwnWork:           return fixed("The game itself needed more CPU time");
    case FindingKind::OwnThread:
        return total.what == SegmentKind::Timer ? Cause{ base + ":asleep", "The game waited for another of its threads, which was asleep" }
            : total.what == SegmentKind::Ready ? Cause{ base + ":loop", "The game waited for another of its threads, which was waiting in a loop" }
            : Cause{ base + ":busy", "The game waited for another of its threads, which was still working" };
    case FindingKind::OtherProgram:      return ofProgram("The game waited for ", "");
    case FindingKind::BackgroundCpu:     return ofProgram("", " took the CPU from the game");
    case FindingKind::GpuShared:         return ofProgram("The graphics card was busy with ", "");
    case FindingKind::OwnThreadsCpu:     return fixed("The threads of the game got in each other's way");
    case FindingKind::SlowWakeup:        return fixed("The CPU was slow to start working for the game");
    case FindingKind::Driver:
    {
        const std::string module = moduleOf(trace, total.routine);
        if (module.empty()) return { base, "A driver that could not be identified interrupted the game" };
        if (isWindowsKernel(module)) return { base + ":windows", "Windows interrupted the game for work of its own" };
        return { base + ":" + lowerCase(module), std::format("The driver {} interrupted the game", withLabel(module, knownModule(module))) };
    }
    case FindingKind::Disk:              return fixed("Waiting for the disk");
    case FindingKind::PagedMemory:       return fixed("Memory that had to be read back from the disk");
    case FindingKind::GpuWork:           return fixed("The graphics card needed longer");
    case FindingKind::VideoMemoryWait:   return fixed("Waiting for video memory");
    case FindingKind::Sleep:             return fixed("The game slept for too long");
    case FindingKind::MissedRefresh:     return fixed("The frame had to wait for another refresh of the screen");
    case FindingKind::Yielding:          return fixed("The game kept waiting in a loop");
    default:                             return {};
    }
}
}

std::vector<SlowDigest> digestSlowFrames(const Trace& trace, const GameStudy& study, FrameNamer& namer, const std::function<bool(const SlowFrame&)>& wanted)
{
    std::vector<SlowDigest> digests;
    if (!study.hasFrames()) return digests;
    const SequenceBlame& blame = study.frames();
    // As in the findings, each cause is recognized with the evidence of all its frames: a single one may not have enough.
    std::map<CauseId, Cause> causes;
    StackReader reader(trace, namer);
    for (const CauseTotal& total : blame.causes)
    {
        if (!total.leading) continue;
        const auto recognized = evidenceOf(trace, blame, total, reader).recognize();
        const FindingKind own = kindOf(total.category, total.what, isOwnCause(study.process, total.category, total.process, total.thread));
        causes.emplace(idOf(total), describe(trace, study.process, kindOf(recognized, own), total, recognized && recognized->cached));
    }
    const bool sure = trace.nearlyComplete() && !blame.display.rhythmDiffers;
    for (const SlowFrame& slow : blame.slow)
    {
        if (wanted && !wanted(slow)) continue;
        SlowDigest digest{ .pid = trace.processes[study.process].pid, .t0 = slow.window.t0, .t1 = slow.window.t1, .ms = trace.ms(slow.window.t1 - slow.window.t0),
            .usualMs = trace.ms(slow.typical), .detail = mainCauseText(trace, slow, namer) };
        if (slow.category != CauseCategory::Unknown && !slow.causes.empty())
            if (const auto cause = causes.find(idOf(slow.causes[0])); cause != causes.end() && !cause->second.key.empty())
            {
                digest.key = cause->second.key;
                digest.title = cause->second.title;
                digest.group = causeGroup(slow);
                digest.conclusive = sure && slow.conclusive();
            }
        digests.push_back(std::move(digest));
    }
    return digests;
}
}
