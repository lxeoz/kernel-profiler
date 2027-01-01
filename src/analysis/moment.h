#pragma once
#include "analysis/game_study.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// A piece of a capture around one frame, to send only that part.
namespace kprof
{
// "This is 10.0 s of a capture of 63.2 s, ..." Empty if the capture is whole.
std::string pieceText(const Trace& trace);

struct Moment
{
    uint32_t frame = kNoIndex;              // in Graphics::frames
    bool slow = false;                      // false if the capture has no slow frames and this is the longest one
    int64_t start = 0, length = 0;          // of the frame
    Piece piece;
};

// Around that frame or, without one, around the worst slow frame of the main swap chain. Empty if there are no frames.
// seconds: how much to keep on each side, within the limits of the capture.
std::optional<Moment> momentOf(const Trace& trace, const GameStudy& study, std::optional<uint32_t> frame, double seconds);
// The slow frame at that time, or the nearest one.
std::optional<uint32_t> slowFrameNear(const GameStudy& study, int64_t time);

// PIDs of the program and of all the programs that its frames in the piece waited for or that took the CPU from it.
std::vector<uint32_t> programsBehind(const Trace& trace, const GameStudy& study, const Piece& piece, FrameNamer& namer);

// The explanation of a frame, to check that the piece still gives the same one as the whole capture.
struct Explanation
{
    bool slow = false;
    std::string text;                       // "waited for the disk: loader of game.exe (1234), 43.1 ms"; empty if it was not slow
    CauseCategory category = CauseCategory::Unknown;
    SegmentKind what = SegmentKind::Unknown;
    uint32_t pid = 0, tid = 0;              // of the culprit, if there is one
    uint8_t doubts = 0;
    double lateMs = 0, causeMs = 0;
};
Explanation explanationOf(const Trace& trace, const GameStudy& study, int64_t presentStart, FrameNamer& namer);
// The same cause, with the same doubts and about the same time. The time can vary a little, because near the edges a
// piece has fewer normal frames to compare with.
bool sameExplanation(const Explanation& a, const Explanation& b);

// Slow frames in the piece, without the one of the moment.
size_t otherSlowFrames(const GameStudy& study, const Moment& moment);
}
