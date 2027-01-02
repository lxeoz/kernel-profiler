#pragma once
#include "base/capture_extras.h"
#include "remote/hotkey.h"
#include "remote/message.h"

#include <cstdint>

namespace kprof::remote
{
// How to record. The folder is not here on purpose: it is fixed when the recorder starts, with the
// user's permission, and nothing that arrives later can change where it writes.
struct RecordingSettings
{
    bool memory = false;            // keep only the latest seconds, instead of everything
    std::string profile = "diagnose";
    uint32_t hertz = 1000;
    bool counters = false;          // hardware counters
    CaptureExtras extras;           // only with "diagnose"
    uint32_t delay = 0;             // seconds from the order to the start
    uint32_t seconds = 300;         // to a file; 0 = until stopped
    bool stopWithGame = true;

    uint32_t megabytes = 256;       // in memory
    bool automatic = true;          // in memory: save by itself after a stutter
    double slowMs = 25, slowRatio = 2.5;    // what a stutter is: longer than both
    uint32_t snapshots = 20;        // at most this many by itself
    uint32_t folderGb = 50;         // what all captures together may take up; 0 = no limit

    Hotkey record{ true, true, false, "F10" }, save{ true, true, false, "F9" }, mark{ true, true, false, "F11" };

    bool operator==(const RecordingSettings&) const = default;
};

constexpr uint32_t kMinHertz = 100, kMaxHertz = 8000, kMinMegabytes = 64, kMaxMegabytes = 4096;

Message toMessage(std::string verb, const RecordingSettings& settings);
// Overwrites what the message brings. False, leaving `settings` alone, if anything is not valid.
bool apply(const Message& message, RecordingSettings& settings);

enum class Stage : uint8_t { Idle, Countdown, Recording, Saving };
enum class SavedBecause : uint8_t { Stopped, Hotkey, Stutter, TimeLimit, GameClosed, SizeLimit };
enum class HotkeyState : uint8_t { Off, Working, Taken };
// Whether the frames are followed live while they are recorded. When it is Off, the game is not known either.
enum class Following : uint8_t { Starting, Working, Off, Failed };

const char* nameOf(Stage value);
const char* nameOf(SavedBecause value);
const char* nameOf(HotkeyState value);
const char* nameOf(Following value);

// What has been seen of a game so far. If it is closed and opened again, it counts as another one with the same name.
struct PlayedGame
{
    uint32_t process = 0;           // PID
    double seconds = 0;             // in which its frames were followed
    uint64_t frames = 0;
};

// About once per second while recording.
struct LiveStatus
{
    Following following = Following::Starting;
    std::string game;               // empty = no game is showing frames, if they are being followed
    PlayedGame played;              // the same game, since the recording started; process = 0 if there is none
    double fps = 0;
    double typicalMs = 0, worstMs = 0;      // of the last second
    std::vector<float> recentMs;            // the longest frame of each slice of the last second; 0 = none
    uint64_t bytes = 0;             // on disk
    uint32_t lost = 0;              // events
    uint32_t saved = 0;             // by itself, in memory
    bool spent = false;             // it has reached the limit, and saves no more by itself
    uint32_t marks = 0;             // moments that the user has marked
    std::optional<double> left;     // seconds until it stops by itself
};
constexpr size_t kSlicesPerSecond = 10;

// The frames of a game that took too long since the last message, whether they were saved or not.
struct SlowFrames
{
    static constexpr size_t kMost = 200;        // in one message
    struct Frame
    {
        int64_t end = 0;            // as QueryPerformanceCounter gives it
        double ms = 0, usualMs = 0;
    };
    uint32_t process = 0;
    std::string game;
    std::vector<Frame> frames;
};

struct SavedCapture
{
    std::string file;               // only the name: both sides know the folder
    SavedBecause because = SavedBecause::Stopped;
    std::string game;
    double seconds = 0;             // 0 = unknown
    double slowMs = 0;              // the frame that caused it, with Stutter
    uint32_t process = 0;           // of the game; 0 = there was none
    int64_t until = 0;              // in memory: the last moment it holds, as QueryPerformanceCounter gives it
    std::string warning;            // the file is usable, but something is missing
};

// The result of a recording in memory, sent when it ends.
struct WatchSummary
{
    double followed = 0;            // seconds in which there was a game whose frames were followed
    std::string game;               // empty if there was none, or several
    Following following = Following::Starting;
    bool automatic = true;          // it was set to save by itself
    double slowMs = 0, slowRatio = 0;       // the rule for a stutter: longer than both
    uint32_t slow = 0;              // stutters
    uint32_t saved = 0;             // files, both automatic and asked for
    uint32_t failed = 0;            // files that could not be saved
    bool missed = false;            // some frames were not seen
};

// What a recorder that died left behind. The next one cleans it up when it starts, or when asked to.
struct Recovered
{
    enum class State : uint8_t { Nothing, Undone, Live, Failed };
    State state = State::Nothing;   // Live: another recording is running, so nothing was touched
    bool recording = false;         // it was still recording
    std::string file;               // where; empty if it was in memory or in another folder
    bool rate = false;              // the sampling of Windows, which is set for the whole PC, had to be restored
    uint32_t captures = 0;          // captures that could not be opened, and have been repaired
};
const char* nameOf(Recovered::State value);

// The first message of the recorder. It brings its version because somebody may have updated only one of the two programs, and then
// each could ignore part of what the other says.
Message readyMessage();
bool sameVersion(const Message& ready);         // false too if it does not say which

// Something for the user to read. With `goesOn` the recording continues, but something is missing from it.
struct Problem
{
    std::string text;
    bool goesOn = false;
};

Message toMessage(const LiveStatus& status);
Message toMessage(const SlowFrames& slow);
Message toMessage(const SavedCapture& saved);
Message toMessage(const WatchSummary& summary);
Message toMessage(const Recovered& recovered);
Message toMessage(const Problem& problem);
std::optional<LiveStatus> liveStatus(const Message& message);
std::optional<SlowFrames> slowFrames(const Message& message);
std::optional<SavedCapture> savedCapture(const Message& message);
std::optional<WatchSummary> watchSummary(const Message& message);
std::optional<Recovered> recovered(const Message& message);
std::optional<Problem> problem(const Message& message);

template <class Enum> std::optional<Enum> valueOf(const Message& message, std::string_view key, Enum last)
{
    const std::string* text = message.find(key);
    for (int i = 0; text && i <= (int)last; ++i)
        if (*text == nameOf((Enum)i)) return (Enum)i;
    return std::nullopt;
}
}
