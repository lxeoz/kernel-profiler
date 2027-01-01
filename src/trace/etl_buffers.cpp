#include "trace/etl_buffers.h"
#include "base/etl_format.h"
#include "base/text.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace kprof
{
namespace
{
OVERLAPPED placeOf(uint64_t offset)
{
    OVERLAPPED where{};
    where.Offset = (DWORD)offset;
    where.OffsetHigh = (DWORD)(offset >> 32);
    return where;
}
}

std::unexpected<Error> unexpectedFormat() { return fail("This capture cannot be cut: its format is not the expected one."); }
std::unexpected<Error> canceled() { return fail("Canceled."); }

bool readAt(HANDLE file, uint64_t offset, std::span<uint8_t> bytes)
{
    OVERLAPPED where = placeOf(offset);
    DWORD done = 0;
    return ReadFile(file, bytes.data(), (DWORD)bytes.size(), &done, &where) && done == bytes.size();
}

Result<void> EtlSource::open(const std::filesystem::path& path)
{
    file_ = UniqueHandle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    LARGE_INTEGER size{};
    if (!file_ || !GetFileSizeEx(file_.get(), &size)) return fail("Could not open the trace: " + describeWin32(GetLastError()));
    if (!readAt(file_.get(), etl::kFileHeaderOffset, { reinterpret_cast<uint8_t*>(&header_), sizeof(header_) })) return unexpectedFormat();
    if (!etl::isSupported(header_) || header_.PerfFreq.QuadPart <= 0 || (header_.LogFileMode & EVENT_TRACE_COMPRESSED_MODE)) return unexpectedFormat();
    const uint64_t count = (uint64_t)size.QuadPart / header_.BufferSize;
    if (!count) return unexpectedFormat();
    // The buffers of a CPU are written in order, except when they are saved from memory.
    for (uint64_t i = 1; i < count; ++i)
    {
        int64_t time = 0;
        if (!readAt(file_.get(), i * header_.BufferSize + offsetof(etl::BufferHeader, time), { reinterpret_cast<uint8_t*>(&time), sizeof(time) })) return unexpectedFormat();
        order_.push_back({ time, i });
    }
    std::ranges::stable_sort(order_, {}, &Place::time);
    bytes_.resize(header_.BufferSize);
    return {};
}

std::optional<RawBuffer> EtlSource::first() { return readAt(file_.get(), 0, bytes_) ? readRawBuffer(bytes_) : std::nullopt; }

Result<void> EtlSource::forEach(const std::stop_token& stop, const std::function<void(double)>& progress, const std::function<bool(const RawBuffer&)>& handler)
{
    for (size_t i = 0; i < order_.size(); ++i)
    {
        if (stop.stop_requested()) return canceled();
        if (!readAt(file_.get(), order_[i].index * header_.BufferSize, bytes_)) return fail("Could not read the trace: " + describeWin32(GetLastError()));
        const auto buffer = readRawBuffer(bytes_);
        if (!buffer || !handler(*buffer)) return unexpectedFormat();
        if (progress) progress((double)(i + 1) / (double)order_.size());
    }
    return {};
}

Result<void> EtlTarget::open(const std::filesystem::path& path)
{
    file_ = UniqueHandle(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file_) return fail("Could not write " + narrow(path.wstring()) + ": " + describeWin32(GetLastError()));
    return {};
}

EtlTarget::~EtlTarget()
{
    FILE_DISPOSITION_INFO gone{ TRUE };
    if (file_ && !kept_) SetFileInformationByHandle(file_.get(), FileDispositionInfo, &gone, sizeof(gone));
}

bool EtlTarget::add(uint16_t session, uint16_t cpu, int64_t time, std::span<const uint8_t> event)
{
    Open& open = open_[{ session, cpu }];
    const size_t size = etl::aligned(event.size());
    // Windows expects the events of a buffer in time order.
    if (!open.bytes.empty() && (open.used + size > bufferSize_ || time < open.last) && !flush(session, cpu, open)) return false;
    if (open.bytes.empty()) open.bytes.resize(bufferSize_), open.used = sizeof(etl::BufferHeader);
    if (open.used + size > bufferSize_) return false;
    memcpy(open.bytes.data() + open.used, event.data(), event.size());
    open.used += size;
    open.last = std::max(open.last, time);
    last_ = std::max(last_, time);
    ++events_;
    return true;
}

bool EtlTarget::finish(std::span<const uint8_t> first)
{
    for (auto& [who, open] : open_)
        if (!open.bytes.empty() && !flush(who.first, who.second, open)) return false;
    if (first.size() < etl::kFileHeaderOffset + sizeof(TRACE_LOGFILE_HEADER) || first.size() > bufferSize_) return false;
    std::vector<uint8_t> bytes(first.begin(), first.end());
    const auto count = (ULONG)written_;
    memcpy(bytes.data() + etl::kFileHeaderOffset + offsetof(TRACE_LOGFILE_HEADER, BuffersWritten), &count, sizeof(count));
    bytes.resize(bufferSize_, etl::kUnusedByte);
    etl::BufferHeader header;
    memcpy(&header, bytes.data(), sizeof(header));
    header.size = (uint32_t)bufferSize_;
    header.setUsed(first.size());
    header.number = 0;
    memcpy(bytes.data(), &header, sizeof(header));
    return writeAt(0, bytes);
}

bool EtlTarget::writeAt(uint64_t offset, std::span<const uint8_t> bytes)
{
    OVERLAPPED where = placeOf(offset);
    DWORD done = 0;
    return WriteFile(file_.get(), bytes.data(), (DWORD)bytes.size(), &done, &where) && done == bytes.size();
}

bool EtlTarget::flush(uint16_t session, uint16_t cpu, Open& open)
{
    completeRawBuffer({ .bytes = open.bytes, .used = (uint32_t)open.used, .time = open.last, .cpu = cpu, .session = session }, written_);
    if (!writeAt(written_++ * bufferSize_, open.bytes)) return false;
    open = {};
    return true;
}
}
