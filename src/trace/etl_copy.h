#pragma once
#include "base/error.h"
#include "base/unique_handle.h"

#include <windows.h>
#include <evntrace.h>
#include <evntprov.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <stop_token>
#include <vector>

namespace kprof
{
// Copies a trace and adds events of this program at its end. The rest of the file is copied byte by byte, and
// the new events have the time of its last buffer, so its date, its length and its count of lost events do not
// change. The original is never written.
class EtlCopy
{
public:
    struct Options
    {
        bool replace = false;                       // overwrite an existing file
        std::function<void(double)> progress;       // 0 to 1
        std::stop_token stop;
    };

    static Result<EtlCopy> open(const std::filesystem::path& source);
    size_t largestEvent() const;                    // bytes of data that fit in an event
    // Returns the size of the copy. After a failure or a stop no file is left, not even if the program is killed.
    Result<uint64_t> write(const std::filesystem::path& target, const GUID& provider, const EVENT_DESCRIPTOR& kind,
        std::span<const std::vector<uint8_t>> events, const Options& options) const;

private:
    std::filesystem::path path_;
    UniqueHandle file_;
    uint64_t size_ = 0;
    TRACE_LOGFILE_HEADER header_{};
    uint16_t session_ = 0;
};
}
