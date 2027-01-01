#pragma once
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

// Follows the frames of the programs that are drawing, while recording. To take very little work it only
// looks at when each frame is presented; why one was late is found later, by analyzing the capture.
namespace kprof
{
struct LivePresent
{
    uint32_t process = 0;           // PID
    uint64_t surface = 0;           // its swap chain; 0 if unknown
    int64_t time = 0;               // QPC
    bool runtime = false;           // from DXGI or D3D9; otherwise from the kernel, which sees every graphics API
};

struct ProgramPace
{
    uint32_t process = 0;
    uint32_t frames = 0;            // presented in the last seconds, on its busiest surface
    bool steady = false;            // it draws without breaks. A chat or an editor draws in bursts, when something changes
    bool fillsScreen = false;
};
// Which of those programs is the game: the one that fills the screen or, if none does, the steady one that
// shows the most frames. `current`, the game so far, is only replaced by one that is clearly ahead. Empty if there is none.
std::optional<uint32_t> chooseGame(std::span<const ProgramPace> programs, uint32_t current = 0);

struct SlowFrameRule
{
    // A slow frame exceeds both. Stricter than the analysis of a capture: here a false alarm costs a file.
    double ratio = 2.5;             // times the typical frame
    double minMs = 25;
    double pauseMs = 2000;          // from here on it is not a stutter but a pause: loading, a menu, a hidden window
};

struct LiveSlowFrame
{
    uint32_t process = 0;
    int64_t end = 0;                // when it was finally presented
    double ms = 0, typicalMs = 0;
};

struct LiveSecond
{
    uint32_t process = 0;           // the game; 0 = none
    double fps = 0, typicalMs = 0, worstMs = 0;
    std::vector<float> slicesMs;    // the longest frame in each slice of the second; 0 = none
};

class LiveFrames
{
public:
    LiveFrames(int64_t frequency, SlowFrameRule rule = {}) : frequency_(frequency), rule_(rule) {}

    // For programs that are not games: this program's window, and the compositor, which presents everybody's frames.
    // The PID is forgotten once it stops presenting, because Windows can give it to another program: if it is back
    // in programs(), the caller has to check it again.
    void ignore(uint32_t process);

    // The frames of each program come in time order. If this one belongs to the game, on the surface being followed, and
    // was slow, returns it.
    std::optional<LiveSlowFrame> add(const LivePresent& present);
    // Chooses the game again from what was presented in the last seconds. fillScreen: programs whose window fills a screen.
    uint32_t updateGame(int64_t now, const std::unordered_set<uint32_t>& fillScreen = {});
    uint32_t game() const { return game_; }
    // How many frames the game has presented, on the surface being followed, since the last call or since it was chosen.
    uint64_t takeFrames() { return std::exchange(gameFrames_, 0); }
    // The programs seen lately, to find out their names.
    std::vector<uint32_t> programs() const;
    // The second before `now`.
    LiveSecond lastSecond(int64_t now, size_t slices) const;

private:
    struct Frame { int64_t end = 0; double ms = 0; };
    struct Surface
    {
        int64_t first = 0, last = 0;
        std::deque<Frame> frames;   // the last kKept
    };
    struct Program
    {
        std::map<uint64_t, Surface> surfaces;
        bool runtime = false;
    };
    static constexpr size_t kKept = 2000, kForPace = 61, kNeeded = 30, kMaxPrograms = 256, kMaxSurfaces = 32;

    const std::pair<const uint64_t, Surface>* busiest(const Program& program, int64_t since) const;
    static double typical(const std::deque<Frame>& frames);
    bool steady(const std::deque<Frame>& frames, int64_t since, int64_t now) const;
    bool replacesFollowed(const Program& program, const Surface& surface, int64_t now) const;

    int64_t frequency_;
    SlowFrameRule rule_;
    std::map<uint32_t, Program> programs_;
    std::map<uint32_t, int64_t> ignored_;      // PID -> when it last presented
    uint32_t game_ = 0;
    uint64_t gameSurface_ = 0;      // the one being followed: a game can have others, for a tool window or an embedded web page
    uint64_t gameFrames_ = 0;
};
}
