#pragma once
#include <iterator>
#include <string_view>

namespace kprof
{
// The optional parts of a recording. Each one can be turned on or off in the window, in the messages to the recorder and in the
// console, and all three take the list from here.
struct CaptureExtras
{
    bool network = true;        // how much traffic each program has
    bool files = true;          // every call to the file system, even those that never reach a disk
    bool input = true;          // when the mouse moved and when a program noticed. Never the keyboard
    bool waits = true;          // the stack of each context switch, which tells in which function a thread waited. It takes a good part of the CPU time of a recording
    bool allocations = false;   // memory requests with their stack. Some programs make thousands per second

    bool operator==(const CaptureExtras&) const = default;
};

struct CaptureExtra
{
    bool CaptureExtras::*on;
    std::string_view key;       // in the messages to the recorder and in the settings
    std::wstring_view option;   // in the console. It switches the default value
};
inline constexpr CaptureExtra kCaptureExtras[] = {
    { &CaptureExtras::network, "network", L"--no-network" },
    { &CaptureExtras::files, "filecalls", L"--no-file-calls" },
    { &CaptureExtras::input, "input", L"--no-input" },
    { &CaptureExtras::waits, "waits", L"--no-waits" },
    { &CaptureExtras::allocations, "allocations", L"--allocations" } };
static_assert(std::size(kCaptureExtras) == sizeof(CaptureExtras));     // every member is in the list

constexpr CaptureExtras noExtras()
{
    CaptureExtras none;
    for (const CaptureExtra& extra : kCaptureExtras) none.*extra.on = false;
    return none;
}
}
