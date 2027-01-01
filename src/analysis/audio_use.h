#pragma once
#include "model/trace.h"

#include <string>
#include <vector>

// Sound dropouts: which program each one belongs to, and how to describe them. Shared by the console, the window and
// the findings.
namespace kprof
{
// The cuts of one program, or those of the Windows mixer, which affect every program.
struct SoundCuts
{
    AudioGapKind kind = AudioGapKind::ProgramLate;
    uint32_t process = kNoIndex;        // see AudioGap
    std::vector<uint32_t> gaps;         // in Audio::gaps, by time
    uint32_t longest = 0;               // in Audio::gaps
};
// The cuts of `first` come first, then those of Windows, and then the other programs by number of cuts.
std::vector<SoundCuts> soundCuts(const Trace& trace, uint32_t first = kNoIndex);

// A longer gap usually means that the program had nothing to play, so it does not count as a cut. Neither do gaps in
// the sounds that this program makes while it records.
bool isSoundCut(const Trace& trace, const AudioGap& gap);

int64_t soundTime(const Trace& trace);      // time with sound from any program except this one
int64_t soundTime(const Trace& trace, uint32_t process);

std::string cutLengthText(const Trace& trace, const AudioGap& gap);     // "72 ms", "10.0 ms or less"
std::string cutsText(const Trace& trace, const SoundCuts& cuts);        // "cut 3 times, up to 72 ms"
// Why there are no cuts to show: there were none, nothing was playing or it was not recorded.
std::string noCutsText(const Trace& trace);
}
