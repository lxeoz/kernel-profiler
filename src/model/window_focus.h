#pragma once
#include <cstdint>
#include <vector>

// Which program the user had in front while recording: the one that gets the keyboard.
namespace kprof
{
struct FocusChange
{
    int64_t time = 0;
    uint32_t before = UINT32_MAX, now = UINT32_MAX;     // indices into Trace::processes; UINT32_MAX = none
};
// By time. Windows only tells when it changes, so an empty list does not say which one was in front.
using FocusChanges = std::vector<FocusChange>;
}
