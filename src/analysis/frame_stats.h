#pragma once
#include "analysis/game_steps.h"
#include "analysis/gpu_tasks.h"
#include <array>
#include <optional>
#include <stop_token>

// The figures of all the frames, slow or not: how fast and how even they are, how late they are seen and what kept the game
// from drawing more.
namespace kprof
{
enum class FrameLimit : uint8_t
{
    Unclear,
    Cpu,            // the threads of the game were working
    Gpu,            // the graphics card had no time to spare
    Limiter,        // the game, or something inside it, waited on purpose
    Vsync,          // the frame was ready and was waiting for the screen
    Count
};

struct FrameFacts
{
    FrameWindow window;
    // -1 = not recorded, in all of these.
    int64_t cpuBusy = -1;       // how long the presenting thread was on a CPU
    int64_t gpuBusy = -1;       // how long the graphics card worked for the program
    GpuTaskTimes gpuTasks{ -1, -1, -1, -1, -1 };
    bool gpuAtMost = false;     // gpuBusy is an upper bound
    int64_t latency = -1;       // from the start of the frame until it is seen
    int64_t input = -1;         // from the last mouse movement that it took into account until it is seen; also -1 if there was none
    PartTimes parts{ -1, -1, -1 };
    int64_t motionError = -1;   // how much too soon or too late it was seen. See screen_motion.h
    FrameLimit limit = FrameLimit::Unclear;

    int64_t time() const { return window.t1 - window.t0; }
    bool counts() const { return time() > 0 && !isLeftOut(window.verdict); }    // whether it is in the figures
};

// The frames of a swap chain, by time.
struct FrameSeries
{
    uint32_t process = kNoIndex;
    uint64_t swapChain = 0;
    bool onDemand = false;
    bool limitsKnown = false;           // thread activity was recorded
    bool momentsMarked = false;         // the game itself says which moment each frame shows, which the motion error needs
    std::vector<FrameFacts> frames;
};
FrameSeries measureFrameSeries(const Trace& trace, const FrameSequence& sequence, FrameNamer* namer = nullptr, std::stop_token stop = {});

// In ms. Percentiles are nearest-rank: always a value that really happened.
struct Spread
{
    size_t count = 0;
    double average = 0, median = 0, p95 = 0, p99 = 0, worst = 0;
};
Spread spreadOf(std::vector<double> values);

// Distance between round marks (1, 2 or 5 times a power of ten) that puts about `count` of them in the range. range > 0.
double niceStep(double range, double count);

// How many frames took each time, in bars of the same width. They start at a round figure and end where nearly all the
// frames fit: with room for a single very long one, all the others would be in the same bar.
struct Distribution
{
    double from = 0, step = 0;          // ms
    std::vector<size_t> counts;         // empty if there are no frames
    size_t beyond = 0;                  // longer than the last bar
};
Distribution distributionOf(const std::vector<double>& times, const Spread& spread);

struct SlowShare
{
    int fps = 0;
    size_t frames = 0;                  // the ones slower than that
    double time = 0;                    // their share of the total time, 0 to 1
};

struct ModeStretch
{
    int64_t t0 = 0, t1 = 0;
    PresentMode mode = PresentMode::Unknown;
    size_t frames = 0;
};

struct LimitVerdict
{
    FrameLimit limit = FrameLimit::Unclear;
    std::array<double, (size_t)FrameLimit::Count> shares{};     // of the time; they add up to 1
    // The CPU was busy, but the pace is too even for real work: a limiter that waits in a loop looks like this.
    bool steadyCpu = false;
};

struct FrameStats
{
    size_t frames = 0;                  // without pauses or gaps with nothing to draw
    size_t gaps = 0, stutters = 0;
    size_t away = 0;                    // also left out: the ones drawn while another program was in front of the game
    double seconds = 0;                 // the sum of their lengths
    double averageFps = 0;
    std::optional<double> low1, low01;  // fps; empty with too few frames to have a slowest 1% or 0.1%
    Spread time;
    Distribution distribution;          // of those times
    double variation = 0;               // ms from one frame to the next, on average
    std::vector<SlowShare> slower;
    size_t displayKnown = 0, dropped = 0;
    size_t syncKnown = 0, synced = 0;   // frames that asked to wait for the screen
    size_t ignored = 0;                 // of those, the ones never shown: something did not respect that wait
    size_t tearing = 0;                 // could change the picture halfway through a refresh
    std::vector<ModeStretch> modes;     // by time
    // Of the screen where the game was. Empty if there are different ones and it is not known which one it was.
    std::optional<double> refreshHz, fastestHz;
    bool mainScreen = false;            // the capture only knows the main screen, and the game may have been on another one
    Spread cpu, gpu, latency, input, motion;    // count = 0 if not known
    std::array<Spread, (size_t)GamePart::Count> parts;     // what the game itself says of its frames
    std::array<Spread, (size_t)GpuTask::Count> gpuTasks;
    bool gpuAtMost = false;
    LimitVerdict limit;
};
// Of the frames that ended within [t0, t1].
FrameStats frameStats(const Trace& trace, const FrameSeries& series, int64_t t0 = INT64_MIN, int64_t t1 = INT64_MAX);

// Whether the frames that were measured are the ones that were seen on the screen.
enum class Seen : uint8_t
{
    NotKnown,
    Shown,              // nearly all of them
    Surplus,            // the game draws more than the screen can show, which is not a fault
    Hidden,             // the screen never showed the game
    PartlyHidden,       // the screen did not show the game for some time
    Uneven              // some were lost although the screen had time to show them
};
struct SeenCheck
{
    Seen seen = Seen::NotKnown;
    size_t lost = 0, known = 0;
    double hiddenSeconds = 0;           // in long stretches where no frame was shown
    double share() const { return known ? (double)lost / (double)known : 0; }
    // What was measured is not what was seen on the screen.
    bool misleads() const { return seen == Seen::Hidden || seen == Seen::PartlyHidden || seen == Seen::Uneven; }
};
SeenCheck checkSeen(const Trace& trace, const FrameSeries& series, const FrameStats& stats);

// What is usual in the frames that were not slow.
GpuTaskTimes usualGpuTasks(const FrameSeries& series);
// The kinds of work worth showing. Empty if there is only one, because "GPU busy" already says it.
std::vector<GpuTask> tasksToTell(const FrameStats& stats);

// Average fps of the slowest share of the frames: 0.01 for the "1% low". times: of all of them. Empty if there are fewer
// than 1 / share.
std::optional<double> lowFps(std::vector<double> times, double share);
std::optional<double> refreshRate(const Trace& trace);         // of the main screen
}
