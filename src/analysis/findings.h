#pragma once
#include "analysis/cause_group.h"
#include "analysis/cpu_usage.h"
#include "analysis/game_study.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// What stands out in a capture, for those who do not want to read figures: what cost the game time, and how that is
// known. Each rule looks at one thing and says nothing unless the data shows it, so a game that runs well has no
// findings that hurt.
//
// To add one, add a value to FindingKind with its key, and a rule to the list in the .cpp.
namespace kprof
{
enum class FindingKind : uint8_t
{
    // Slow frames, and what takes a little from every frame
    Shaders, GarbageCollection, MemoryWork, Overlay, SecurityScan,
    OwnWork, OwnThread, OtherProgram, BackgroundCpu, OwnThreadsCpu, SlowWakeup, Driver,
    Disk, PagedMemory, GpuWork, GpuShared, VideoMemoryWait, Sleep, MissedRefresh, Yielding, Unexplained, ManyCauses,
    // The PC
    SlowGroup, Marked, ProgramEvent, NotInFront, LowMemory, VideoMemory, Heat, FirmwareLimit, SlowGpu, SharedCore, CpuMoves, CpuFull, OtherTraffic, IncomingGap, AudioDropouts, GraphicsCard,
    // The pace and the screen
    GpuLimit, CpuLimit, Limiter, Vsync, NoSingleLimit, PaceDrop, FrameGeneration, UnevenMotion, NeverShown, ThroughDesktop, RefreshRate,
    // The capture itself
    LostEvents, NoThreads, MissingNames, LoadingNames, ShortCapture, RecordingCost, Profiler,
    Count
};
std::string_view findingKey(FindingKind kind);      // stable, for CSV and JSON

enum class FindingTone : uint8_t
{
    Hurts,              // it cost the game time
    Note,               // good to know: it explains the figures, or it did no harm that could be measured
    Capture             // it limits what this capture can tell
};
std::string_view toneKey(FindingTone tone);

enum class Confidence : uint8_t { Low, Medium, High };
std::string_view confidenceText(Confidence confidence);     // "Well supported"
std::string_view confidenceMeaning(Confidence confidence);  // the same, in a sentence
// For a cause. frames: those where it is the main cause; conclusive: how many of them have a conclusive diagnosis.
Confidence confidenceOf(uint32_t conclusive, uint32_t frames);

// Where the evidence is, so that the window can take the user there.
enum class EvidencePlace : uint8_t { None, Stutters, Frames, Timeline, Interrupts, Processes, Network };
struct Evidence
{
    EvidencePlace place = EvidencePlace::None;
    uint32_t process = kNoIndex, thread = kNoIndex;
    uint32_t frame = kNoIndex;          // in Graphics::frames
    int64_t t0 = 0, t1 = 0;             // 0, 0 = the whole capture
    std::string function;
    std::string finding;                // Finding::key, to show only its slow frames; empty if it is not about slow frames
};

struct Finding
{
    FindingKind kind = FindingKind::Unexplained;
    // These three are only filled in if it hurts.
    std::string key;                    // unique in the capture
    std::string name;                   // to go inside a sentence: "cl.exe taking the CPU"
    std::string who;                    // the program or driver in the name, written in the same way
    FindingTone tone = FindingTone::Note;
    Confidence confidence = Confidence::High;
    std::string title;                  // "cl.exe took the CPU from the game"
    std::string cost;                   // what it did to the frames; never empty
    std::vector<std::string> evidence;  // how it is known, in full sentences
    std::string doubt;                  // why it is not certain; empty if there is nothing to say
    double lostMs = 0;                  // over all the frames of the game
    double harm = 0;                    // for the order: time lost at once weighs more than time spread over every frame
    // The figures of the cost. There can be one, both or none.
    std::string lost;                   // in slow frames: "345 ms"
    std::string everyFrame;             // taken from each frame on average: "0.20 ms"
    double share = 0;                   // of all the time lost to slow frames; 0 if it only takes a little from every frame
    uint32_t frames = 0;                // slow frames that it had a part in
    uint32_t leading = 0;               // how many of those have it as their main cause
    std::vector<uint32_t> slowFrames;   // which ones, in Graphics::frames, by time
    std::vector<CauseId> causes;        // the causes that it puts together, largest first
    std::optional<CauseGroup> cause;    // of its largest part; empty if it is not about a cause
    Evidence show;
    std::vector<uint32_t> processes;    // the ones that it names, besides the game
};
// What has to be shown next to the title wherever it appears: "Only a hint". Empty if it is well supported, or if the
// title already says that something is not known.
std::string_view doubtLabel(const Finding& finding);

struct Findings
{
    std::string title;                  // "Nothing important found", "Mostly cl.exe taking the CPU: 62% of the time lost"
    std::string who;                    // the program or driver in the title, for withShortName
    std::string summary;
    std::vector<Finding> list;          // those that hurt first, by harm

    size_t count(FindingTone tone) const;
};
// What cost the game time, by harm: the part of Findings::list that hurts. Everything that lists causes uses it, so that
// they have the same names, times and frames everywhere. Empty for a program that only draws when something changes.
std::vector<Finding> whatCostTime(const Trace& trace, const CpuUsage& usage, const GameStudy& study, FrameNamer& namer, std::stop_token stop = {});

// The main cause in one sentence, with its share and how certain it is. If none clearly leads, it says so.
struct MainCause
{
    std::string text;
    std::string who;                    // as in Finding
    const Finding* finding = nullptr;   // the one that it names; nullptr if none
};
// costs: some or all of whatCostTime, in the same order; not empty.
MainCause mainCauseOf(std::span<const Finding> costs, const SequenceBlame& blame);
// Shortens a long name in a title: "Mostly TheVeryLongNa…pping.exe taking the CPU".
std::string withShortName(std::string_view title, std::string_view who);

Findings findWhatStandsOut(const Trace& trace, const CpuUsage& usage, const GameStudy& study, FrameNamer& namer, std::stop_token stop = {});
}
