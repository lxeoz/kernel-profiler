#pragma once
#include "model/schedule.h"
#include <cstdint>
#include <vector>

// When the sound was cut. What was playing is never recorded. Times in QPC ticks.
namespace kprof
{
enum class AudioGapKind : uint8_t
{
    ProgramLate,                    // the Windows mixer needed more sound from a stream, and its program had not delivered it
    MixerLate                       // the mixer itself did not run in time and the speakers ran out, so every program went silent
};

// The time without anything to play. The cut is heard slightly later, because what was already mixed plays first.
struct AudioGap
{
    int64_t t0 = 0, t1 = 0;         // in MixerLate, how long the mixer did not run, which is longer than the silence
    uint32_t process = kNoIndex;    // index into Trace::processes. kNoIndex if unknown, and in MixerLate, which affects every program
    AudioGapKind kind = AudioGapKind::ProgramLate;
    // Sound was missing in only one pass of the mixer. Passes are a few milliseconds apart, so the cut may be much shorter than one.
    bool single = false;
};

// A program had a sound stream open. It may have been playing silence or recording a microphone.
struct AudioStream
{
    int64_t t0 = 0, t1 = 0;
    uint32_t process = kNoIndex;    // unknown for the few programs that use a timer instead of waiting for Windows to ask for sound
};

struct Audio
{
    bool recorded = false;          // if false, an empty list does not mean that there were no gaps
    std::vector<AudioStream> streams;       // by t0
    std::vector<AudioGap> gaps;             // by t0. A stream that simply ended is not a gap
};
}
