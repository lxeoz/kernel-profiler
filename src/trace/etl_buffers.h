#pragma once
#include "base/error.h"
#include "base/unique_handle.h"
#include "trace/raw_events.h"

#include <windows.h>
#include <evntrace.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stop_token>
#include <utility>
#include <vector>

// Reads and writes an .etl buffer by buffer, to copy only some of its events to another one.
namespace kprof
{
// The errors of whoever uses this.
std::unexpected<Error> unexpectedFormat();
std::unexpected<Error> canceled();

// Fills `bytes` from that place of the file. False if they are not all there.
bool readAt(HANDLE file, uint64_t offset, std::span<uint8_t> bytes);

class EtlSource
{
public:
    // Fails if the file does not have the expected format. One that was cut short is fine: what is left of it is good.
    Result<void> open(const std::filesystem::path& path);

    const TRACE_LOGFILE_HEADER& header() const { return header_; }
    HANDLE handle() const { return file_.get(); }
    // The buffer that describes the file. Valid until the next call.
    std::optional<RawBuffer> first();
    // The other buffers, by time. The handler returns false if it could not understand one, which ends with an error. `progress` receives 0 to 1.
    Result<void> forEach(const std::stop_token& stop, const std::function<void(double)>& progress, const std::function<bool(const RawBuffer&)>& handler);

private:
    struct Place { int64_t time; uint64_t index; };

    UniqueHandle file_;
    TRACE_LOGFILE_HEADER header_{};
    std::vector<Place> order_;
    std::vector<uint8_t> bytes_;
};

// A new trace, deleted at the end unless it is kept. Each session and CPU fills a buffer of its own, as in Windows, and buffers go
// to the file as they fill up. That leaves them out of order, so the file has to be marked as recorded in memory: then Windows sorts
// them when it reads it.
class EtlTarget
{
public:
    explicit EtlTarget(size_t bufferSize) : bufferSize_(bufferSize) {}
    EtlTarget(const EtlTarget&) = delete;
    EtlTarget& operator=(const EtlTarget&) = delete;
    ~EtlTarget();

    Result<void> open(const std::filesystem::path& path);           // fails if the file exists
    bool add(uint16_t session, uint16_t cpu, int64_t time, std::span<const uint8_t> event);
    // Writes what is pending and the first buffer. `first` has its header and its events, without the count of buffers.
    bool finish(std::span<const uint8_t> first);
    void keep() { kept_ = true; }

    HANDLE handle() const { return file_.get(); }
    size_t bufferSize() const { return bufferSize_; }
    int64_t last() const { return last_; }                          // time of the latest event
    uint64_t bytes() const { return written_ * bufferSize_; }
    uint64_t events() const { return events_; }

private:
    struct Open { std::vector<uint8_t> bytes; size_t used = 0; int64_t last = 0; };

    bool writeAt(uint64_t offset, std::span<const uint8_t> bytes);
    bool flush(uint16_t session, uint16_t cpu, Open& open);

    UniqueHandle file_;
    std::map<std::pair<uint16_t, uint16_t>, Open> open_;            // by session and CPU
    size_t bufferSize_;
    uint64_t written_ = 1;                                          // buffers; the first one is written last
    uint64_t events_ = 0;
    int64_t last_ = 0;
    bool kept_ = false;
};
}
