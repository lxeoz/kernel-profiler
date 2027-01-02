#include "analysis/finding_rules.h"
#include "analysis/culprit_names.h"
#include "analysis/diagnosis_text.h"
#include "analysis/frame_text.h"
#include "analysis/kernel_names.h"
#include "analysis/pc_use.h"
#include "analysis/program_choice.h"
#include "analysis/program_events.h"
#include "analysis/system_notes.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>

// The rules that do not start from the slow frames: the PC, the pace, the screen and the capture itself.
namespace kprof
{
namespace
{
constexpr double kShortSeconds = 10;

std::string threadTitle(const Trace& trace, uint32_t thread)
{
    return thread < trace.threads.size() ? "thread " + threadLabel(trace, thread) : "its main thread";
}

std::string_view screenName(const FrameStats& stats) { return stats.mainScreen ? "The main screen" : "The screen"; }
Evidence framesView(const FindingInput& in) { return { .place = EvidencePlace::Frames, .process = in.study.process }; }

// What part of the CPU time of the game went to writing down its own events, from 0 to 1. Windows does it inside the thread that causes
// each event, so it looks like work of the game. 0 if the functions of the kernel have no names.
double recordingShare(const Trace& trace, uint32_t process, FrameNamer& namer)
{
    std::map<Frame, bool> tracing;
    const auto isTracing = [&](Frame frame) {
        const auto [it, added] = tracing.try_emplace(frame);
        if (added) it->second = namer.name(frame).starts_with("ntoskrnl.exe!Etw");
        return it->second;
    };
    std::map<int32_t, bool> stacks;
    size_t all = 0, recording = 0;
    for (const Sample& sample : trace.samples)
    {
        if (sample.inInterrupt || trace.processOf(sample.thread) != process) continue;
        ++all;
        if (sample.kernelStack < 0 || (size_t)sample.kernelStack >= trace.stacks.size()) continue;
        const auto [it, added] = stacks.try_emplace(sample.kernelStack);
        if (added) it->second = std::ranges::any_of(trace.stacks[(size_t)sample.kernelStack], isTracing);
        recording += it->second;
    }
    return all ? (double)recording / (double)all : 0;
}

bool isComposed(PresentMode mode) { return mode == PresentMode::ComposedFlip || mode == PresentMode::ComposedCopyGpu || mode == PresentMode::ComposedCopyCpu; }
}

void findCaptureLimits(const FindingInput& in, std::vector<Finding>& out)
{
    const Trace& trace = in.trace;
    if (trace.fileEnd != FileEnd::Complete)
        out.push_back({ .kind = FindingKind::LostEvents, .tone = FindingTone::Capture, .title = "The last part of the capture is missing", .cost = "No effect on the game, but nothing here is certain.",
            .evidence = { missingDataText(trace), "The recording may not have ended yet, or the file was not copied whole." } });
    else if (trace.eventsLost || trace.buffersLost)
        out.push_back({ .kind = FindingKind::LostEvents, .tone = FindingTone::Capture, .title = "Part of what happened was not recorded",
            .cost = trace.nearlyComplete() ? "No effect on the game. What is said of one of its slow frames could be wrong." : "No effect on the game, but nothing here is certain.",
            .evidence = { std::format("{} lost while recording, because the PC could not write everything down in time.",
                trace.eventsLost ? countText(trace.eventsLost, "event was", "events were") : countText(trace.buffersLost, "buffer was", "buffers were")),
                "Fewer samples per second, or a faster disk for the captures, leave more room." } });
    if (trace.schedule.runs.empty())
        out.push_back({ .kind = FindingKind::NoThreads, .tone = FindingTone::Capture, .title = "What the threads were doing was not recorded", .cost = "No effect on the game, but the causes of its slow frames cannot be found.",
            .evidence = { "Only \"Everything\" and \"Less detail\" record it." } });
    const GameStudy& study = in.study;
    if (study.process == kNoIndex || !study.hasFrames() || !study.stats.frames || in.series().onDemand) return;
    if (KernelNamesNote note = kernelNamesNote(study.frames()); note.needed())
        out.push_back({ .kind = note.loading() ? FindingKind::LoadingNames : FindingKind::MissingNames, .tone = FindingTone::Capture, .title = std::move(note.title),
            .cost = "No effect on the game. " + note.effect, .evidence = { std::move(note.reason), std::move(note.remedy) } });
    constexpr double kWorthTelling = 0.03;
    if (const double share = recordingShare(trace, study.process, in.namer); share >= kWorthTelling)
        out.push_back({ .kind = FindingKind::RecordingCost, .tone = FindingTone::Capture, .title = std::format("Recording took {} of the CPU time of the game", shareText(share, 1)),
            .cost = in.stats().limit.limit == FrameLimit::Cpu ? "The processor sets the pace of this game, so it had fewer FPS than without recording." : "The game may have had fewer FPS than without recording.",
            .evidence = { in.settingOr("capture_waits") == "on" ? "\"Less detail\" is what takes the least. Turning off \"Where each thread waited\" also helps, but not as much, and the causes are still found."
                : "\"Less detail\" is what takes the least." } });
    if (study.stats.seconds < kShortSeconds)
        out.push_back({ .kind = FindingKind::ShortCapture, .tone = FindingTone::Capture, .title = std::format("Only {:.1f} seconds of the game were recorded", study.stats.seconds),
            .cost = "No effect on the game, but whatever happens now and then may be missing.", .evidence = { "Half a minute of normal play is a good start." } });
}

void findPcEvents(const FindingInput& in, std::vector<Finding>& out)
{
    constexpr size_t kMostTold = 4;
    const Trace& trace = in.trace;
    Finding marked{ .kind = FindingKind::Marked, .show = { .place = EvidencePlace::Timeline, .process = in.study.process } };
    Finding programs{ .kind = FindingKind::ProgramEvent, .confidence = Confidence::Low, .doubt = "It happened at the same time, which does not prove that it was the cause.",
        .show = { .place = EvidencePlace::Timeline, .process = in.study.process } };
    size_t marks = 0, slowMarks = 0, opened = 0;
    std::set<uint32_t> frames;
    for (const PcEvent& event : pcEvents(trace, &in.study.frames()))
    {
        const bool mark = event.kind == PcEventKind::Marked;
        if (mark) ++marks, slowMarks += event.around.slow;
        // Only the programs that came with a slow frame are of interest, and never the game itself.
        else if (!event.around.slow || event.process == in.study.process) continue;
        else ++opened, frames.insert(event.around.frame), programs.processes.push_back(event.process);
        Finding& finding = mark ? marked : programs;
        if (finding.show.frame == kNoIndex && event.around.frame != kNoIndex) finding.show.frame = event.around.frame, finding.show.t0 = event.around.t0, finding.show.t1 = event.around.t1;
        if ((mark ? marks : opened) > kMostTold) continue;
        const std::string near = nearFrameText(trace, event);
        finding.evidence.push_back(std::format("At {:.1f} s: {}{}.", trace.ms(event.time - trace.start) / 1000, pcEventText(trace, event), near.empty() ? "" : ". There was " + near));
    }
    if (marks)
    {
        marked.title = marks == 1 ? "You marked a moment" : std::format("You marked {} moments", marks);
        marked.cost = slowMarks == marks ? "There was a slow frame just before each of them." : slowMarks ? std::format("There was a slow frame just before {} of them.", slowMarks)
            : "No frame was slow just before: what you noticed may be in the screen, the sound or the network, or in how the game itself moves things.";
        if (marks == 1 && slowMarks) marked.cost = "There was a slow frame just before.";
        out.push_back(std::move(marked));
    }
    if (opened)
    {
        programs.title = "Programs opened or closed around slow frames";
        programs.cost = std::format("It coincides with {} of the {}.", frames.size(), countText(in.study.frames().slow.size(), "slow frame", "slow frames"));
        programs.frames = (uint32_t)frames.size();
        if (opened > kMostTold) programs.evidence.push_back(std::format("And {} more.", opened - kMostTold));
        out.push_back(std::move(programs));
    }
}

void findSystemTroubles(const FindingInput& in, std::vector<Finding>& out)
{
    const Trace& trace = in.trace;
    const SequenceBlame& blame = in.study.frames();
    const auto& frames = blame.sequence.frames;
    std::map<SystemTrouble, std::pair<uint32_t, int64_t>> during;       // slow frames, and what they lost
    std::map<SystemTrouble, std::vector<TroubleSpan>> spans;
    for (const TroubleSpan& span : troubleSpans(trace, in.study.process)) spans[span.trouble].push_back(span);
    for (const auto& [trouble, all] : spans)
    {
        auto span = all.begin();
        for (const SlowFrame& slow : blame.slow)
        {
            while (span != all.end() && span->t1 < slow.window.t0) ++span;
            if (span != all.end() && span->t0 <= slow.window.t1) ++during[trouble].first, during[trouble].second += slow.excess;
        }
    }
    for (const SystemNote& note : systemTroubles(trace, in.study.process, frames.front().t0 ? frames.front().t0 : trace.start, frames.back().t1 ? frames.back().t1 : trace.end))
    {
        Finding finding{ .confidence = Confidence::Medium, .evidence = { note.text }, .show = { .place = EvidencePlace::Timeline, .process = in.study.process } };
        switch (note.trouble)
        {
        case SystemTrouble::Memory:
            finding.kind = FindingKind::LowMemory;
            finding.title = "The PC was almost out of memory";
            break;
        case SystemTrouble::VideoMemory:
            finding.kind = FindingKind::VideoMemory;
            finding.title = "The game did not fit in the memory of the graphics card";
            break;
        case SystemTrouble::Heat:
            finding.kind = FindingKind::Heat;
            finding.title = "The processor was slowed down to cool it";
            break;
        case SystemTrouble::Firmware:
            finding.kind = FindingKind::FirmwareLimit;
            finding.title = "The PC was holding the processor back";
            break;
        case SystemTrouble::SlowGpu:
            // The clock of a graphics card changes all the time: it only matters if a frame was slow meanwhile.
            if (!during[note.trouble].first) continue;
            finding.kind = FindingKind::SlowGpu;
            finding.title = "The graphics card was going slower than usual";
            break;
        }
        if (std::ranges::contains(out, finding.kind, &Finding::kind)) continue;
        const auto [slow, lost] = during[note.trouble];
        if (!slow) finding.cost = "No measured effect on the frames.";
        else
        {
            // Nothing links these troubles to a frame except that they happened at the same time.
            finding.cost = std::format("It was so during {} of the {}, which lost {}.", slow, countText(blame.slow.size(), "slow frame", "slow frames"), timeText(trace, lost));
            finding.doubt = "It happened at the same time, which does not prove that it was the cause.";
            finding.confidence = Confidence::Low;
            finding.frames = slow;
        }
        out.push_back(std::move(finding));
    }
}

void findSharedCore(const FindingInput& in, std::vector<Finding>& out)
{
    const ThreadPlacement& placement = in.study.placement;
    constexpr double kOften = 0.3, kSlower = 0.9, kLeastLost = 0.03;
    if (!placement.coresKnown || !placement.running || (double)placement.shared < kOften * (double)placement.running) return;
    const bool own = placement.sharedWith == in.study.process;
    const double lost = placement.sharedSpeed ? (double)placement.shared * (1 - *placement.sharedSpeed) : 0;
    // Processors are made to run two threads of a program side by side, so with its own threads only a measured cost matters.
    const bool measured = placement.sharedSpeed && *placement.sharedSpeed < kSlower && lost >= kLeastLost * (double)placement.running;
    if (!measured && own) return;
    const Trace& trace = in.trace;
    Finding finding{ .kind = FindingKind::SharedCore, .confidence = measured ? Confidence::Medium : Confidence::Low };
    finding.title = std::format("The main thread of the game shared its core {} of the time", shareText((double)placement.shared, (double)placement.running));
    const std::string other = own ? "other threads of the game" : programName(trace, placement.sharedWith);
    finding.evidence.push_back(std::format("Two logical CPUs that are the same core have to split it. While {} was running in one, the other was busy for {}, mostly with {}.",
        threadTitle(trace, in.study.path.mainThread), timeText(trace, placement.shared), other));
    if (measured)
    {
        finding.cost = std::format("About {} of its work was slowed down by it, all in all {}.", shareText((double)placement.shared, (double)placement.running), timeText(trace, (int64_t)lost));
        finding.evidence.push_back(std::format("While sharing it ran {:.0f}% fewer instructions per second than when it had the core for itself.", 100 * (1 - *placement.sharedSpeed)));
        finding.doubt = "It is an estimate: what it does while sharing may not be the same work.";
    }
    else finding.cost = placement.sharedSpeed ? "No measured effect: it ran about as fast as on its own." : "How much it cost was not measured: that takes recording with hardware counters.";
    if (!own && !isWindowsItself(trace, placement.sharedWith)) finding.processes.push_back(placement.sharedWith);
    finding.show = { .place = EvidencePlace::Timeline, .process = in.study.process, .thread = in.study.path.mainThread };
    out.push_back(std::move(finding));
}

void findCpuMoves(const FindingInput& in, std::vector<Finding>& out)
{
    const ThreadPlacement& placement = in.study.placement;
    constexpr double kOftenPerSecond = 1000, kOftenPerFrame = 4;
    if (!in.study.stats.frames || placement.moves < kOftenPerSecond * in.study.stats.seconds || placement.moves < kOftenPerFrame * (double)in.study.stats.frames) return;
    out.push_back({ .kind = FindingKind::CpuMoves, .title = "Windows kept moving the main thread of the game from one CPU to another",
        .cost = "No measured effect on the frames. After each move it runs a little slower until its data is close again.",
        .evidence = { std::format("{} changed CPU {:.0f} times a second, {:.1f} per frame.", threadTitle(in.trace, in.study.path.mainThread), placement.moves / in.study.stats.seconds, (double)placement.moves / (double)in.study.stats.frames) },
        .show = { .place = EvidencePlace::Timeline, .process = in.study.process, .thread = in.study.path.mainThread } });
}

void findFullCpu(const FindingInput& in, std::vector<Finding>& out)
{
    constexpr double kFull = 0.9, kOthers = 0.25, kNamedShare = 0.03;
    const CpuUsage& usage = in.usage;
    int64_t known = usage.idle;
    for (const ProcessUsage& process : usage.processes) known += process.running;
    if (usage.capacity <= 0 || known * 2 < usage.capacity) return;       // what used the CPUs was not recorded
    const double busy = (double)(usage.capacity - usage.idle) / (double)usage.capacity;
    std::map<std::string, std::pair<int64_t, uint32_t>> others;
    int64_t game = 0;
    for (const ProcessUsage& process : usage.processes)
    {
        if (process.process == in.study.process) { game = process.running; continue; }
        auto& [ticks, index] = others[in.trace.processes[process.process].name];
        ticks += process.running;
        index = process.process;
    }
    if (busy < kFull || busy - (double)game / (double)usage.capacity < kOthers) return;
    std::vector<std::pair<std::string, std::pair<int64_t, uint32_t>>> most(others.begin(), others.end());
    std::ranges::stable_sort(most, std::greater{}, [](const auto& entry) { return entry.second.first; });
    Finding finding{ .kind = FindingKind::CpuFull, .title = "Other programs left the CPU of the PC with nothing to spare", .show = { .place = EvidencePlace::Processes } };
    std::string names;
    constexpr size_t kNamed = 3;
    for (size_t i = 0; i < std::min(kNamed, most.size()); ++i)
    {
        const auto& [ticks, index] = most[i].second;
        if ((double)ticks < kNamedShare * (double)usage.capacity) break;
        names += std::format("{}{} {}", names.empty() ? "" : ", ", most[i].first, shareText((double)ticks, (double)usage.capacity));
        finding.processes.push_back(index);
    }
    const bool harmful = std::ranges::contains(out, FindingKind::BackgroundCpu, &Finding::kind);
    int64_t taken = 0;
    for (const CauseTotal& cause : in.study.frames().causes) if (cause.category == CauseCategory::Preempted && cause.process != in.study.process) taken += cause.excess;
    constexpr double kWorthSayingMs = 1;
    finding.cost = harmful ? "What it did to the frames is told by the programs that took the CPU from the game."
        : in.trace.ms(taken) >= kWorthSayingMs ? std::format("Little: the slow frames lost {} while other programs had the CPU of the game.", timeText(in.trace, taken))
        : "No measured effect on the frames: Windows let the game go first.";
    finding.evidence.push_back(std::format("All the CPUs together were busy {:.0f}% of the time, and the game used {}.{}", 100 * busy, shareText((double)game, (double)usage.capacity),
        names.empty() ? "" : " The others: " + names + "."));
    out.push_back(std::move(finding));
}

void findPace(const FindingInput& in, std::vector<Finding>& out)
{
    if (!in.series().limitsKnown) return;
    const FrameStats& stats = in.stats();
    const LimitText text = limitText(stats, in.series());
    const double share = stats.limit.shares[(size_t)stats.limit.limit];
    Finding finding{ .evidence = { text.detail }, .show = framesView(in) };
    // The median, because the slow frames would lower an average.
    const std::string frame = std::format("the usual frame takes {:.1f} ms, which is {:.0f} FPS while nothing goes wrong", stats.time.median, 1000 / std::max(stats.time.median, 0.001));
    finding.cost = std::format("It decides the pace: {}.", frame);
    if (share < 0.75) finding.confidence = Confidence::Medium;
    switch (stats.limit.limit)
    {
    case FrameLimit::Gpu:
        finding.kind = FindingKind::GpuLimit;
        finding.title = "The graphics card sets the pace";
        break;
    case FrameLimit::Cpu:
    {
        finding.kind = FindingKind::CpuLimit;
        finding.title = "The processor sets the pace";
        const FramePath& path = in.study.path;
        if (path.frames && path.mainThread != kNoIndex)
            finding.evidence.push_back(std::format("Most of the wait was for {} of the game: {} of work in every frame.", threadTitle(in.trace, path.mainThread), timeText(in.trace, path.mainWork / path.frames)));
        if (in.settingOr("hvci") == "on")
            finding.evidence.emplace_back("Memory integrity was on. It protects Windows from malicious drivers and makes some of its work slower; this capture cannot tell how much of that reached the game.");
        break;
    }
    case FrameLimit::Limiter:
        finding.kind = FindingKind::Limiter;
        finding.title = "An FPS limit sets the pace";
        if (stats.refreshHz && stats.averageFps < 0.8 * *stats.refreshHz)
            finding.evidence.push_back(std::format("{} could show {:.0f} frames per second.", screenName(stats), *stats.refreshHz));
        break;
    case FrameLimit::Vsync:
        finding.kind = FindingKind::Vsync;
        finding.title = "The refresh of the screen sets the pace (VSync)";
        break;
    default:
        finding.kind = FindingKind::NoSingleLimit;
        finding.title = stats.limit.steadyCpu ? "The processor or an FPS limit sets the pace" : text.title == "Unclear" ? "What sets the pace is not known" : "Nothing alone sets the pace";
        finding.cost = std::format("The pace: {}.", frame);
        finding.confidence = Confidence::Medium;
        break;
    }
    out.push_back(std::move(finding));
}

void findFrameGeneration(const FindingInput& in, std::vector<Finding>& out)
{
    const std::string text = generationText(in.study.generation);
    if (in.study.generation.state != GenerationState::Yes || text.empty()) return;
    out.push_back({ .kind = FindingKind::FrameGeneration, .title = "Frame generation was on", .cost = "The picture moves more smoothly, but the game does not react any faster.", .evidence = { text }, .show = framesView(in) });
}

void findUnevenMotion(const FindingInput& in, std::vector<Finding>& out)
{
    const MotionCheck& motion = in.study.motion;
    if (!motion.uneven) return;
    const Trace& trace = in.trace;
    const auto second = [&](int64_t time) { return trace.ms(time - trace.start) / 1000; };
    Finding finding{ .kind = FindingKind::UnevenMotion, .confidence = in.series().momentsMarked ? Confidence::High : Confidence::Medium, .title = "The motion on the screen was uneven",
        .show = { .place = EvidencePlace::Frames, .process = in.study.process, .frame = motion.worstFrame, .t0 = motion.worstT0, .t1 = motion.worstT1 } };
    finding.cost = std::format("During {:.0f} of {:.0f} s, {} of the frames were seen some {:.0f} ms too soon or too late. What moves looks jerky then, even if the frames per second are steady.",
        motion.unevenSeconds, motion.seconds, shareText((double)motion.jumps, (double)motion.frames), motion.usualMs);
    finding.evidence.push_back(std::format("The time between two frames on the screen was not the time between the moments when the game made them. It was off by {:.1f} ms or more in {} of {} frames, and by up to {:.1f} ms.",
        motion.leastMs, motion.jumps, motion.frames, motion.worstMs));
    std::string worst;
    for (const int64_t time : motion.worstTimes) worst += std::format("{}{:.0f} s", worst.empty() ? "" : ", ", second(time));
    finding.evidence.push_back(std::format("The worst moments: {}.", worst));
    finding.evidence.emplace_back("That happens to one of every ten frames at most when a steady game just has a rate that does not fit in that of the screen. The slow frames are not counted here.");
    if (!in.series().momentsMarked)
        finding.doubt = "The game does not say which moment each frame shows. It was taken to be between the end of the previous Present and its own, and only what does not fit with either is counted.";
    out.push_back(std::move(finding));
}

void findNeverShown(const FindingInput& in, std::vector<Finding>& out)
{
    const FrameStats& stats = in.stats();
    const SeenCheck& check = in.study.seen;
    if (check.seen == Seen::NotKnown || check.seen == Seen::Shown) return;
    Finding finding{ .kind = FindingKind::NeverShown, .show = framesView(in) };
    const std::string never = std::format("{} of {} never got to the screen.", check.lost, countText(check.known, "frame", "frames"));
    const double shownFps = stats.averageFps * (1 - check.share());
    if (check.seen == Seen::Hidden || check.seen == Seen::PartlyHidden)
    {
        const bool allHidden = check.seen == Seen::Hidden;
        finding.title = allHidden ? "The screen did not show the frames of the game" : std::format("The game was not on the screen for {:.1f} s", check.hiddenSeconds);
        finding.cost = allHidden ? "Nothing of what is measured here was seen." : "Those seconds count in all the figures, but nobody saw them.";
        finding.evidence = { never, "That happens when the window is minimized or covered by another one." };
        finding.tone = FindingTone::Capture;
    }
    else if (check.seen == Seen::Surplus)
    {
        finding.title = "The game draws more frames than the screen shows";
        finding.cost = std::format("{} of its frames were never seen. It is not a fault: a newer one was ready, and the screen showed that one instead.", shareText(check.share(), 1));
        finding.evidence.push_back(std::format("It drew {:.0f} per second. {} refreshes {:.0f} times.", stats.averageFps, screenName(stats), *stats.refreshHz));
        finding.evidence.push_back(never);
    }
    else
    {
        // The screen had time to show more of them, so the motion was less even than the frame times say.
        finding.title = std::format("{} of the frames were drawn and never seen", shareText(check.share(), 1));
        finding.cost = "The motion on the screen was less even than the frame times say.";
        finding.confidence = Confidence::Medium;
        finding.evidence.push_back(never);
        if (stats.refreshHz) finding.evidence.push_back(stats.mainScreen
            ? std::format("The main screen refreshes {:.0f} times per second. The game drew {:.0f} and {:.0f} of them were seen: the rest came too close together, or the game was on a slower screen.", *stats.refreshHz, stats.averageFps, shownFps)
            : std::format("The screen refreshes {:.0f} times per second. The game drew {:.0f} and {:.0f} of them were seen: the rest came too close together.", *stats.refreshHz, stats.averageFps, shownFps));
    }
    out.push_back(std::move(finding));
}

void findDisplayPath(const FindingInput& in, std::vector<Finding>& out)
{
    const Trace& trace = in.trace;
    std::vector<double> composed, direct;
    size_t composedFrames = 0, known = 0;
    for (const FrameFacts& frame : in.series().frames)
    {
        const PresentMode mode = trace.graphics.frames[frame.window.frame].mode;
        if (!frame.counts() || mode == PresentMode::Unknown) continue;
        ++known;
        composedFrames += isComposed(mode);
        if (frame.latency >= 0) (isComposed(mode) ? composed : direct).push_back(trace.ms(frame.latency));
    }
    constexpr double kMostly = 0.5;
    constexpr size_t kEnough = 30;
    if (!known || (double)composedFrames < kMostly * (double)known) return;
    Finding finding{ .kind = FindingKind::ThroughDesktop, .title = "The frames go through the Windows desktop before reaching the screen", .show = framesView(in) };
    const Spread late = spreadOf(composed), straight = spreadOf(direct);
    finding.cost = late.count ? std::format("No effect on the pace. Half of the frames took {:.1f} ms or more from their start until they were seen.", late.median) : "No effect on the pace; how much later the frames were seen is not known.";
    finding.evidence.push_back(std::format("{} of the frames were put together with the rest of the desktop, which as a rule shows them one refresh later.", shareText((double)composedFrames, (double)known)));
    if (late.count >= kEnough && straight.count >= kEnough)
        finding.evidence.push_back(std::format("In this capture, those that went straight to the screen took {:.1f} ms to be seen, and these {:.1f}.", straight.median, late.median));
    out.push_back(std::move(finding));
}

void findRefreshRate(const FindingInput& in, std::vector<Finding>& out)
{
    const FrameStats& stats = in.stats();
    constexpr double kMuchFaster = 1.2;
    if (!stats.refreshHz || !stats.fastestHz || *stats.fastestHz < kMuchFaster * *stats.refreshHz) return;
    Finding finding{ .kind = FindingKind::RefreshRate, .title = std::format("{} was at {:.0f} Hz and can do {:.0f}", screenName(stats), *stats.refreshHz, *stats.fastestHz),
        .cost = std::format("No effect on the pace of the game, but no more than {:.0f} frames per second can be seen.", *stats.refreshHz),
        .evidence = { std::format("Windows offers {:.0f} Hz at the same resolution.", *stats.fastestHz) }, .show = framesView(in) };
    if (stats.mainScreen)
    {
        finding.confidence = Confidence::Medium;
        finding.doubt = "This capture only says what the main screen was like. With several, the game may have been on another one.";
    }
    out.push_back(std::move(finding));
}

// Only for a PC with several: the figures depend on which one the game used.
void findGraphicsCard(const FindingInput& in, std::vector<Finding>& out)
{
    const Trace& trace = in.trace;
    if (trace.pc.cards.size() < 2) return;
    const std::vector<CardUse> used = cardsOf(trace, in.study.process);
    std::string others, all;
    for (const GraphicsAdapter& card : trace.pc.cards)
    {
        all += (all.empty() ? "" : ", ") + card.name;
        if (!std::ranges::contains(used, &card, &CardUse::card)) others += (others.empty() ? "" : ", ") + card.name;
    }
    Finding finding{ .kind = FindingKind::GraphicsCard, .show = framesView(in) };
    if (used.empty())
    {
        finding.title = "Which graphics card the game used is not known";
        finding.cost = "Its figures cannot be put down to one of them.";
        finding.evidence.push_back(std::format("The PC has several: {}.", all));
    }
    else if (used.size() == 1)
    {
        finding.title = std::format("The game used this graphics card: {}", used[0].card->name);
        finding.cost = "No effect measured: in one capture there is nothing to compare it with.";
        finding.evidence.push_back(used[0].use.byWork ? std::format("{} of what the graphics cards did for the game was done by this one.", shareText(used[0].use.share, 1))
            : std::string("The game kept its video memory in this one. What each card did for it was not recorded."));
        if (!used[0].use.byWork) finding.confidence = Confidence::Medium;
        if (!others.empty()) finding.evidence.push_back(std::format("The PC also has: {}.", others));
    }
    else
    {
        finding.title = std::format("The game used {} graphics cards", used.size());
        finding.cost = "What one does for the other has to be copied between them. How long that took is not known.";
        for (const CardUse& use : used) finding.evidence.push_back(std::format("{} did {} of the work.", use.card->name, shareText(use.use.share, 1)));
    }
    out.push_back(std::move(finding));
}
}
