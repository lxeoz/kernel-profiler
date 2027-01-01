#pragma once
#include <chrono>
#include <cstdint>
#include <optional>

namespace kprof
{
// Size limits of a recording to a file, in bytes. The program stops at `soft`. Windows stops the session
// by itself at `hard`, for when the program has been killed. `soft` is lower because a session that
// Windows cuts loses the last buffers of each CPU.
struct RecordingLimit
{
    uint64_t hard = 0, soft = 0;
    uint64_t reserve = 0;           // free space to leave on the disk
};

// Empty if there is not enough room to record, on the disk or within maxBytes.
std::optional<RecordingLimit> recordingLimit(uint64_t available, uint64_t diskSize, uint32_t cpus,
    std::optional<std::chrono::milliseconds> duration, std::optional<uint64_t> maxBytes = {});
}
