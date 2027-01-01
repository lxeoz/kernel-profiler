#include "analysis/program_choice.h"
#include "analysis/cpu_usage.h"
#include "base/text.h"

#include <algorithm>
#include <format>
#include <map>
#include <ranges>
#include <tuple>

namespace kprof
{
namespace
{
constexpr uint32_t kMinFrames = 30;
constexpr uint8_t kWaitsForMessages = 13;       // WrUserRequest: waiting for a message to its window

// A program draws on demand if it has several idle gaps that add up to a good part of its time.
constexpr double kIdleGapMs = 100, kIdleGapRatio = 4;   // kIdleGapRatio: times its median interval
constexpr double kIdleShare = 0.2;              // a game that loads or freezes now and then does not reach it
constexpr int kIdleGaps = 3;                    // a single long gap is a load or a menu
constexpr double kWorking = 0.05;               // of one CPU
constexpr size_t kProgramsNamed = 5;

constexpr std::string_view kDesktopPrograms[] = {
    // Windows
    "explorer.exe", "searchhost.exe", "searchapp.exe", "startmenuexperiencehost.exe", "shellexperiencehost.exe", "shellhost.exe", "textinputhost.exe",
    "applicationframehost.exe", "systemsettings.exe", "taskmgr.exe", "mmc.exe", "perfmon.exe", "notepad.exe", "mspaint.exe", "windowsterminal.exe",
    "conhost.exe", "openconsole.exe", "powershell.exe", "pwsh.exe", "cmd.exe", "lockapp.exe", "logonui.exe", "consent.exe", "widgets.exe", "csrss.exe",
    "snippingtool.exe", "photos.exe", "microsoft.media.player.exe", "video.ui.exe", "phoneexperiencehost.exe", "gamebar.exe", "xboxpcapp.exe",
    // Browsers
    "chrome.exe", "msedge.exe", "msedgewebview2.exe", "firefox.exe", "opera.exe", "opera_gx.exe", "brave.exe", "vivaldi.exe", "arc.exe", "zen.exe",
    // Launchers and overlays
    "steam.exe", "steamwebhelper.exe", "gameoverlayui.exe", "gameoverlayui64.exe", "epicgameslauncher.exe", "epicwebhelper.exe", "eadesktop.exe",
    "ealauncher.exe", "upc.exe", "uplaywebcore.exe", "ubisoftconnect.exe", "battle.net.exe", "galaxyclient.exe", "galaxyclient helper.exe",
    "riotclientux.exe", "riotclientuxrender.exe", "riot client.exe", "leagueclientux.exe", "leagueclientuxrender.exe", "playnite.desktopapp.exe",
    "nvidia app.exe", "nvidia overlay.exe", "nvidia share.exe", "nvcontainer.exe", "radeonsoftware.exe", "amdow.exe", "rtss.exe", "msiafterburner.exe",
    "overwolf.exe", "overwolfbrowser.exe", "medal.exe", "icue.exe", "lghub.exe",
    // Chat, sound, video and work
    "discord.exe", "discordptb.exe", "discordcanary.exe", "slack.exe", "teams.exe", "ms-teams.exe", "whatsapp.exe", "telegram.exe", "signal.exe", "zoom.exe",
    "ts3client_win64.exe", "teamspeak.exe", "spotify.exe", "vlc.exe", "mpc-hc64.exe", "mpv.exe", "obs64.exe", "streamlabs obs.exe", "code.exe", "cursor.exe",
    "devenv.exe", "claude.exe", "chatgpt.exe", "notion.exe", "obsidian.exe", "winword.exe", "excel.exe", "powerpnt.exe", "outlook.exe", "olk.exe",
};

int64_t waitingForMessages(const Trace& trace, uint32_t thread, int64_t t0, int64_t t1)
{
    const Schedule& schedule = trace.schedule;
    const auto runs = schedule.ofThread(thread);
    int64_t total = 0;
    // From the last run that ended before the window.
    auto run = std::ranges::upper_bound(runs, t0, {}, [&](uint32_t index) { return schedule.runs[index].t1; });
    if (run != runs.begin()) --run;
    for (; run != runs.end() && schedule.runs[*run].t1 < t1; ++run)
    {
        const Run& before = schedule.runs[*run];
        if (before.end != RunEnd::Waiting || before.waitReason != kWaitsForMessages) continue;
        const int64_t until = run + 1 == runs.end() ? t1 : schedule.runs[*(run + 1)].t0;
        total += std::max<int64_t>(0, std::min(until, t1) - std::max(before.t1, t0));
    }
    return total;
}

bool askedForDisk(const Trace& trace, uint32_t process, int64_t t0, int64_t t1)
{
    const auto& all = trace.schedule.io;
    for (auto io = std::ranges::lower_bound(all, t0, {}, &IoOperation::t0); io != all.end() && io->t0 < t1; ++io)
        if (trace.processOf(io->thread) == process) return true;
    return false;
}

struct Activity
{
    ProgramFrames summary;
    std::map<uint64_t, std::vector<const GameFrame*>> chains;
};

int64_t medianInterval(const std::vector<const GameFrame*>& frames)
{
    std::vector<int64_t> intervals;
    for (size_t i = 1; i < frames.size(); ++i) intervals.push_back(frames[i]->presentStart - frames[i - 1]->presentStart);
    if (intervals.empty()) return 0;
    const auto middle = intervals.begin() + (ptrdiff_t)((intervals.size() - 1) / 2);
    std::ranges::nth_element(intervals, middle);
    return *middle;
}

bool drawsOnDemand(const Trace& trace, uint32_t process, const std::vector<const GameFrame*>& frames)
{
    if (frames.size() < 2) return true;
    const int64_t shortest = std::max((int64_t)(kIdleGapMs * (double)trace.frequency / 1000), (int64_t)(kIdleGapRatio * (double)medianInterval(frames)));
    const std::vector<uint32_t> threads = threadsOf(trace, process);
    int64_t idle = 0;
    int gaps = 0;
    for (size_t i = 1; i < frames.size(); ++i)
    {
        const int64_t t0 = std::max(frames[i - 1]->presentEnd, frames[i - 1]->presentStart), t1 = frames[i]->presentStart;
        if (t1 - t0 >= shortest && wasIdle(trace, process, threads, frames[i]->thread, t0, t1)) idle += t1 - t0, ++gaps;
    }
    return gaps >= kIdleGaps && (double)idle >= kIdleShare * (double)(frames.back()->presentStart - frames.front()->presentStart);
}

const std::vector<const GameFrame*>* mainChain(const Activity& activity)
{
    auto span = [](const std::vector<const GameFrame*>& c) { return c.back()->presentStart - c.front()->presentStart; };
    int64_t longest = 0;
    for (const auto& [id, chain] : activity.chains) longest = std::max(longest, span(chain));
    const std::vector<const GameFrame*>* best = nullptr;
    std::pair<int64_t, size_t> bestScore;
    for (const auto& [id, chain] : activity.chains)
    {
        if (span(chain) < longest / 2) continue;
        int64_t busy = 0;
        for (const GameFrame* frame : chain) busy += frame->gpuBusy;
        const std::pair score{ busy, chain.size() };
        if (best && score <= bestScore) continue;
        best = &chain;
        bestScore = score;
    }
    return best;
}
}

ProgramKind programKind(std::string_view name)
{
    if (equalsNoCase(name, "kprof-gui.exe") || equalsNoCase(name, "kprof.exe")) return ProgramKind::Profiler;
    if (equalsNoCase(name, "dwm.exe")) return ProgramKind::Compositor;
    return std::ranges::any_of(kDesktopPrograms, [&](std::string_view known) { return equalsNoCase(name, known); }) ? ProgramKind::Desktop : ProgramKind::Other;
}

std::vector<uint32_t> threadsOf(const Trace& trace, uint32_t process)
{
    std::vector<uint32_t> threads;
    for (uint32_t i = 0; i < trace.threads.size(); ++i)
        if (trace.threads[i].process == process) threads.push_back(i);
    return threads;
}

bool wasIdle(const Trace& trace, uint32_t process, std::span<const uint32_t> threads, uint32_t presenter, int64_t t0, int64_t t1)
{
    if (trace.schedule.runs.empty() || t1 <= t0) return true;
    const double span = (double)(t1 - t0);
    if ((double)waitingForMessages(trace, presenter, t0, t1) >= (1 - kWorking) * span) return true;
    int64_t working = 0;
    for (uint32_t thread : threads) working += runningTime(trace, thread, t0, t1);
    return (double)working < kWorking * span && !askedForDisk(trace, process, t0, t1);
}

ProgramChoice choosePrograms(const Trace& trace)
{
    std::map<uint32_t, Activity> all;
    for (const GameFrame& frame : trace.graphics.frames)
    {
        if (frame.process >= trace.processes.size() || isGenerated(frame.origin)) continue;
        Activity& activity = all[frame.process];
        activity.summary.process = frame.process;
        ++activity.summary.frames;
        activity.summary.gpuBusy += frame.gpuBusy;
        activity.chains[frame.swapChain].push_back(&frame);
    }
    const auto cutFor = [&](uint32_t process) { return trace.piece && trace.piece->pid == trace.processes[process].pid; };
    ProgramChoice choice;
    for (auto& [process, activity] : all)
    {
        const auto& frames = *mainChain(activity);
        activity.summary.kind = programKind(trace.processes[process].name);
        activity.summary.tooFew = frames.size() < kMinFrames;
        activity.summary.onDemand = drawsOnDemand(trace, process, frames);
        // A piece says which program it is about, and a few seconds are not enough to judge it again.
        if (cutFor(process)) activity.summary.kind = ProgramKind::Other, activity.summary.tooFew = activity.summary.onDemand = false;
        choice.programs.push_back(activity.summary);
    }
    // Among the ones that cannot be the game, the ones that draw all the time go first.
    auto rank = [&](const ProgramFrames& p) { return std::tuple(!cutFor(p.process), !p.couldBeGame(), p.kind, p.onDemand || p.tooFew, -p.gpuBusy, -(int64_t)p.frames); };
    std::ranges::stable_sort(choice.programs, {}, rank);
    return choice;
}

uint64_t mainSwapChain(const Trace& trace, uint32_t process)
{
    Activity activity;
    for (const GameFrame& frame : trace.graphics.frames)
        if (frame.process == process && !isGenerated(frame.origin)) activity.chains[frame.swapChain].push_back(&frame);
    const auto* chain = mainChain(activity);
    return chain ? chain->front()->swapChain : 0;
}

FramesRecorded framesRecorded(const Trace& trace)
{
    // GPU packets come from the same events as the frames.
    if (!trace.graphics.frames.empty() || !trace.graphics.packets.empty()) return FramesRecorded::Yes;
    const std::string* profile = trace.setting("capture_profile");
    if (!profile) return FramesRecorded::Unknown;
    if (*profile == "cpu") return FramesRecorded::No;
    return *profile == "light" || *profile == "diagnose" ? FramesRecorded::Yes : FramesRecorded::Unknown;
}

std::string noGameText(const Trace& trace, const ProgramChoice& choice)
{
    if (choice.game()) return {};
    if (choice.programs.empty())
        switch (framesRecorded(trace))
        {
        case FramesRecorded::Yes:     return "No program drew anything while this was recorded.";
        case FramesRecorded::No:      return "The frames were not recorded: this capture was made with \"Processor only\" (cpu), which leaves them out.";
        case FramesRecorded::Unknown: return "This capture has no frames: either no program drew anything, or they were not recorded.";
        }
    std::string names;
    for (size_t i = 0; i < std::min(choice.programs.size(), kProgramsNamed); ++i)
    {
        const ProgramFrames& program = choice.programs[i];
        names += std::format("{}{} ({} {})", i ? ", " : "", trace.processes[program.process].name, program.frames, program.frames == 1 ? "frame" : "frames");
    }
    if (choice.programs.size() > kProgramsNamed) names += std::format(" and {} more", choice.programs.size() - kProgramsNamed);
    return "Nothing in this capture looks like a game. These programs drew something: " + names + ".";
}

std::string otherGamesText(const Trace& trace, const ProgramChoice& choice)
{
    std::string names;
    for (const ProgramFrames& program : choice.programs | std::views::drop(1))
    {
        if (!program.couldBeGame()) continue;
        const Process& process = trace.processes[program.process];
        names += std::format("{}{} (PID {}, {} frames)", names.empty() ? "" : ", ", process.name, process.pid, program.frames);
    }
    return names.empty() ? names : "Also drawing, and not counted here: " + names + ".";
}

Result<uint32_t> presentingProcess(const Trace& trace, const std::string& wanted)
{
    const ProgramChoice choice = choosePrograms(trace);
    if (trace.graphics.frames.empty()) return fail(noGameText(trace, choice) + " Record with the profile diagnose or light while the game is running.");
    if (wanted.empty())
    {
        if (const ProgramFrames* game = choice.game()) return game->process;
        return fail(noGameText(trace, choice) + " Record while the game is running, or choose one of them by name.");
    }
    for (const ProgramFrames& program : choice.programs)
        if (matchesProcess(trace.processes[program.process], wanted)) return program.process;
    return fail("\"" + wanted + "\" presented no frames. Was the game running?");
}
}
