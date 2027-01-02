#include "cli/frame_report.h"
#include "analysis/cause_evidence.h"
#include "analysis/diagnosis_text.h"
#include "analysis/frame_text.h"
#include "analysis/pc_use.h"
#include "analysis/pipeline_use.h"
#include "analysis/system_notes.h"
#include "base/text.h"
#include "cli/counter_report.h"
#include "cli/printable.h"

#include <algorithm>
#include <cstdio>
#include <format>

namespace kprof::cli
{
namespace
{
std::string culprit(const Trace& trace, const SlowFrame& slow, const FrameCause& cause, FrameNamer& namer)
{
    std::string text = culpritText(trace, cause.process, cause.thread, cause.routine, cause.category, namer);
    if (auto activity = activityText(cause.category, cause.what); !activity.empty()) text += ", " + std::string(activity);
    if (std::string function = hottestFunction(trace, slow, cause, namer); !function.empty() && cause.category != CauseCategory::Interrupt)
        text += ", in " + function;
    return printable(std::move(text));
}

// "; level.pak; Compiling shaders: ...", ready to go after the culprit.
std::string evidenceText(const Trace& trace, const CauseEvidence& evidence)
{
    std::string text = filesText(trace, evidence.files());
    if (!text.empty()) text.insert(0, "; ");
    if (auto recognized = evidence.recognize()) text += "; " + recognized->text.substr(0, recognized->text.size() - 1);
    return printable(std::move(text));
}

void printPeriod(const Trace& trace, const char* what, const Periodicity& period)
{
    if (period.period) printf("  Rhythm: %s every %.0f ms (regularity %.0f%%)\n", what, trace.ms(period.period), 100 * period.regularity);
}

void printFigure(Figure figure, const std::string& value)
{
    printf("  %-16s %s\n", std::string(figureName(figure)).c_str(), value.c_str());
}

void printSpread(Figure figure, const Spread& spread, bool atMost = false)
{
    if (spread.count) printFigure(figure, std::format("{}{:.2f} ms on average, median {:.2f}, 99th percentile {:.2f}", atMost ? "at most " : "", spread.average, spread.median, spread.p99));
}

std::string originKey(FrameOrigin origin)
{
    switch (origin)
    {
    case FrameOrigin::Rendered:      return "rendered";
    case FrameOrigin::Repeated:      return "repeated";
    case FrameOrigin::GeneratedXess: return "xess";
    case FrameOrigin::GeneratedAfmf: return "afmf";
    case FrameOrigin::GeneratedFsr:  return "fsr";
    case FrameOrigin::NotSaid:       break;
    }
    return "";
}

// Empty when it is not known, because a zero would read as a measurement.
std::string optionalMs(const Trace& trace, int64_t ticks) { return ticks < 0 ? "" : std::format("{:.4f}", trace.ms(ticks)); }

std::string figuresOf(const Trace& trace, const FrameFacts* facts, const GameFrame& frame)
{
    const std::string measured = facts ? std::format("{},{},{},{},{}", optionalMs(trace, facts->cpuBusy), optionalMs(trace, facts->gpuBusy), facts->gpuBusy < 0 ? "" : facts->gpuAtMost ? "1" : "0",
        optionalMs(trace, facts->latency), facts->counts() ? limitKey(facts->limit) : "") : ",,,,";
    std::string said = "," + (facts ? optionalMs(trace, facts->input) : std::string());
    for (size_t part = 0; part < (size_t)GamePart::Count; ++part) said += "," + (facts ? optionalMs(trace, facts->parts[part]) : std::string());
    for (GpuTask task : { GpuTask::Main, GpuTask::Compute, GpuTask::Copy }) said += "," + (facts ? optionalMs(trace, facts->gpuTasks[(size_t)task]) : std::string());
    said += "," + (facts ? optionalMs(trace, facts->motionError) : std::string());
    return std::format("{},{},{},{},{}{}", measured, frame.dropped ? "1" : frame.shown ? "0" : "", frame.syncInterval < 0 ? "" : std::to_string(frame.syncInterval), frame.tearing ? 1 : 0, originKey(frame.origin), said);
}
}

void printFrameStats(const Trace& trace, const FrameSeries& series, const FrameGeneration& generation)
{
    const FrameStats stats = frameStats(trace, series);
    if (!stats.frames) return;
    const Process& process = trace.processes[series.process];
    printf("\n== Figures of %s (PID %u): %zu frames in %.1f s ==\n", printable(process.name).c_str(), process.pid, stats.frames, stats.seconds);
    if (series.onDemand) printf("  It only draws when something changes: these figures say nothing about its speed.\n");
    if (const std::string text = generationText(generation); !text.empty()) printf("  %s\n", text.c_str());

    printFigure(Figure::AverageFps, std::format("{:.1f}", stats.averageFps));
    if (stats.low1) printFigure(Figure::Low1, std::format("{:.1f} FPS", *stats.low1));
    if (stats.low01) printFigure(Figure::Low01, std::format("{:.1f} FPS", *stats.low01));
    printf("  %-16s median %.2f ms, 95th percentile %.2f, 99th %.2f, worst %.2f\n", "Frame time", stats.time.median, stats.time.p95, stats.time.p99, stats.time.worst);
    printFigure(Figure::Variation, std::format("{:.2f} ms from one frame to the next", stats.variation));
    for (const SlowShare& slower : stats.slower)
        if (slower.frames) printf("  Below %d FPS     %zu %s, %.1f%% of the time\n", slower.fps, slower.frames, slower.frames == 1 ? "frame" : "frames", 100 * slower.time);
    if (stats.displayKnown) printFigure(Figure::Dropped, std::format("{} of {} frames ({:.1f}%)", stats.dropped, stats.displayKnown, 100 * (double)stats.dropped / (double)stats.displayKnown));
    printSpread(Figure::Cpu, stats.cpu);
    printSpread(Figure::Gpu, stats.gpu, stats.gpuAtMost);
    if (const std::vector<GpuTask> tasks = tasksToTell(stats); !tasks.empty())
    {
        std::string text;
        for (GpuTask task : tasks) text += std::format("{}{} {:.2f} ms", text.empty() ? "" : ", ", taskInSentence(task), stats.gpuTasks[(size_t)task].average);
        printf("  %-16s %s on average%s\n", "  of it", text.c_str(), tasks.size() > 1 ? "; they can overlap" : "");
    }
    printSpread(Figure::Latency, stats.latency);
    printSpread(Figure::Input, stats.input);
    printSpread(Figure::Motion, stats.motion);
    for (size_t part = 0; part < stats.parts.size(); ++part)
        if (const Spread& spread = stats.parts[part]; spread.count)
            printf("  %-16s %s %.2f ms on average, 99th percentile %.2f\n", part ? "" : "The game says", std::string(partName((GamePart)part)).c_str(), spread.average, spread.p99);
    if (const std::string sync = syncText(stats); !sync.empty()) printf("  %-16s %s\n", "Screen", (sync + (!stats.refreshHz ? "" : std::format("; {} at {:.0f} Hz", stats.mainScreen ? "the main one refreshes" : "it refreshes", *stats.refreshHz))).c_str());

    // Only what is known about the game itself. Without the lists of cards and screens, the capture only says which are the first card and the main screen, whatever the game used.
    for (const auto& [key, value] : pcSettings(trace, series.process))
    {
        if (key == "gpu" && !trace.pc.cards.empty()) printf("  %-16s %s\n", "Graphics card", value.c_str());
        if (key == "display" && trace.pc.screens.size() > 1) printf("  %-16s %s\n", "Its screen", value.c_str());
    }

    constexpr size_t kMostModes = 5;
    for (size_t i = 0; i < std::min(stats.modes.size(), kMostModes); ++i)
        printf("  %-16s %s, from second %.2f (%zu frames)\n", i ? "" : "Present mode", std::string(modeText(stats.modes[i].mode)).c_str(), trace.ms(stats.modes[i].t0 - trace.start) / 1000, stats.modes[i].frames);
    if (stats.modes.size() > kMostModes) printf("  %-16s and %zu more changes\n", "", stats.modes.size() - kMostModes);

    const LimitText limit = limitText(stats, series);
    printf("  %-16s %s. %s\n", "What limits it", limit.title.c_str(), limit.detail.c_str());
}

void printFrames(const Trace& trace, const FrameBlame& blame, FrameNamer& namer, size_t rows)
{
    for (const SequenceBlame& s : blame.sequences)
    {
        const Process& process = trace.processes[s.sequence.process];
        int64_t total = 0;
        size_t counted = 0;
        for (const FrameWindow& f : s.sequence.frames)
        {
            // The same frames that the figures count.
            if (f.t1 <= f.t0 || isLeftOut(f.verdict)) continue;
            total += f.t1 - f.t0;
            ++counted;
        }
        printf("\n== Frames of %s (PID %u): %zu, %.2f ms on average, %zu slow ==\n", printable(process.name).c_str(), process.pid,
            counted, counted ? trace.ms(total) / (double)counted : 0, s.slow.size());
        printGameWork(trace, s.sequence.process);
        if (const PipelineTotals totals = pipelineTotals(trace, s); totals.count) printf("  Shaders: %s\n", pipelinesText(trace, totals).c_str());
        if (s.slow.empty()) continue;

        for (const std::string& note : systemNotes(trace, s.sequence.process, trace.start, trace.end)) printf("  Note: %s\n", note.c_str());
        StackReader reader(trace, namer);
        printPeriod(trace, "they repeat", s.period);
        printf("\n  Causes, by excess time\n  %9s %8s %9s  %s\n", "ms", "frames", "worst ms", "cause");
        for (const CauseTotal& c : std::span(s.causes).first(std::min(rows, s.causes.size())))
        {
            std::string who = culpritText(trace, c.process, c.thread, c.routine, c.category, namer);
            if (const std::string split = threadSplitText(trace, asCause(c)); !split.empty()) who += "; by thread: " + split;
            printf("  %9.2f %8u %9.2f  %s%s\n", trace.ms(c.excess), c.frames, trace.ms(c.worst), printable(causeLabel(c.category, causeTitle(asCause(c), presenterOf(trace, s.slow[0])), who)).c_str(), evidenceText(trace, evidenceOf(trace, s, c, reader)).c_str());
        }
        printf("  %9.2f %8s %9s  Unexplained\n", trace.ms(s.unexplained), "", "");
        if (const std::string reason = unexplainedReason(trace, s.slow); !reason.empty()) printf("%32s%s\n", "", printable(reason).c_str());
        printf("  Conclusive diagnosis for %u of %zu\n", s.conclusive, s.slow.size());

        std::vector<const SlowFrame*> worst;
        for (const SlowFrame& slow : s.slow) worst.push_back(&slow);
        std::ranges::stable_sort(worst, std::greater{}, [](const SlowFrame* f) { return f->excess; });
        printf("\n  The worst\n  %9s %9s %9s  %s\n", "second", "ms", "excess", "why");
        for (const SlowFrame* f : std::span(worst).first(std::min(rows, worst.size())))
        {
            printf("  %9.3f %9.2f %9.2f  ", trace.ms(f->window.t0 - trace.start) / 1000, trace.ms(f->window.t1 - f->window.t0), trace.ms(f->excess));
            if (f->category == CauseCategory::Unknown)
            {
                printf("%s", std::string(noCauseTitle(*f)).c_str());
                if (!isMostlyUnexplained(*f) && !f->causes.empty())
                    printf(": %.2f ms not explained, %.2f ms %s", trace.ms(lostTo(*f, f->unexplained)), trace.ms(lostTo(*f, f->causes[0])),
                        printable(causeLabel(f->causes[0].category, causeTitle(f->causes[0], presenterOf(trace, *f)), culpritShortText(trace, presenterOf(trace, *f), f->causes[0], namer))).c_str());
                if (const std::string reason = unexplainedReason(trace, { f, 1 }); !reason.empty()) printf("\n%32s%s", "", printable(reason).c_str());
            }
            else
            {
                const FrameCause& c = f->causes[0];
                CauseEvidence evidence(trace, reader);
                evidence.add(*f, c);
                std::string who = culprit(trace, *f, c, namer);
                if (const std::string split = threadSplitText(trace, c); !split.empty()) who += printable("; by thread: " + split);
                printf("%.2f ms: %s%s", trace.ms(c.excess), causeLabel(c.category, causeTitle(c, presenterOf(trace, *f)), who).c_str(), evidenceText(trace, evidence).c_str());
                if (const uint32_t call = callBehind(*f, c); call != kNoIndex) printf("\n%32sIt was %s", "", printable(callTitle(trace, call)).c_str());
                if (std::string work = workText(trace, c.work); !work.empty()) printf("\n%32s%s", "", work.c_str());
                if (std::string parts = gamePartsText(trace, *f); !parts.empty()) printf("\n%32s%s", "", parts.c_str());
            }
            if (!f->conclusive()) printf(" [inconclusive: %s]", doubtsText(f->doubts).c_str());
            printf("\n");
        }
    }
}

void printPipelineSummary(const Trace& trace, const SequenceBlame& blame)
{
    // If pipelines were not recorded, saying "none" would read as if the game had compiled nothing.
    if (!trace.pipelines.recorded) return;
    printf("\n== Shaders ==\n  %s\n", pipelinesText(trace, pipelineTotals(trace, blame)).c_str());
    if (const std::string missing = missingPipelinesText(trace); !missing.empty()) printf("  %s\n", missing.c_str());
}

Result<void> writeFramesCsv(const std::filesystem::path& file, const Trace& trace, const FrameBlame& blame, std::span<const FrameSeries> series, FrameNamer& namer)
{
    FILE* out = nullptr;
    if (_wfopen_s(&out, file.c_str(), L"wb") != 0 || !out) return fail("Could not write " + narrow(file.wstring()));
    fprintf(out, "frame,pid,swap_chain,present_start_qpc,frame_ms,slow,category,culprit,cause_ms,unexplained_ms,conclusive,file,activity,work,"
        "cpu_ms,gpu_ms,gpu_at_most,latency_ms,limit,dropped,sync_interval,tearing,origin,input_ms,simulation_ms,submit_ms,present_ms,gpu_3d_ms,gpu_compute_ms,gpu_copy_ms,motion_error_ms\r\n");
    StackReader reader(trace, namer);
    for (size_t i = 0; i < blame.sequences.size(); ++i)
    {
        const SequenceBlame& s = blame.sequences[i];
        std::span<const FrameFacts> known;
        if (i < series.size()) known = series[i].frames;
        size_t next = 0;        // slow, known and frames are in the same order
        for (const FrameWindow& f : s.sequence.frames)
        {
            const SlowFrame* slow = next < s.slow.size() && s.slow[next].window.frame == f.frame ? &s.slow[next++] : nullptr;
            fprintf(out, "%u,%u,%llx,%lld,%.4f,%d,", f.frame, trace.processes[s.sequence.process].pid, s.sequence.swapChain,
                trace.graphics.frames[f.frame].presentStart, trace.ms(f.t1 - f.t0), slow != nullptr);
            const FrameFacts* facts = !known.empty() && known.front().window.frame == f.frame ? &known.front() : nullptr;
            if (facts) known = known.subspan(1);
            const std::string figures = figuresOf(trace, facts, trace.graphics.frames[f.frame]);
            if (!slow) { fprintf(out, ",,,,,,,,%s\r\n", figures.c_str()); continue; }
            const FrameCause* cause = slow->causes.empty() ? nullptr : &slow->causes[0];
            // The file that took most of the wait. Only its name, because a full path gives away the name of the user.
            std::string name, activity;
            if (cause)
            {
                CauseEvidence evidence(trace, reader);
                evidence.add(*slow, *cause);
                if (auto files = evidence.files(); !files.empty()) name = fileName(trace, files[0].file);
                else if (const uint32_t call = callBehind(*slow, *cause); call != kNoIndex) name = fileName(trace, trace.fileCalls[call].file);
                if (auto recognized = evidence.recognize()) activity = activityKey(recognized->activity);
            }
            fprintf(out, "%s,%s,%.4f,%.4f,%d,%s,%s,%s,%s\r\n", std::string(causeKey(slow->category)).c_str(),
                quoted(cause ? culprit(trace, *slow, *cause, namer) : "").c_str(), cause ? trace.ms(cause->excess) : 0,
                trace.ms(slow->unexplained.excess), slow->conclusive(), quoted(name).c_str(), activity.c_str(),
                cause ? std::string(workKey(cause->work.cause)).c_str() : "", figures.c_str());
        }
    }
    // Generated frames belong to no sequence, because the game did not make them. They get rows of their own.
    for (uint32_t i = 0; i < trace.graphics.frames.size(); ++i)
    {
        const GameFrame& frame = trace.graphics.frames[i];
        if (isGenerated(frame.origin) && std::ranges::contains(blame.sequences, frame.process, [](const SequenceBlame& s) { return s.sequence.process; }))
            fprintf(out, "%u,%u,%llx,%lld,,0,,,,,,,,,%s\r\n", i, trace.processes[frame.process].pid, frame.swapChain, frame.presentStart, figuresOf(trace, nullptr, frame).c_str());
    }
    bool ok = !ferror(out);
    return fclose(out) == 0 && ok ? Result<void>() : fail("Could not finish writing " + narrow(file.wstring()));
}
}
