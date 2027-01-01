#pragma once
#include "analysis/findings.h"
#include "session/play_session.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// Summary of a session: the slow frames of each game, grouped by cause.
//
// The cause is only known for the frames that a capture holds. The rest are counted and shown apart: nothing is
// estimated for them from the ones that have a cause.
namespace kprof
{
// Whether the cause of a slow frame is known, and why not.
enum class SlowKnown : uint8_t
{
    Explained,
    Unexplained,        // a capture has it, but does not say what happened
    Waiting,            // a capture has it, but has not been studied yet
    Lost,               // its capture is gone or could not be read
    NotRecorded
};
constexpr size_t kSlowKnown = 5;
std::string_view slowKnownText(SlowKnown known);            // "Not recorded, so the cause is not known"

struct SessionStutter
{
    int64_t end = 0;
    double ms = 0, usualMs = 0;
    SlowKnown known = SlowKnown::NotRecorded;
    CauseGroup group = CauseGroup::Unknown;
    bool conclusive = false;            // with Explained
    uint32_t capture = kNoIndex;        // the one that holds it, in PlaySession::captures
    uint32_t pid = 0;
    std::string title, detail;          // of its main cause; with Explained

    double lostMs() const { return ms - usualMs; }
};

// The slow frames with the same main cause. Each frame counts only once, so the causes add up to the total.
struct SessionCause
{
    std::string key, title;
    CauseGroup group = CauseGroup::Unknown;
    uint32_t frames = 0, conclusive = 0;
    double lostMs = 0;
    uint32_t worst = kNoIndex;          // in SessionGameSummary::stutters

    Confidence confidence() const { return confidenceOf(conclusive, frames); }
    std::string_view doubt() const { return confidence() == Confidence::High ? std::string_view() : confidenceText(confidence()); }
};

struct SessionGameSummary
{
    std::string name;
    double seconds = 0;
    uint64_t frames = 0;
    uint32_t slow = 0;                  // including those that were only counted
    double lostMs = 0;
    std::vector<SessionStutter> stutters;       // by time
    std::vector<SessionCause> causes;           // most time lost first
    std::array<uint32_t, kSlowKnown> known{};   // frames and time lost, by SlowKnown
    std::array<double, kSlowKnown> knownMs{};
};

struct SessionSummary
{
    double seconds = 0;                 // from its beginning to its end
    std::vector<SessionGameSummary> games;      // longest played first
    uint32_t waiting = 0, failed = 0, missing = 0;      // captures; a missing one only counts as missing
};
// there: which of the captures are still in their folder. Those beyond its end count as if they were.
SessionSummary summarizeSession(const PlaySession& session, const std::vector<bool>& there = {});

std::string clockText(double seconds);                          // 0:42, 1:02:03
std::string sessionDate(int64_t date);                          // "2026-12-30 21:30", in the time of this PC
std::string lostText(double ms);                                // "812 ms", "3.25 s"
std::string gameText(const SessionGameSummary& game);           // "game.exe: 37 slow frames cost 3.25 s. 41,204 frames in 12:30."
std::string causeText(const SessionCause& cause);               // "8 slow frames, 812 ms. Likely."
// What the summary cannot tell and why, in full sentences.
std::vector<std::string> sessionNotes(const PlaySession& session, const SessionSummary& summary);
// The whole summary as plain text, for the console and the clipboard.
std::string sessionText(const PlaySession& session, const SessionSummary& summary);
}
