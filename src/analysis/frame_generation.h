#pragma once
#include "model/trace.h"
#include <string>
#include <string_view>

// Frames that the game did not render: XeSS, FSR and DLSS frame generation, and AMD Fluid Motion Frames. They make motion
// look smoother but do not make the game respond any faster, so they must not count in the frames per second of the game.
namespace kprof
{
enum class GenerationState : uint8_t { Unknown, No, Possible, Yes };
// DLSS does not mark its frames. It is deduced when more frames were presented than the game says it started.
enum class GenerationKind : uint8_t { None, Xess, Fsr, Afmf, Dlss };

struct FrameGeneration
{
    GenerationState state = GenerationState::Unknown;
    GenerationKind kind = GenerationKind::None;
    uint64_t rendered = 0;              // by the game; 0 if not known
    uint64_t presented = 0;             // rendered and generated
    // The capture says which frames were generated, so the frame times only count the rendered ones.
    bool toldApart = false;

    double multiplier() const { return rendered ? (double)presented / (double)rendered : 1; }
};
FrameGeneration detectFrameGeneration(const Trace& trace, uint32_t process);

std::string_view generationName(GenerationKind kind);       // "" for None
std::string generationText(const FrameGeneration& generation);   // one sentence; empty if there is nothing to say
}
