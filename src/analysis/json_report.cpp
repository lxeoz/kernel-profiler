#include "analysis/json_report.h"
#include "analysis/cause_evidence.h"
#include "analysis/cause_group.h"
#include "analysis/diagnosis_text.h"
#include "analysis/frame_text.h"
#include "analysis/gpu_clock.h"
#include "analysis/report_names.h"
#include "analysis/thread_use.h"
#include "base/json.h"
#include "base/text.h"
#include "base/version.h"

#include <algorithm>
#include <chrono>
#include <format>

namespace kprof
{
namespace
{
// ---- Keys. Other programs depend on them: new ones can be added, but the existing ones never change

std::string_view fileEndKey(FileEnd end)
{
    switch (end)
    {
    case FileEnd::NeverClosed: return "never_closed";
    case FileEnd::CutShort:    return "cut_short";
    default:                   return "complete";
    }
}

std::string_view confidenceKey(Confidence confidence) { return confidence == Confidence::High ? "high" : confidence == Confidence::Medium ? "medium" : "low"; }

std::string_view modeKey(PresentMode mode)
{
    switch (mode)
    {
    case PresentMode::LegacyFlip:       return "legacy_flip";
    case PresentMode::LegacyCopy:       return "legacy_copy";
    case PresentMode::IndependentFlip:  return "independent_flip";
    case PresentMode::ComposedFlip:     return "composed_flip";
    case PresentMode::ComposedCopyGpu:  return "composed_copy_gpu";
    case PresentMode::ComposedCopyCpu:  return "composed_copy_cpu";
    case PresentMode::HardwareComposed: return "hardware_composed";
    default:                            return "unknown";
    }
}

std::string_view segmentKey(SegmentKind kind)
{
    switch (kind)
    {
    case SegmentKind::Running:   return "running";
    case SegmentKind::Interrupt: return "interrupt";
    case SegmentKind::Ready:     return "ready";
    case SegmentKind::Disk:      return "disk";
    case SegmentKind::HardFault: return "hard_fault";
    case SegmentKind::Gpu:       return "gpu";
    case SegmentKind::FileCall:  return "file_call";
    case SegmentKind::VideoMemory: return "video_memory";
    case SegmentKind::Timer:     return "timer";
    case SegmentKind::Vsync:     return "vsync";
    default:                     return "unknown";
    }
}

std::string_view generationStateKey(GenerationState state)
{
    switch (state)
    {
    case GenerationState::No:       return "no";
    case GenerationState::Possible: return "possible";
    case GenerationState::Yes:      return "yes";
    default:                        return "unknown";
    }
}

std::string_view generationKindKey(GenerationKind kind)
{
    switch (kind)
    {
    case GenerationKind::Xess: return "xess";
    case GenerationKind::Fsr:  return "fsr";
    case GenerationKind::Afmf: return "afmf";
    case GenerationKind::Dlss: return "dlss";
    default:                   return "none";
    }
}

constexpr std::pair<Doubt, std::string_view> kDoubts[] = {
    { kLostEvents, "lost_events" }, { kUnexplained, "unexplained" }, { kFewReferences, "few_references" }, { kNotSeen, "not_seen" }, { kFewSamples, "few_samples" } };
constexpr std::string_view kParts[] = { "simulation", "submit", "present" };
constexpr std::string_view kTasks[] = { "main", "compute", "copy", "video", "other" };
static_assert(std::size(kParts) == (size_t)GamePart::Count && std::size(kTasks) == (size_t)GpuTask::Count);

class JsonReport
{
public:
    JsonReport(const Trace& trace, const CpuUsage& usage, const GameStudy& study, const Findings& findings, FrameNamer& namer, const JsonReportOptions& options, std::stop_token stop)
        : trace_(trace), study_(study), findings_(findings), namer_(namer), options_(options), stop_(stop),
          names_(trace, { options.privateWords, options.programs == NamedPrograms::All, programsToName(options.programs, trace, usage, study, findings) }) {}

    std::string write()
    {
        json_.beginObject();
        json_.field("format", kJsonReportFormat);
        json_.field("version", kJsonReportVersion);
        json_.field("generator", "Kernel-Profiler");
        json_.field("generator_version", kProgramVersion);
        addCapture();
        addProgram();
        addFindings();
        addFigures();
        addLimit();
        addSlowFrames();
        addThreads();
        addSettings();
        json_.endObject();
        return stop_.stop_requested() ? std::string() : json_.take();
    }

private:
    // Every text that comes from the capture must go through here. An empty one is written as null.
    void text(std::string_view name, std::string_view value)
    {
        if (value.empty()) json_.null(name);
        else json_.field(name, names_.clean(value));
    }
    void texts(std::string_view name, const std::vector<std::string>& values)
    {
        json_.beginArray(name);
        for (const std::string& value : values) text({}, value);
        json_.endArray();
    }
    void ms(std::string_view name, int64_t ticks) { json_.field(name, trace_.ms(ticks)); }
    void second(std::string_view name, int64_t time) { json_.field(name, trace_.ms(time - trace_.start) / 1000); }
    void percent(std::string_view name, double share) { json_.field(name, 100 * share); }
    template <class Value> void known(std::string_view name, bool isKnown, Value value)
    {
        if (isKnown) json_.field(name, value);
        else json_.null(name);
    }

    void addCapture()
    {
        json_.beginObject("capture");
        // Only the day, as in the page.
        known("day_utc", trace_.startedAt > 0, std::format("{:%F}", std::chrono::floor<std::chrono::days>(std::chrono::sys_time<std::chrono::milliseconds>(std::chrono::milliseconds(trace_.startedAt)))));
        json_.field("seconds", trace_.seconds());
        json_.field("logical_cpus", trace_.cpus);
        json_.field("complete", trace_.complete());
        json_.field("events_lost", trace_.eventsLost);
        json_.field("buffers_lost", trace_.buffersLost);
        json_.field("file_end", fileEndKey(trace_.fileEnd));
        text("what_is_missing", missingDataText(trace_));
        json_.endObject();
    }

    void addProgram()
    {
        text("program", study_.process == kNoIndex ? std::string() : names_.program(study_.process));
        text("why_no_program", study_.process == kNoIndex ? study_.noGame : std::string());
        text("other_programs_that_drew", study_.notCounted);
        json_.field("programs_named", options_.programs == NamedPrograms::All ? "all" : options_.programs == NamedPrograms::OnlyGame ? "game" : "relevant");
        json_.field("programs_not_named", names_.unnamed());
    }

    void addFindings()
    {
        json_.beginObject("findings");
        text("title", findings_.title);
        text("summary", findings_.summary);
        json_.beginArray("list");
        for (const Finding& finding : findings_.list)
        {
            json_.beginObject();
            json_.field("key", findingKey(finding.kind));
            json_.field("tone", toneKey(finding.tone));
            json_.field("confidence", confidenceKey(finding.confidence));
            text("title", finding.title);
            text("cost", finding.cost);
            texts("evidence", finding.evidence);
            text("doubt", finding.doubt);
            const bool hurts = finding.tone == FindingTone::Hurts;      // the others have no measured cost
            known("lost_ms", hurts, finding.lostMs);
            known("slow_frames", hurts, finding.frames);
            known("cause_group", finding.cause.has_value(), causeGroupKey(finding.cause.value_or(CauseGroup::Unknown)));
            json_.beginArray("other_programs");
            std::vector<std::string> others;        // without repeating the name that several of them share
            for (uint32_t process : finding.processes)
                if (const std::string name = names_.program(process); !std::ranges::contains(others, name)) others.push_back(name);
            for (const std::string& name : others) json_.field({}, name);
            json_.endArray();
            json_.endObject();
        }
        json_.endArray();
        json_.endObject();
    }

    void spread(std::string_view name, const Spread& spread)
    {
        if (!spread.count) return json_.null(name);
        json_.beginObject(name);
        json_.field("frames", spread.count);
        json_.field("average", spread.average);
        json_.field("median", spread.median);
        json_.field("percentile_95", spread.p95);
        json_.field("percentile_99", spread.p99);
        json_.field("worst", spread.worst);
        json_.endObject();
    }
    template <size_t Count> void spreads(std::string_view name, const std::array<Spread, Count>& values, const std::string_view (&keys)[Count])
    {
        json_.beginObject(name);
        for (size_t i = 0; i < Count; ++i) spread(keys[i], values[i]);
        json_.endObject();
    }

    bool hasFigures() const { return study_.hasFrames() && study_.stats.frames; }

    void addFigures()
    {
        if (!hasFigures()) return json_.null("figures");
        const FrameStats& stats = study_.stats;
        json_.beginObject("figures");
        json_.field("frames", stats.frames);
        json_.field("seconds", stats.seconds);
        json_.field("pauses", stats.gaps);
        json_.field("frames_while_not_in_front", stats.away);
        json_.field("only_draws_on_change", study_.series[study_.main].onDemand);
        json_.field("average_fps", stats.averageFps);
        json_.field("low_1_percent_fps", stats.low1);
        json_.field("low_01_percent_fps", stats.low01);
        spread("frame_time_ms", stats.time);
        json_.field("variation_ms", stats.variation);
        json_.beginArray("below_fps");
        for (const SlowShare& slower : stats.slower)
        {
            json_.beginObject();
            json_.field("fps", slower.fps);
            json_.field("frames", slower.frames);
            percent("time_percent", slower.time);
            json_.endObject();
        }
        json_.endArray();
        spread("cpu_busy_ms", stats.cpu);
        spread("gpu_busy_ms", stats.gpu);
        known("gpu_busy_is_at_most", stats.gpu.count > 0, stats.gpuAtMost);
        spreads("gpu_work_ms", stats.gpuTasks, kTasks);
        spread("latency_ms", stats.latency);
        spread("input_latency_ms", stats.input);
        spread("motion_error_ms", stats.motion);
        spreads("game_steps_ms", stats.parts, kParts);
        addScreen(stats);
        addGeneration();
        const std::vector<GpuCard> cards = gpuCards(trace_);
        const GpuCard* card = cardOf(trace_, cards, study_.process);
        json_.field("gpu_clock_while_busy_mhz", card ? card->usual : std::nullopt);
        json_.endObject();
    }

    void addScreen(const FrameStats& stats)
    {
        json_.beginObject("screen");
        json_.field("refresh_hz", stats.refreshHz);
        known("refresh_is_of_the_main_screen", stats.refreshHz.has_value(), stats.mainScreen);     // and not necessarily of the game's
        json_.field("frames_known", stats.displayKnown);
        known("frames_never_shown", stats.displayKnown > 0, stats.dropped);
        json_.field("sync_known_frames", stats.syncKnown);
        known("frames_that_wait_for_refresh", stats.syncKnown > 0, stats.synced);
        json_.field("frames_that_can_tear", stats.tearing);
        json_.beginArray("present_modes");
        for (const ModeStretch& stretch : stats.modes)
        {
            json_.beginObject();
            json_.field("key", modeKey(stretch.mode));
            second("from_s", stretch.t0);
            second("to_s", stretch.t1);
            json_.field("frames", stretch.frames);
            json_.endObject();
        }
        json_.endArray();
        json_.endObject();
    }

    void addGeneration()
    {
        const FrameGeneration& generation = study_.generation;
        json_.beginObject("frame_generation");
        json_.field("on", generationStateKey(generation.state));
        json_.field("kind", generationKindKey(generation.kind));
        // Unless it is known whether generation was on, neither is how many frames the game rendered.
        known("rendered_frames", generation.rendered && (generation.state == GenerationState::Yes || generation.state == GenerationState::No), generation.rendered);
        known("presented_frames", generation.presented > 0, generation.presented);
        text("text", generationText(generation));
        json_.endObject();
    }

    void addLimit()
    {
        if (!hasFigures() || !study_.series[study_.main].limitsKnown) return json_.null("limit");
        const FrameStats& stats = study_.stats;
        const LimitText limit = limitText(stats, study_.series[study_.main]);
        json_.beginObject("limit");
        json_.field("key", limitKey(stats.limit.limit));
        text("title", limit.title);
        text("detail", limit.detail);
        json_.beginObject("time_percent");
        for (size_t i = 0; i < stats.limit.shares.size(); ++i) percent(limitKey((FrameLimit)i), stats.limit.shares[i]);
        json_.endObject();
        json_.endObject();
    }

    // Who is behind a cause. The thread of a program that is not named is left out, because it could reveal the program.
    void culprit(CauseCategory category, SegmentKind what, uint32_t process, uint32_t thread, Frame routine)
    {
        json_.field("key", causeKey(category));
        json_.field("doing", segmentKey(what));
        json_.field("group", causeGroupKey(causeGroup(category, what)));
        const bool driver = category == CauseCategory::Interrupt;
        text("program", driver || process == kNoIndex ? std::string() : names_.program(process));
        if (!driver && process < trace_.processes.size() && names_.named(process) && !trace_.processes[process].services.empty()) texts("services", trace_.processes[process].services);
        text("thread", !driver && thread < trace_.threads.size() && isNamed(thread) ? trace_.threads[thread].name : std::string());
        const uint32_t module = driver ? frameModule(routine) : kNoModule;
        text("driver", module < trace_.modules.size() ? narrow(fileNameOf(trace_.modules[module].path)) : std::string());
        text("routine", driver && routine ? namer_.name(routine) : std::string());
    }

    // What part of the cause is due to each thread, largest first. Empty for a driver.
    void threads(const std::vector<ThreadShare>& shares)
    {
        constexpr double kWorthListing = 0.01;
        double all = 0;
        for (const ThreadShare& share : shares) all += (double)share.ticks;
        json_.beginArray("threads");
        for (const ThreadShare& share : shares)
        {
            if ((double)share.ticks < kWorthListing * all) break;
            json_.beginObject();
            text("thread", share.thread < trace_.threads.size() && isNamed(share.thread) ? trace_.threads[share.thread].name : std::string());
            percent("share_percent", (double)share.ticks / all);
            json_.endObject();
        }
        json_.endArray();
    }

    void addSlowFrames()
    {
        if (!study_.hasFrames()) return json_.null("slow_frames");
        const SequenceBlame& blame = study_.frames();
        json_.beginObject("slow_frames");
        json_.field("count", blame.slow.size());
        json_.field("rule", std::format("A frame is slow if it took {}.", slowRuleText()));
        json_.field("conclusive_frames", blame.conclusive);
        if (!blame.slow.empty())
        {
            const StutterVerdict verdict = stutterVerdict(trace_, blame, namer_, study_.seen, findings_.list);
            text("title", verdict.title);
            text("summary", verdict.summary);
            text("confidence", verdict.confidence);
            texts("notes", verdict.notes);
        }
        json_.beginArray("causes");
        for (const CauseTotal& cause : blame.causes)
        {
            json_.beginObject();
            culprit(cause.category, cause.what, cause.process, cause.thread, cause.routine);
            threads(cause.threads);
            ms("lost_ms", cause.excess);
            ms("worst_ms", cause.worst);
            json_.field("frames", cause.frames);
            json_.field("frames_it_leads", cause.leading);
            json_.field("creating_pipelines", cause.creatingPipelines);     // the same cause can appear twice, with and without it
            known("repeats_every_ms", cause.period.period > 0, trace_.ms(cause.period.period));
            json_.endObject();
        }
        json_.endArray();
        ms("unexplained_ms", blame.unexplained);
        text("unexplained_why", unexplainedReason(trace_, blame.slow));
        json_.beginArray("list");
        for (const SlowFrame& slow : blame.slow)
        {
            if (stop_.stop_requested()) break;
            addSlowFrame(slow);
        }
        json_.endArray();
        json_.endObject();
    }

    void addSlowFrame(const SlowFrame& slow)
    {
        json_.beginObject();
        json_.field("frame", slow.window.frame);        // as in the CSV of "kprof frames"
        second("at_s", slow.window.t0);
        ms("took_ms", slow.window.t1 - slow.window.t0);
        ms("usual_ms", slow.typical);
        ms("excess_ms", slow.excess);
        ms("unexplained_ms", slow.unexplained.excess);
        text("unexplained_why", unexplainedReason(trace_, { &slow, 1 }));
        text("why", mainCauseText(trace_, slow, namer_));
        json_.field("group", causeGroupKey(causeGroup(slow)));
        json_.field("conclusive", slow.conclusive());
        json_.beginArray("doubts");
        for (const auto& [doubt, key] : kDoubts) if (slow.doubts & doubt) json_.field({}, key);
        json_.endArray();
        json_.beginArray("causes");
        for (const FrameCause& cause : slow.causes)
        {
            json_.beginObject();
            culprit(cause.category, cause.what, cause.process, cause.thread, cause.routine);
            threads(cause.threads);
            ms("excess_ms", cause.excess);
            ms("took_ms", cause.total);
            ms("usual_ms", cause.typical);
            json_.field("only_a_consequence", cause.induced);
            json_.field("creating_pipelines", cause.creatingPipelines);
            if (cause.extraInPipelines > 0) ms("creating_pipelines_ms", cause.extraInPipelines);
            json_.endObject();
        }
        json_.endArray();
        addChain(slow);
        json_.endObject();
    }

    bool isNamed(uint32_t thread) const { return thread >= trace_.threads.size() || names_.named(trace_.threads[thread].process); }

    // Whether the text of a step would reveal a program that is not named, by the functions where it waited or its files.
    bool givesAway(const StoryStep& step) const
    {
        const auto& io = trace_.schedule.io;
        return (!isNamed(step.thread) && (step.kind == SegmentKind::FileCall || !step.waitedIn.empty() || !step.files.empty())) || (step.io < io.size() && !isNamed(io[step.io].thread));
    }

    // The steps from the frame to its main cause, or to the unexplained part if that is most of it. A step can be split
    // in pieces, so its text and not its ends says how long it lasted.
    void addChain(const SlowFrame& slow)
    {
        const bool explained = !slow.causes.empty() && slow.category != CauseCategory::Unknown;
        const FrameStory story = frameStory(trace_, slow, namer_);
        json_.beginArray("chain");
        for (const CauseStory& told : story.causes)
            if (told.cause == (explained ? 0 : kNoIndex))
                for (const StoryStep& step : told.steps)
                {
                    json_.beginObject();
                    json_.field("doing", explained && step.kind == SegmentKind::Unknown ? "waiting_for_another_thread" : segmentKey(step.kind));
                    ms("from_ms", step.t0 - slow.window.t0);
                    ms("to_ms", step.t1 - slow.window.t0);
                    const Thread* thread = step.thread < trace_.threads.size() ? &trace_.threads[step.thread] : nullptr;
                    text("program", thread ? names_.program(thread->process) : std::string());
                    text("thread", thread && isNamed(step.thread) ? thread->name : std::string());
                    text("text", givesAway(step) ? std::string() : step.text);
                    json_.endObject();
                }
        json_.endArray();
    }

    // The threads of the program that ran, those with the most CPU time first.
    void addThreads()
    {
        if (study_.process == kNoIndex || trace_.schedule.runs.empty()) return json_.null("threads");
        const std::vector<ThreadUse> uses = threadUses(trace_, trace_.start, trace_.end, stop_);
        if (stop_.stop_requested()) return;         // some are missing
        std::vector<uint32_t> threads;
        for (uint32_t i = 0; i < uses.size(); ++i) if (trace_.threads[i].process == study_.process && uses[i].running > 0) threads.push_back(i);
        std::ranges::stable_sort(threads, std::ranges::greater{}, [&](uint32_t i) { return uses[i].running; });
        auto priority = [&](std::string_view name, auto value) { known(name, value.has_value(), (int)value.value_or(0)); };
        auto real = [&](const std::optional<RealPriority>& p, int8_t RealPriority::*which) { return p ? std::optional((*p).*which) : std::nullopt; };
        json_.beginArray("threads");
        for (uint32_t i : threads)
        {
            const Thread& thread = trace_.threads[i];
            const ThreadUse& use = uses[i];
            json_.beginObject();
            json_.field("id", thread.tid);
            text("name", thread.name);
            text("starts_in", startModuleName(trace_, i));
            priority("base_priority", thread.basePriority);         // the first time and the last time that Windows said it
            priority("last_base_priority", thread.lastBasePriority);
            priority("usual_priority", real(use.priority, &RealPriority::usual));
            priority("lowest_priority", real(use.priority, &RealPriority::lowest));
            priority("highest_priority", real(use.priority, &RealPriority::highest));
            text("cpus_allowed_by_affinity", allowedCpusText(trace_, i));
            json_.field("affinity_changed", affinityChanged(trace_, i));
            ms("cpu_ms", use.running);
            ms("ready_without_cpu_ms", use.ready);
            json_.field("times_preempted", use.preempted);
            if (use.taker == kNoIndex) json_.null("preempted_most_by");
            else
            {
                json_.beginObject("preempted_most_by");
                text("program", names_.program(trace_.processOf(use.taker)));
                text("thread", isNamed(use.taker) ? trace_.threads[use.taker].name : std::string());
                priority("usual_priority", real(uses[use.taker].priority, &RealPriority::usual));
                json_.field("times", use.takerTimes);
                json_.endObject();
            }
            json_.endObject();
        }
        json_.endArray();
    }

    void addSettings()
    {
        json_.beginArray("settings");
        for (const auto& [key, value] : sharedSettings(trace_, study_.process))
        {
            json_.beginObject();
            json_.field("key", key);
            json_.field("title", settingTitle(std::string(key)));
            text("value", value);
            json_.endObject();
        }
        json_.endArray();
    }

    const Trace& trace_;
    const GameStudy& study_;
    const Findings& findings_;
    FrameNamer& namer_;
    const JsonReportOptions& options_;
    std::stop_token stop_;
    ReportNames names_;
    JsonWriter json_;
};
}

std::string jsonReport(const Trace& trace, const CpuUsage& usage, const GameStudy& study, const Findings& findings, FrameNamer& namer, const JsonReportOptions& options, std::stop_token stop)
{
    return JsonReport(trace, usage, study, findings, namer, options, stop).write();
}
}
