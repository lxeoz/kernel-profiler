#include "analysis/finding_rules.h"
#include "analysis/cause_evidence.h"
#include "analysis/cause_kind.h"
#include "analysis/culprit_names.h"
#include "analysis/diagnosis_text.h"
#include "analysis/extra_work.h"
#include "analysis/function_costs.h"
#include "analysis/game_steps.h"
#include "analysis/gpu_clock.h"
#include "analysis/gpu_tasks.h"
#include "analysis/known_software.h"
#include "analysis/pipeline_use.h"
#include "analysis/process_label.h"
#include "analysis/program_choice.h"
#include "analysis/system_notes.h"
#include "base/text.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <tuple>

// The causes of the slow frames, and what takes a little from every frame, grouped by what a person could do about them:
// ten processes of the same program are one theme, and so are the shaders compiled by different threads of the game.
namespace kprof
{
namespace
{
// A PC that does anything besides the game always loses some time. Below these limits nobody notices it.
constexpr double kLostShare = 0.002;        // of the time measured, lost in slow frames
constexpr uint32_t kFewFrames = 3;
constexpr double kPartOfAll = 0.05;         // of all the time lost to slow frames
constexpr double kPartOfFrame = 0.15;       // of the time that a frame lost: with less, it was not what made it late
constexpr double kSteadyShare = 0.02, kSteadyMs = 0.05;     // of every frame, on average
// Waking up a CPU and threads that take turns are part of how any game works, so they need a larger share.
constexpr double kSteadyShareOwn = 0.05;
constexpr double kSpreadWeight = 0.25;      // time spread over every frame is noticed less than the same time lost at once

// Everything that makes up one finding.
struct Theme
{
    FindingKind kind = FindingKind::Unexplained;
    std::string key;
    std::vector<const CauseTotal*> totals;      // largest excess first
    std::vector<const PathLoss*> steady;        // what it takes from all the frames, slow or not
    std::string recognized;                     // what kind of work the largest total was
    bool cached = false;                        // in the largest total, the shaders were already compiled

    int64_t excess = 0, worst = 0;              // in slow frames: all that they lost to it, and the most in one
    int64_t extra = 0, worstExtra = 0;          // the same as it was measured, before lostTo made it fit in what each frame lost
    int64_t followed = 0;                       // the part of excess that was only waiting for the next refresh or the next turn of a limiter
    const SlowFrame* example = nullptr;         // the worst one that it is the main cause of or, without any, that it is in
    bool froze = false;                         // it took most of a frame that lost enough to be seen as a jump
    bool exampleLed = false;                    // whether it is the main cause of the example
    std::vector<uint32_t> frames;               // the ones that it made late, in Graphics::frames
    uint32_t sure = 0;                          // of `led`, how many are conclusive
    std::vector<const SlowFrame*> led;          // the ones that it is the main cause of
    int64_t toldElsewhere = 0;                  // part of steady that is too little of a slow frame or belongs to another theme
    std::vector<uint32_t> samples;              // CPU samples taken meanwhile

    // What it takes from all the frames, without the time that made some of them slow.
    int64_t steadyTicks() const { int64_t sum = -extra - toldElsewhere; for (const PathLoss* loss : steady) sum += loss->total; return std::max<int64_t>(sum, 0); }
    uint32_t process() const { return !totals.empty() ? totals[0]->process : !steady.empty() ? steady[0]->process : kNoIndex; }
    uint32_t thread() const { return !totals.empty() ? totals[0]->thread : !steady.empty() ? steady[0]->thread : kNoIndex; }
    std::vector<ThreadShare> threads() const
    {
        std::vector<ThreadShare> all;
        for (const CauseTotal* total : totals) all.append_range(total->threads);
        std::ranges::stable_sort(all, std::ranges::greater{}, &ThreadShare::ticks);
        return all;
    }
    Frame routine() const { return !totals.empty() ? totals[0]->routine : !steady.empty() ? steady[0]->routine : 0; }
};

class Causes
{
public:
    explicit Causes(const FindingInput& in) : in_(in), trace_(in.trace), blame_(in.study.frames()), home_(in.study.process), reader_(in.trace, in.namer), lost_(timeLost(blame_))
    {
        gather();
        count();
    }

    void report(std::vector<Finding>& out)
    {
        std::set<const Theme*> told;
        bool any = false;
        for (auto& [key, theme] : themes_)
        {
            theme.key = std::string(findingKey(key.first)) + (key.second.empty() ? "" : ":" + key.second);
            const bool slow = matters(theme), steady = isSteady(theme);
            if (!slow && !steady) continue;
            out.push_back(tell(theme, slow, steady));
            any = true;
            if (slow) told.insert(&theme);
        }
        if (blame_.slow.empty()) return;
        const bool often = trace_.ms(lost_) >= kLostShare * in_.measuredMs() && blame_.slow.size() >= kFewFrames;
        if (!often && trace_.ms(worstFrame().excess) < kFreezeMs) return;
        if (blame_.unexplained * 2 > lost_) out.push_back(unexplained());
        else if (const Rest rest = restOf(told); !any || (rest.excess * 2 > lost_ && rest.frames.size() >= kFewFrames))
            out.push_back(rest.culprit ? tell(*rest.culprit, true, false) : manyCauses(rest, told));
    }

private:
    // The slow frames whose main cause is not among the ones told.
    struct Rest
    {
        std::vector<uint32_t> frames;
        int64_t excess = 0;
        const SlowFrame* worst = nullptr;
        const Theme* culprit = nullptr;         // too small for a finding of its own, but most of what is left
    };
    Rest restOf(const std::set<const Theme*>& told) const
    {
        Rest rest;
        std::map<const Theme*, int64_t> led;
        for (size_t i = 0; i < blame_.slow.size(); ++i)
        {
            const SlowFrame& slow = blame_.slow[i];
            if (told.contains(mains_[i])) continue;
            rest.frames.push_back(slow.window.frame);
            rest.excess += std::max<int64_t>(slow.excess, 0);
            if (mains_[i]) led[mains_[i]] += slow.excess;
            if (!rest.worst || slow.excess > rest.worst->excess) rest.worst = &slow;
        }
        for (const auto& [theme, excess] : led)
            if (excess * 2 > rest.excess && theme->excess * 2 > rest.excess) rest.culprit = theme;
        return rest;
    }

    void gather()
    {
        for (const CauseTotal& total : blame_.causes)
        {
            const CauseEvidence evidence = evidenceOf(trace_, blame_, total, reader_);
            const auto recognized = evidence.recognize();
            const FindingKind kind = kindOf(recognized, kindOf(total.category, total.what, isOwn(total.category, total.process, total.thread)));
            Theme& theme = themes_[{ kind, groupOf(trace_, kind, total.process, total.routine, total.what) }];
            theme.kind = kind;
            if (theme.totals.empty() && recognized) theme.recognized = recognized->text, theme.cached = recognized->cached;
            theme.totals.push_back(&total);
            byCause_[idOf(total)] = &theme;
        }
        for (const PathLoss& loss : in_.study.path.losses)
        {
            const FindingKind kind = steadyKind(loss.category, loss.process, loss.thread);
            Theme& theme = themes_[{ kind, groupOf(trace_, kind, loss.process, loss.routine, SegmentKind::Running) }];
            theme.kind = kind;
            theme.steady.push_back(&loss);
        }
    }

    FindingKind steadyKind(CauseCategory category, uint32_t process, uint32_t thread) const { return kindOf(category, SegmentKind::Running, isOwn(category, process, thread)); }

    bool isOwn(CauseCategory category, uint32_t process, uint32_t thread) const { return isOwnCause(home_, category, process, thread); }

    void count()
    {
        struct Part { int64_t lost = 0, extra = 0; };
        for (const SlowFrame& slow : blame_.slow)
        {
            std::map<Theme*, Part> here;
            int64_t own = std::max<int64_t>(slow.unexplained.excess, 0), consequence = 0;
            for (const FrameCause& cause : slow.causes) (cause.induced ? consequence : own) += cause.excess;
            for (const FrameCause& cause : slow.causes)
            {
                const auto found = byCause_.find(idOf(cause));
                if (cause.induced || found == byCause_.end()) continue;
                Part& part = here[found->second];
                part.lost += lostTo(slow, cause);
                part.extra += cause.excess;
                // The losses of all the frames are not told apart by what the code was doing, so the same wait can also be
                // counted in another theme.
                const FindingKind kind = steadyKind(cause.category, cause.process, cause.thread);
                const auto steady = themes_.find({ kind, groupOf(trace_, kind, cause.process, cause.routine, SegmentKind::Running) });
                if (steady != themes_.end() && &steady->second != found->second) steady->second.toldElsewhere += cause.excess;
                found->second->samples.append_range(causeSamples(trace_, slow, cause));
            }
            const Theme* main = nullptr;
            if (!slow.causes.empty() && slow.category != CauseCategory::Unknown)
                if (const auto found = byCause_.find(idOf(slow.causes[0])); found != byCause_.end()) main = found->second;
            mains_.push_back(main);
            for (const auto& [theme, part] : here)
            {
                const int64_t excess = part.lost;
                const bool leads = theme == main;
                // A longer frame has a little more of everything, and the graphics card takes longer with the work of the
                // game when it is also working for another program.
                const bool shared = theme->kind == FindingKind::GpuWork && main && main->kind == FindingKind::GpuShared;
                if (!leads && (shared || (double)excess < kPartOfFrame * (double)slow.excess)) { theme->toldElsewhere += part.extra; continue; }
                theme->excess += excess;
                theme->extra += part.extra;
                theme->followed += (int64_t)((double)excess * (double)consequence / (double)std::max<int64_t>(own + consequence, 1));
                theme->frames.push_back(slow.window.frame);
                if (leads) theme->led.push_back(&slow);
                theme->froze |= excess * 2 > slow.excess && trace_.ms(slow.excess) >= kFreezeMs;
                theme->sure += leads && slow.conclusive();
                if (std::tuple(leads, excess) > std::tuple(theme->exampleLed, theme->worst))
                {
                    theme->example = &slow;
                    theme->exampleLed = leads;
                    theme->worst = excess;
                    theme->worstExtra = part.extra;
                }
            }
        }
    }

    bool matters(const Theme& theme) const
    {
        const double ms = trace_.ms(theme.excess);
        if ((double)theme.excess < kPartOfAll * (double)lost_) return false;
        // A capture saved automatically because of a slow frame only has a few seconds around it, and that frame always matters.
        constexpr double kSnapshotMs = 10'000, kNoticedMs = 15;
        if (in_.measuredMs() < kSnapshotMs && theme.excess * 2 > lost_ && trace_.ms(theme.worst) >= kNoticedMs) return true;
        return (ms >= kLostShare * in_.measuredMs() && theme.frames.size() >= kFewFrames) || theme.froze || trace_.ms(theme.worst) >= kFreezeMs;
    }

    bool isSteady(const Theme& theme) const
    {
        const FramePath& path = in_.study.path;
        if (theme.steady.empty() || !path.frames || in_.hasSlack()) return false;
        const bool part = theme.kind == FindingKind::SlowWakeup || theme.kind == FindingKind::OwnThreadsCpu || (theme.kind == FindingKind::GpuShared && isWindowsItself(trace_, theme.process()));
        const double ticks = (double)theme.steadyTicks();
        return ticks >= (part ? kSteadyShareOwn : kSteadyShare) * (double)path.time && trace_.ms((int64_t)ticks) / path.frames >= kSteadyMs;
    }

    Finding tell(const Theme& theme, bool slow, bool steady)
    {
        Finding finding{ .kind = theme.kind, .tone = FindingTone::Hurts };
        // The profiler also takes CPU time, and that is not the fault of the game or of the PC.
        const bool profiler = theme.process() < trace_.processes.size() && theme.process() != home_ && programKind(trace_.processes[theme.process()].name) == ProgramKind::Profiler;
        if (profiler) finding.kind = FindingKind::Profiler;
        const double steadyMs = steady ? trace_.ms(theme.steadyTicks()) : 0, slowMs = slow ? trace_.ms(theme.excess) : 0;
        finding.lostMs = steadyMs + slowMs;
        finding.harm = slowMs + kSpreadWeight * steadyMs;
        finding.key = theme.key;
        finding.frames = (uint32_t)theme.frames.size();
        finding.leading = (uint32_t)theme.led.size();
        finding.slowFrames = theme.frames;
        for (const CauseTotal* total : theme.totals) finding.causes.push_back(idOf(*total));
        if (!theme.totals.empty()) finding.cause = causeGroup(theme.totals[0]->category, theme.totals[0]->what);
        else if (!theme.steady.empty()) finding.cause = causeGroup(theme.steady[0]->category, SegmentKind::Running);
        addTitle(finding, theme, slow);
        addName(finding, theme);
        if (profiler) finding.title = "Recording itself took the CPU from the game", finding.name = "the recording itself", finding.who.clear();
        addCost(finding, theme, slow, steady);
        addEvidence(finding, theme, slow, steady);
        addConfidence(finding, theme, slow);
        const std::string grown = std::move(finding.show.function);
        finding.show = placeOf(theme, slow);
        if (!grown.empty()) finding.show.function = grown;
        for (const CauseTotal* total : theme.totals) addProcess(finding, total->process);
        for (const PathLoss* loss : theme.steady) addProcess(finding, loss->process);
        return finding;
    }

    void addProcess(Finding& finding, uint32_t process) const
    {
        if (process != kNoIndex && process != home_ && !std::ranges::contains(finding.processes, process)) finding.processes.push_back(process);
    }

    std::string threadName(uint32_t thread) const { return isKnownThread(trace_, thread) ? "thread " + threadLabel(trace_, thread) : "another thread"; }

    void addTitle(Finding& finding, const Theme& theme, bool slow)
    {
        const uint32_t process = theme.process();
        const bool namesake = isNamesake(process);
        const std::string program = (namesake ? "another " : "") + programName(trace_, process);
        const std::string frames = slow ? countText(theme.frames.size(), "frame", "frames") : "every frame a little";
        switch (theme.kind)
        {
        case FindingKind::Shaders:
            if (theme.cached)
            {
                finding.title = std::format("Loading shaders that were already compiled made {} late", frames);
                finding.evidence.emplace_back("They did not have to be compiled, but the game waited while Direct3D and the graphics driver got them ready.");
                break;
            }
            finding.title = std::format("Compiling shaders made {} late", frames);
            finding.evidence.emplace_back("Shaders are kept once they are compiled, so as a rule this happens only the first time that something is drawn.");
            break;
        case FindingKind::GarbageCollection:
            finding.title = std::format("The game stopped to clean up its memory in {}", frames);
            break;
        case FindingKind::MemoryWork:
            finding.title = std::format("Getting memory from Windows made {} late", frames);
            break;
        case FindingKind::Overlay:
            finding.title = std::format("An overlay or a recorder inside the game made {} late", frames);
            break;
        case FindingKind::SecurityScan:
            finding.title = std::format("Security software checking the game made {} late", frames);
            break;
        case FindingKind::OwnWork:
            finding.title = std::format("The game itself needed more CPU time in {}", frames);
            break;
        case FindingKind::OwnThread:
        {
            const SegmentKind what = theme.totals.empty() ? SegmentKind::Running : theme.totals[0]->what;
            const ThreadSplit split = splitByThread(trace_, theme.threads());
            // None of them is named here unless it took more than half: the evidence tells what each one took.
            const std::string who = !split.several ? "its own " + threadName(theme.thread()) : split.mostly ? "threads of its own, mostly " + split.top : std::string("several threads of its own");
            finding.title = std::format("The game waited for {}, which {} {}", who, split.several ? "were" : "was",
                what == SegmentKind::Timer ? "asleep" : what == SegmentKind::Ready ? "waiting in a loop" : "still working");
            break;
        }
        case FindingKind::OtherProgram:
            finding.title = std::format("The game waited for {}", program);
            break;
        case FindingKind::BackgroundCpu:
            finding.title = std::format("{} took the CPU from the game", namesake ? "Another " + programName(trace_, process) : program);
            break;
        case FindingKind::OwnThreadsCpu:
            finding.title = "The threads of the game got in each other's way";
            break;
        case FindingKind::SlowWakeup:
            finding.title = "The CPU was slow to start working for the game";
            if (summarizeSystem(trace_).mostParked.value_or(0))
                finding.evidence.emplace_back("Windows was setting CPUs aside to save power (parking them), and they take a moment to come back.");
            break;
        case FindingKind::Driver:
        {
            const std::string module = driverOf(theme);
            finding.title = module.empty() ? std::string("A driver that could not be identified interrupted the game")
                : isWindowsKernel(module) ? std::string("Windows interrupted the game for work of its own") : std::format("The driver {} interrupted the game", withLabel(module, knownModule(module)));
            break;
        }
        case FindingKind::Disk:
            finding.title = std::format("Waiting for the disk made {} late", frames);
            break;
        case FindingKind::PagedMemory:
            finding.title = std::format("Memory that had to be read back from the disk made {} late", frames);
            if (hadLittleMemory())
                finding.evidence.emplace_back("The PC was short of memory at that time.");
            break;
        case FindingKind::GpuWork:
            finding.title = std::format("The graphics card needed longer in {}", frames);
            break;
        case FindingKind::GpuShared:
            finding.title = std::format("The graphics card was busy with {}", program);
            break;
        case FindingKind::VideoMemoryWait:
            finding.title = std::format("Waiting for video memory made {} late", frames);
            finding.evidence.emplace_back("Windows needs a moment to get memory of the graphics card ready, and whoever is going to use it has to wait. It happens when a game creates textures and the like while it is being played, "
                "or when what it needs had been moved out of the card.");
            break;
        case FindingKind::Sleep:
            finding.title = std::format("The game slept for too long in {}", frames);
            break;
        case FindingKind::MissedRefresh:
            finding.title = std::format("{} had to wait for another refresh of the screen", countText(theme.frames.size(), "frame", "frames"));
            break;
        case FindingKind::Yielding:
            finding.title = std::format("The game kept waiting in a loop in {}", frames);
            break;
        default: break;
        }
    }

    // It does not name the thread: the title does, and a name has to fit inside a sentence.
    void addName(Finding& finding, const Theme& theme)
    {
        const auto of = [&](std::string who, std::string_view before, std::string_view after) {
            finding.name = std::format("{}{}{}", before, who, after);
            finding.who = std::move(who);
        };
        const uint32_t process = theme.process();
        switch (theme.kind)
        {
        case FindingKind::Shaders:           finding.name = theme.cached ? "loading shaders" : "compiling shaders"; break;
        case FindingKind::GarbageCollection: finding.name = "the game cleaning up its memory"; break;
        case FindingKind::MemoryWork:        finding.name = "getting memory from Windows"; break;
        case FindingKind::Overlay:           finding.name = "an overlay or a recorder inside the game"; break;
        case FindingKind::SecurityScan:      finding.name = "security software checking the game"; break;
        case FindingKind::OwnWork:           finding.name = "the game's own CPU work"; break;
        case FindingKind::OwnThread:         finding.name = "waiting for the game's own threads"; break;
        case FindingKind::OtherProgram:      of(programName(trace_, process), isNamesake(process) ? "waiting for another " : "waiting for ", ""); break;
        case FindingKind::BackgroundCpu:     of(programName(trace_, process), isNamesake(process) ? "another " : "", " taking the CPU"); break;
        case FindingKind::OwnThreadsCpu:     finding.name = "the game's threads taking the CPU from each other"; break;
        case FindingKind::SlowWakeup:        finding.name = "the CPU being slow to start working"; break;
        case FindingKind::Driver:
            if (const std::string module = driverOf(theme); module.empty()) finding.name = "interrupts of an unknown driver";
            else if (isWindowsKernel(module)) finding.name = "interrupts of Windows itself";
            else of(withLabel(module, knownModule(module)), "interrupts of ", "");
            break;
        case FindingKind::Disk:              finding.name = "waiting for the disk"; break;
        case FindingKind::PagedMemory:       finding.name = "memory read back from the disk"; break;
        case FindingKind::GpuWork:           finding.name = "the game's work on the graphics card"; break;
        case FindingKind::GpuShared:         of(programName(trace_, process), isNamesake(process) ? "another " : "", " using the graphics card"); break;
        case FindingKind::VideoMemoryWait:   finding.name = "waiting for video memory"; break;
        case FindingKind::Sleep:             finding.name = "the game sleeping for too long"; break;
        case FindingKind::MissedRefresh:     finding.name = "waiting for another refresh of the screen"; break;
        case FindingKind::Yielding:          finding.name = "the game waiting in a loop"; break;
        default:                             finding.name = finding.title; break;
        }
    }

    bool isNamesake(uint32_t process) const             // another process with the name of the game
    {
        return process != home_ && process < trace_.processes.size() && home_ < trace_.processes.size() && equalsNoCase(trace_.processes[process].name, trace_.processes[home_].name);
    }

    std::string driverOf(const Theme& theme) const      // empty if it is not known
    {
        const std::string name = in_.namer.name(theme.routine());
        return std::string(name.starts_with('?') ? std::string_view() : moduleOf(name));
    }

    bool hadLittleMemory() const
    {
        const auto troubles = systemTroubles(trace_, home_, blame_.sequence.frames.front().t0, blame_.sequence.frames.back().t1);
        return std::ranges::contains(troubles, SystemTrouble::Memory, &SystemNote::trouble);
    }

    void addGpuTasks(Finding& finding, uint32_t example) const
    {
        const auto& frames = in_.series().frames;
        const auto it = std::ranges::find(frames, example, [](const FrameFacts& facts) { return facts.window.frame; });
        if (it == frames.end()) return;
        if (std::string grown = grownTasksText(trace_, it->gpuTasks, usualGpuTasks(in_.series()), it->gpuAtMost); !grown.empty()) finding.evidence.push_back(std::move(grown));
    }

    void addCost(Finding& finding, const Theme& theme, bool slow, bool steady) const
    {
        if (slow)
        {
            finding.lost = timeText(trace_, theme.excess);
            finding.share = lost_ > 0 ? (double)theme.excess / (double)lost_ : 0;
            finding.cost = std::format("{} lost in {}: {} of all that was lost to slow frames.", finding.lost, countText(theme.frames.size(), "slow frame", "slow frames"), shareText((double)theme.excess, (double)lost_));
        }
        if (!steady) return;
        const FramePath& path = in_.study.path;
        const int64_t total = theme.steadyTicks();
        finding.everyFrame = timeText(trace_, total / path.frames);
        finding.cost += std::format("{}{} of every frame on average, {} of its time.", slow ? " Besides, it takes " : "", finding.everyFrame, shareText((double)total, (double)path.time));
    }

    void addEvidence(Finding& finding, const Theme& theme, bool slow, bool steady)
    {
        if (slow && theme.example)
        {
            const FrameStory story = frameStory(trace_, *theme.example, in_.namer);
            const double at = trace_.ms(theme.example->window.t0 - trace_.start) / 1000;
            // The story of a frame tells its main cause, which may be another one.
            finding.evidence.push_back(theme.exampleLed ? std::format("The worst, at {:.2f} s of the capture, took {}. {}", at, story.headline, story.summary)
                : std::format("Where it took the most, at {:.2f} s of the capture, it was {} of a frame that took {}. The main cause of that one was another.", at, timeText(trace_, theme.worstExtra), story.headline));
        }
        if (slow) addThreads(finding, theme);
        if (slow && theme.followed * 20 > theme.excess)
            finding.evidence.push_back(std::format("{} of that time was only the wait for the next refresh of the screen or the next turn of a frame limiter, because the frame was already late.", timeText(trace_, theme.followed)));
        if (slow && theme.example && theme.exampleLed && !theme.example->causes.empty())
            if (const uint32_t call = callBehind(*theme.example, theme.example->causes[0]); call != kNoIndex && theme.example->causes[0].category != CauseCategory::Disk)
                finding.evidence.push_back(std::format("The game was {}. What can hold that up without using the disk is an antivirus that looks at the file first, or another program that has it.", callTitle(trace_, call)));
        if (!theme.recognized.empty()) finding.evidence.push_back(theme.recognized);
        else if (slow && !addExtraWork(finding, theme)) addFunction(finding, theme);
        if (slow) addGameParts(finding, theme);
        if (slow && !theme.totals.empty())
        {
            if (const std::string rhythm = rhythmText(trace_, theme.totals[0]->period); !rhythm.empty())
                finding.evidence.push_back(std::format("It comes back {}: something is doing it on a schedule.", rhythm));
            if (const std::string work = workSummary(blame_, *theme.totals[0]); !work.empty()) finding.evidence.push_back(work.substr(1));
        }
        if (theme.kind == FindingKind::GpuWork && slow && theme.exampleLed && theme.example) addGpuTasks(finding, theme.example->window.frame);
        if (theme.kind == FindingKind::GpuWork && slow && theme.example)
            if (std::string speed = sameGpuSpeedText(trace_, home_, theme.example->window.t0, theme.example->window.t1); !speed.empty()) finding.evidence.push_back(std::move(speed));
        if (theme.kind == FindingKind::Shaders && slow)
            if (const PipelineTotals totals = pipelineTotals(trace_, blame_); totals.count) finding.evidence.push_back(pipelinesText(trace_, totals));
        if (theme.kind == FindingKind::BackgroundCpu) addBackground(finding, theme);
        if (theme.kind == FindingKind::Driver) addDriver(finding, theme);
        if (theme.kind == FindingKind::Disk && slow) addDisk(finding, theme);
        if (theme.kind == FindingKind::VideoMemoryWait && slow) addVideoMemory(finding);
        if (theme.kind == FindingKind::Sleep)
            if (const std::string resolution = in_.settingOr("timer_resolution_ms"); !resolution.empty())
                finding.evidence.push_back(std::format("The timers of the PC had a resolution of {} ms when the recording started: a sleep can last that much longer than asked for.", resolution));
        if (theme.kind == FindingKind::SlowWakeup)
        {
            finding.evidence.emplace_back("Its threads were ready and their CPU had nothing else to do, but it took this long to let them in: it was asleep to save power, or Windows itself was waiting its turn under Hyper-V or a virtual machine.");
            if (const std::string plan = in_.settingOr("power_plan"); !plan.empty()) finding.evidence.push_back(std::format("The power plan was \"{}\".", plan));
        }
        if (steady && !slow && !theme.steady.empty() && theme.kind != FindingKind::SlowWakeup)
        {
            const PathLoss& most = *theme.steady[0];
            finding.evidence.push_back(std::format("It held up {} of the {}, and one of them for {}.", most.frames, countText(in_.study.path.frames, "frame", "frames"), timeText(trace_, most.worst)));
        }
    }

    // Only where the thread says who it was: of other programs, all of them are of the same one.
    void addThreads(Finding& finding, const Theme& theme) const
    {
        const bool byThread = theme.kind == FindingKind::OwnThread || theme.kind == FindingKind::OwnThreadsCpu || theme.kind == FindingKind::OtherProgram || theme.kind == FindingKind::BackgroundCpu;
        if (!byThread || std::ranges::any_of(theme.totals, [&](const CauseTotal* total) { return total->process != theme.process(); })) return;
        if (const ThreadSplit split = splitByThread(trace_, theme.threads()); !split.text.empty())
            finding.evidence.push_back(std::format("By thread{}: {}.", theme.process() == home_ ? "" : " of " + otherProcess(trace_, home_, theme.process()), split.text));
    }

    // What the game did in the frames that it made late and not in the normal ones. Only of the game: what grew in the work of another
    // program is for who made it. Returns whether it is known.
    bool addExtraWork(Finding& finding, const Theme& theme) const
    {
        std::vector<WorkOwner> owners;
        for (const CauseTotal* total : theme.totals)
            if (total->what == SegmentKind::Running && total->process == home_ && (total->category == CauseCategory::OwnCpu || total->category == CauseCategory::OtherThread)
                && !std::ranges::contains(owners, WorkOwner{ total->category, home_ })) owners.push_back({ total->category, home_ });
        if (owners.empty() || theme.led.empty()) return false;
        const std::string slower = slowerProcessorText(trace_, blame_, theme.led, theme.thread());
        if (!slower.empty()) finding.evidence.push_back(slower);
        const ExtraWork work = findExtraWork(trace_, blame_, theme.led, owners, in_.namer);
        const std::string frames = theme.led.size() == 1 ? std::string(theme.frames.size() == 1 ? "In that frame" : "In the frame where it is the main cause")
            : theme.led.size() == theme.frames.size() ? std::string("In these frames") : std::format("In the {} frames where it is the main cause", theme.led.size());
        if (std::string text = extraWorkText(work, frames); !text.empty())
        {
            finding.evidence.push_back(std::move(text));
            if (!work.grown[0].module) finding.show.function = work.grown[0].name;
            return true;
        }
        if (work.fewSamples) finding.evidence.emplace_back("There are too few CPU samples in these frames to tell which part of that work grew.");
        return work.fewSamples;
    }

    // What the game itself says of all those frames, if it is about its own work.
    void addGameParts(Finding& finding, const Theme& theme) const
    {
        if (theme.kind != FindingKind::OwnWork && theme.kind != FindingKind::OwnThread) return;
        std::vector<uint32_t> led;
        for (const SlowFrame* slow : theme.led) led.push_back(slow->window.frame);
        if (std::string text = gamePartsText(trace_, home_, led); !text.empty()) finding.evidence.push_back(std::move(text));
    }

    void addFunction(Finding& finding, const Theme& theme) const
    {
        constexpr uint32_t kEnough = 5;
        if (theme.samples.size() < kEnough || theme.kind == FindingKind::Driver) return;
        const auto top = topBySelf(functionCosts(trace_, theme.samples, in_.namer), 1);
        if (top.empty() || !isNamed(top[0].name) || top[0].self * 3 < theme.samples.size()) return;
        finding.evidence.push_back(std::format("The code that ran most meanwhile was {}, in {} of {} CPU readings.", top[0].name, top[0].self, theme.samples.size()));
    }

    void addBackground(Finding& finding, const Theme& theme) const
    {
        std::set<uint32_t> same;
        int64_t running = 0;
        const std::string name = processLabel(trace_.processes[theme.process()]);
        for (const ProcessUsage& usage : in_.usage.processes)
            if (equalsNoCase(processLabel(trace_.processes[usage.process]), name)) same.insert(usage.process), running += usage.running;
        if (!in_.usage.capacity) return;
        finding.evidence.push_back(std::format("{} used {} of the CPU of the PC while recording{}.", name, shareText((double)running, (double)in_.usage.capacity),
            same.size() > 1 ? std::format(", in {} processes", same.size()) : ""));
    }

    // Whether its interrupts land on the CPU where the main thread of the game runs.
    void addDriver(Finding& finding, const Theme& theme) const
    {
        const uint32_t module = frameModule(theme.routine());
        std::vector<int64_t> byCpu(trace_.cpus);
        int64_t total = 0, longest = 0;
        size_t count = 0;
        for (const Interrupt& interrupt : trace_.interrupts)
        {
            if (frameModule(interrupt.routine) != module || interrupt.cpu >= byCpu.size()) continue;
            const int64_t own = interrupt.t1 - interrupt.t0 - interrupt.nested;
            byCpu[interrupt.cpu] += own;
            total += own;
            longest = std::max(longest, own);
            ++count;
        }
        if (!count || !total) return;
        const uint32_t cpu = (uint32_t)(std::ranges::max_element(byCpu) - byCpu.begin());
        finding.evidence.push_back(std::format("In the whole capture it interrupted {} times for {}, the longest {}.", count, timeText(trace_, total), timeText(trace_, longest)));
        const ThreadPlacement& placement = in_.study.placement;
        constexpr double kMostly = 0.6, kOften = 0.3;
        if ((double)byCpu[cpu] < kMostly * (double)total || placement.cpu != cpu || !placement.running || (double)placement.onCpu < kOften * (double)placement.running) return;
        finding.evidence.push_back(std::format("{} of that landed on CPU {}, the same where the main thread of the game spent {} of its time.", shareText((double)byCpu[cpu], (double)total), cpu,
            shareText((double)placement.onCpu, (double)placement.running)));
    }

    void addDisk(Finding& finding, const Theme& theme) const
    {
        std::map<uint32_t, int64_t> disks;
        int64_t reads = 0, rest = 0;
        for (const SlowFrame& slow : blame_.slow)
            for (const FrameCause& cause : slow.causes)
            {
                if (cause.category != CauseCategory::Disk) continue;
                for (uint32_t i : cause.segments)
                {
                    const ChainSegment& segment = slow.chain.segments[i];
                    if (segment.io >= trace_.schedule.io.size()) continue;
                    const IoOperation& io = trace_.schedule.io[segment.io];
                    (io.kind == IoKind::Read ? reads : rest) += segment.t1 - segment.t0;
                    if (io.disk != kNoIndex) disks[io.disk] += segment.t1 - segment.t0;
                }
            }
        if (!disks.empty())
        {
            const uint32_t disk = std::ranges::max_element(disks, {}, [](const auto& entry) { return entry.second; })->first;
            if (const std::string title = diskTitle(trace_, disk); !title.empty()) finding.evidence.push_back(std::format("The disk was {}.", title));
        }
        if (reads > rest && theme.process() == home_) finding.evidence.emplace_back("Most of that time it was reading files of the game.");
    }

    void addVideoMemory(Finding& finding) const
    {
        uint64_t total = 0, most = 0;
        for (const SlowFrame& slow : blame_.slow)
            for (const FrameCause& cause : slow.causes)
            {
                const uint64_t bytes = memoryAskedFor(trace_, slow.chain, cause.segments);
                total += bytes;
                most = std::max(most, bytes);
            }
        if (total) finding.evidence.push_back(total == most ? std::format("It was waiting for {} of it.", sizeText(total))
            : std::format("It was waiting for {} of it in all, and for {} in a single frame.", sizeText(total), sizeText(most)));
    }

    void addConfidence(Finding& finding, const Theme& theme, bool slow) const
    {
        finding.confidence = Confidence::High;
        if (slow)
        {
            const auto led = (uint32_t)theme.led.size();
            finding.confidence = confidenceOf(theme.sure, led);
            if (!led) finding.doubt = "It is not the main cause of any of them: it only adds to others.";
            else if (led * 2 < theme.frames.size())
            {
                finding.confidence = std::min(finding.confidence, Confidence::Medium);
                finding.doubt = std::format("It is the main cause of {} of them: in the rest it only adds to others.", led);
            }
            else if (theme.sure < led)
                finding.doubt = std::format("In {} of the {} where it is the main cause the diagnosis is not conclusive{}.", led - theme.sure, countText(led, "frame", "frames"),
                    theme.example && theme.example->doubts ? ": " + doubtsText(theme.example->doubts) : "");
        }
        if (blame_.display.rhythmDiffers)
        {
            finding.confidence = Confidence::Low;
            finding.doubt = "The screen kept its usual pace during many of these frames: part of this delay was probably never seen.";
        }
        if (!trace_.nearlyComplete()) finding.confidence = Confidence::Low;
    }

    Evidence placeOf(const Theme& theme, bool slow) const
    {
        Evidence show{ .place = EvidencePlace::Stutters, .process = home_ };
        if (slow && theme.example)
        {
            show.frame = theme.example->window.frame;
            show.t0 = theme.example->window.t0;
            show.t1 = theme.example->window.t1;
            show.finding = theme.key;
            return show;
        }
        if (theme.kind == FindingKind::Driver)
        {
            show.place = EvidencePlace::Interrupts;
            show.function = in_.namer.name(theme.routine());
            return show;
        }
        // The frame where it took the most, in the timeline.
        show.place = EvidencePlace::Timeline;
        const PathLoss& most = *theme.steady[0];
        if (most.worstFrame >= trace_.graphics.frames.size()) return show;
        show.frame = most.worstFrame;
        const auto window = std::ranges::find(blame_.sequence.frames, most.worstFrame, &FrameWindow::frame);
        if (window != blame_.sequence.frames.end()) show.t0 = window->t0, show.t1 = window->t1;
        return show;
    }

    const SlowFrame& worstFrame() const { return *std::ranges::max_element(blame_.slow, {}, &SlowFrame::excess); }

    Finding whole(FindingKind kind, const SlowFrame& worst, int64_t lost, const std::vector<uint32_t>& frames) const
    {
        const std::string key(findingKey(kind));
        return { .kind = kind, .key = key, .tone = FindingTone::Hurts, .lostMs = trace_.ms(lost), .harm = trace_.ms(lost),
            .share = lost_ > 0 ? (double)lost / (double)lost_ : 0, .frames = (uint32_t)frames.size(), .slowFrames = frames,
            .show = { .place = EvidencePlace::Stutters, .process = home_, .frame = worst.window.frame, .t0 = worst.window.t0, .t1 = worst.window.t1, .finding = key } };
    }

    // Only the frames where the unexplained part matters. The others are explained, even if most of the capture is not.
    std::vector<uint32_t> unexplainedFrames() const
    {
        std::vector<uint32_t> frames;
        for (const SlowFrame& slow : blame_.slow)
            if (slow.category == CauseCategory::Unknown || (double)lostTo(slow, slow.unexplained) >= kPartOfFrame * (double)slow.excess) frames.push_back(slow.window.frame);
        return frames;
    }

    Finding unexplained() const
    {
        const std::vector<uint32_t> frames = unexplainedFrames();
        const SlowFrame* worst = &worstFrame();
        if (!std::ranges::contains(frames, worst->window.frame))        // the frame shown has to be one of them
            for (int64_t most = 0; const SlowFrame& slow : blame_.slow)
                if (slow.excess > most && std::ranges::contains(frames, slow.window.frame)) worst = &slow, most = slow.excess;
        Finding finding = whole(FindingKind::Unexplained, *worst, blame_.unexplained, frames);
        finding.causes = { CauseId{} };
        finding.cause = CauseGroup::Unknown;
        finding.confidence = Confidence::Low;
        // Part of some of them can be explained.
        const bool whole = std::ranges::all_of(blame_.slow, [&](const SlowFrame& slow) { return !std::ranges::contains(frames, slow.window.frame) || isMostlyUnexplained(slow); });
        finding.title = std::format("{} the capture does not {}explain", countText(frames.size(), "slow frame", "slow frames"), whole ? "" : "fully ");
        finding.lost = timeText(trace_, blame_.unexplained);
        finding.cost = std::format("{} lost without a known reason, {} of all that was lost to slow frames.", finding.lost, shareText((double)blame_.unexplained, (double)lost_));
        if (const std::string rhythm = rhythmText(trace_, blame_.period); !rhythm.empty())
            finding.evidence.push_back(std::format("They come back {}, so something is doing it on a schedule.", rhythm));
        if (trace_.schedule.runs.empty()) finding.evidence.emplace_back("What the threads were doing was not recorded. Record with \"Everything\" to find out.");
        else if (std::string reason = unexplainedReason(trace_, blame_.slow); !reason.empty()) finding.evidence.push_back(std::move(reason));
        return finding;
    }

    Finding manyCauses(const Rest& rest, const std::set<const Theme*>& told) const
    {
        Finding finding = whole(FindingKind::ManyCauses, *rest.worst, rest.excess, rest.frames);
        finding.confidence = Confidence::Medium;
        finding.title = std::format("{}, and no single culprit", told.empty() ? countText(rest.frames.size(), "slow frame", "slow frames") : countText(rest.frames.size(), "other slow frame", "other slow frames"));
        finding.lost = timeText(trace_, rest.excess);
        finding.cost = std::format("{} lost, {} of all that was lost to slow frames.", finding.lost, shareText((double)rest.excess, (double)lost_));
        std::string causes;
        constexpr size_t kNamed = 3;
        size_t named = 0;
        for (const CauseTotal& total : blame_.causes)
        {
            if (told.contains(byCause_.at(idOf(total)))) continue;
            finding.causes.push_back(idOf(total));
            if (named == kNamed) continue;
            // "GPU" alone does not say which program the work was for.
            const bool whose = total.process < trace_.processes.size() && (total.process != home_ || total.category == CauseCategory::Gpu);
            const Presenter presenter = presenterOf(trace_, blame_.slow[0]);
            const std::string who = whose ? processLabel(trace_.processes[total.process]) : culpritShortText(trace_, presenter, asCause(total), in_.namer);
            causes += std::format("{}{} ({})", named ? ", " : "", causeLabel(total.category, causeTitle(asCause(total), presenter), who), timeText(trace_, total.excess));
            ++named;
        }
        if (!causes.empty()) finding.evidence.push_back("What took most: " + causes + ".");
        return finding;
    }

    const FindingInput& in_;
    const Trace& trace_;
    const SequenceBlame& blame_;
    uint32_t home_;
    StackReader reader_;
    std::map<std::pair<FindingKind, std::string>, Theme> themes_;
    std::map<CauseId, Theme*> byCause_;
    std::vector<const Theme*> mains_;           // the main cause of each slow frame; nullptr if it is not known
    int64_t lost_;                              // to all the slow frames
};
}

void findCauses(const FindingInput& in, std::vector<Finding>& out)
{
    Causes(in).report(out);
}
}
