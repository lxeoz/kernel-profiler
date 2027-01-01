#pragma once

// Names of the ETW sessions that this program opens. If it is killed they stay open, and the next capture finds them by name.
namespace kprof
{
inline constexpr wchar_t kSessionName[] = L"Kernel-Profiler";                     // the recording
inline constexpr wchar_t kInventorySessionName[] = L"Kernel-Profiler-Inventory";  // what existed at the time of a snapshot
inline constexpr wchar_t kLiveSessionName[] = L"Kernel-Profiler-Live";            // only the frames being presented, as they happen
inline constexpr wchar_t kNetworkSessionName[] = L"Kernel-Profiler-Network";      // these three are only heard in memory: the traffic,
inline constexpr wchar_t kInputSessionName[] = L"Kernel-Profiler-Input";          // the input,
inline constexpr wchar_t kGraphicsSessionName[] = L"Kernel-Profiler-Graphics";    // and what programs open and close in the graphics cards

// All except the recording.
inline constexpr const wchar_t* kHelperSessions[] = { kLiveSessionName, kNetworkSessionName, kInputSessionName, kGraphicsSessionName, kInventorySessionName };
}
