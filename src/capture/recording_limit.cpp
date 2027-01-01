#include "capture/recording_limit.h"

#include <algorithm>

namespace kprof
{
namespace
{
constexpr uint64_t kMegabyte = 1 << 20, kGigabyte = 1 << 30;
constexpr uint64_t kSmallest = 256 * kMegabyte;
constexpr uint64_t kMinReserve = kGigabyte, kMaxReserve = 10 * kGigabyte;
// A larger trace could not be opened: loading it needs more memory than it takes on disk.
constexpr uint64_t kLargest = 64 * kGigabyte;
// Several times the highest rate measured, 11 MB/s per CPU with all of them switching threads nonstop,
// so that a recording with a set duration never reaches the limit.
constexpr uint64_t kPerCpuAndSecond = 64 * kMegabyte;
}

std::optional<RecordingLimit> recordingLimit(uint64_t available, uint64_t diskSize, uint32_t cpus,
    std::optional<std::chrono::milliseconds> duration, std::optional<uint64_t> maxBytes)
{
    // On an almost full disk a short recording is still possible, but it never takes more than half.
    const uint64_t reserve = std::min(std::clamp(diskSize / 50, kMinReserve, kMaxReserve), available / 2);
    if (available - reserve < kSmallest) return std::nullopt;

    uint64_t hard = std::min(available - reserve, kLargest);
    if (duration) hard = std::min(hard, kGigabyte + (uint64_t)duration->count() * cpus * kPerCpuAndSecond / 1000);
    if (maxBytes) hard = std::min(hard, *maxBytes);
    if (hard < kSmallest) return std::nullopt;
    // Enough for what is written between two checks and for the buffers still in memory.
    return RecordingLimit{ hard, hard - std::min(hard / 4, kGigabyte), reserve };
}
}
