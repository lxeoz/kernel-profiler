#pragma once
#include "analysis/frame_blame.h"

#include <array>
#include <span>
#include <string>
#include <string_view>

// How long each part of a frame took, in games that report it themselves (those with NVIDIA Reflex). The parts of a
// frame can overlap with those of the next one, which the game may already be working on.
namespace kprof
{
enum class GamePart : uint8_t { Simulation, Submit, Present, Count };
std::string_view partName(GamePart part);       // "Simulation"

using PartTimes = std::array<int64_t, (size_t)GamePart::Count>;     // -1 = the game did not report it

class GameSteps
{
public:
    GameSteps(const Trace& trace, uint32_t process);
    bool known() const { return !frames_.empty(); }
    PartTimes of(const GameFrame& frame) const;
    int64_t simulationStart(const GameFrame& frame) const;      // 0 = the game did not report it
    PartTimes usual() const { return usual_; }  // the median of each part

private:
    struct Parts { int64_t simulated = 0, presented = 0; PartTimes times{ -1, -1, -1 }; };
    const Parts* find(const GameFrame& frame) const;

    std::vector<Parts> frames_;                 // sorted by the start of their Present
    PartTimes usual_{ -1, -1, -1 };
};

// "What the game says of this frame: simulation 31.2 ms (usually 4.9 ms)."; empty if the game does not report it.
std::string gamePartsText(const Trace& trace, const SlowFrame& slow);
// The same of several frames together, in Graphics::frames: the median of the parts that clearly took longer. Empty if there are none.
std::string gamePartsText(const Trace& trace, uint32_t process, std::span<const uint32_t> frames);
}
