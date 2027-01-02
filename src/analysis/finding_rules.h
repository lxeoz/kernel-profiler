#pragma once
#include "analysis/findings.h"

// Internal to the findings: what every rule receives, and the rules.
namespace kprof
{
// A single frame that loses this much is seen as a jump, however well the game runs the rest of the time.
constexpr double kFreezeMs = 50;

struct FindingInput
{
    const Trace& trace;
    const CpuUsage& usage;
    const GameStudy& study;
    FrameNamer& namer;
    std::stop_token stop;

    const FrameStats& stats() const { return study.stats; }
    const FrameSeries& series() const { return study.series[study.main]; }
    double measuredMs() const { return study.stats.seconds * 1000; }        // of all the frames that count
    // The game waits on purpose at the end of each frame, and a small delay only makes that wait shorter.
    bool hasSlack() const { return study.stats.limit.limit == FrameLimit::Limiter || study.stats.limit.limit == FrameLimit::Vsync; }
    std::string settingOr(std::string_view key, std::string_view other = {}) const;    // of Trace::environment
};
using FindingRule = void (*)(const FindingInput& in, std::vector<Finding>& out);

// About the capture itself. It is the only one that also runs without a game.
void findCaptureLimits(const FindingInput& in, std::vector<Finding>& out);
// These need a game with frames.
void findCauses(const FindingInput& in, std::vector<Finding>& out);             // of slow frames, and what takes a little from all
void findSlowGroups(const FindingInput& in, std::vector<Finding>& out);         // slow frames that came together. After findCauses
void findPcEvents(const FindingInput& in, std::vector<Finding>& out);           // what the user marked, and programs that opened or closed
void findSystemTroubles(const FindingInput& in, std::vector<Finding>& out);
void findSharedCore(const FindingInput& in, std::vector<Finding>& out);
void findCpuMoves(const FindingInput& in, std::vector<Finding>& out);
void findNetwork(const FindingInput& in, std::vector<Finding>& out);
void findAudio(const FindingInput& in, std::vector<Finding>& out);
void findFullCpu(const FindingInput& in, std::vector<Finding>& out);
void findPace(const FindingInput& in, std::vector<Finding>& out);
void findPaceDrops(const FindingInput& in, std::vector<Finding>& out);          // stretches with a lower frame rate
void findNotInFront(const FindingInput& in, std::vector<Finding>& out);         // the user had another program in front. After findPaceDrops
void findFrameGeneration(const FindingInput& in, std::vector<Finding>& out);
void findUnevenMotion(const FindingInput& in, std::vector<Finding>& out);
void findNeverShown(const FindingInput& in, std::vector<Finding>& out);
void findDisplayPath(const FindingInput& in, std::vector<Finding>& out);
void findGraphicsCard(const FindingInput& in, std::vector<Finding>& out);
void findRefreshRate(const FindingInput& in, std::vector<Finding>& out);

// "chrome.exe", or "MsMpEng.exe (Microsoft Defender)" if it is known.
std::string programName(const Trace& trace, uint32_t process);
bool isWindowsItself(const Trace& trace, uint32_t process);     // System, csrss.exe, the desktop
}
