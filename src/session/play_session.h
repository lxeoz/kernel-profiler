#pragma once
#include "analysis/slow_digest.h"
#include "base/error.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A session of watching for stutters: every slow frame that was seen, the captures that were saved and what each
// capture says once it has been studied. All moments are values of QueryPerformanceCounter, as in the captures.
namespace kprof
{
struct SessionGame
{
    std::string name;
    uint32_t pid = 0;
    double seconds = 0;                 // that its frames were watched
    uint64_t frames = 0;
    uint32_t leftOut = 0;               // slow frames beyond PlaySession::kMostSlow, which are only counted
    double leftOutMs = 0;               // time lost in them
};

struct SessionSlow
{
    int64_t end = 0;
    double ms = 0, usualMs = 0;
    uint32_t game = 0;                  // in PlaySession::games
};

struct SessionCapture
{
    enum class State : uint8_t { Waiting, Read, Failed };
    std::string file;                   // the name it was saved with
    uint64_t bytes = 0;                 // size and date identify it after it is renamed, as in CaptureNotes
    int64_t written = 0;
    uint32_t pid = 0;                   // of the game that was being followed; 0 = none
    int64_t t0 = 0, t1 = 0;             // the stretch it holds; an estimate until it is read
    State state = State::Waiting;
    std::string problem;                // with Failed
    std::vector<SlowDigest> frames;     // with Read, by time
};

struct PlaySession
{
    // Limits that keep the file small, and what is drawn from it, whatever arrives.
    static constexpr size_t kMostGames = 50, kMostSlow = 10'000, kMostCaptures = 200, kMostDigests = 10'000, kMostText = 300;
    static constexpr double kPauseMs = 2000;    // a frame this long is a loading screen or a pause, as in the rest of the program

    int64_t date = 0;                   // when it began, as a FILETIME in UTC
    int64_t began = 0, ended = 0;       // ended = 0: it is still going on, or it did not end normally
    int64_t frequency = 0;
    double slowMs = 0, slowRatio = 0;   // a slow frame is longer than slowMs and than slowRatio times the usual
    bool missed = false;                // some frames could not be watched
    std::vector<SessionGame> games;
    std::vector<SessionSlow> slow;      // by time
    std::vector<SessionCapture> captures;
    uint32_t capturesLeftOut = 0;

    // Called while it goes on.
    void played(uint32_t pid, std::string_view name, double seconds, uint64_t frames);          // totals so far
    void playedMore(uint32_t pid, std::string_view name, double seconds, uint64_t frames);      // added since the last call
    void addSlow(uint32_t pid, std::string_view name, int64_t end, double ms, double usualMs);
    void addCapture(SessionCapture capture);

    bool empty() const { return slow.empty() && captures.empty(); }
    bool isSlow(double ms, double usualMs) const { return ms > slowMs && ms > slowRatio * usualMs && ms < kPauseMs; }
    int64_t lastMoment() const;         // the last one that the session knows anything about
    double seconds(int64_t moment) const { return frequency > 0 ? (double)(moment - began) / (double)frequency : 0; }

private:
    SessionGame* game(uint32_t pid, std::string_view name);
};

std::string writeSession(const PlaySession& session);
constexpr size_t kMostSessionBytes = 16 << 20;
Result<PlaySession> readSession(std::string_view text);     // all or nothing: with a part missing, the figures would be wrong
}
