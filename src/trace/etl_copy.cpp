#include "trace/etl_copy.h"
#include "base/etl_format.h"
#include "base/text.h"
#include "trace/raw_events.h"

#include <evntcons.h>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>

// Copying all the buffers of a trace and writing a few more at the end is enough to add events. The new
// buffers are not written by a session of Windows because it would give the events the current time, by
// the clock of this PC, and the trace may come from another one.
namespace kprof
{
namespace
{
constexpr size_t kLargestEvent = 60'000;                // Windows allows 64 KB, headers included
constexpr size_t kChunk = 4 << 20;

std::unexpected<Error> notWritten(const std::filesystem::path& file, DWORD error) { return fail("Could not write " + narrow(file.wstring()) + ": " + describeWin32(error)); }

bool seek(HANDLE file, uint64_t offset) { return SetFilePointerEx(file, LARGE_INTEGER{ .QuadPart = (LONGLONG)offset }, nullptr, FILE_BEGIN); }

bool read(HANDLE file, void* data, size_t size)
{
    DWORD done = 0;
    return ReadFile(file, data, (DWORD)size, &done, nullptr) && (done == size || (SetLastError(ERROR_HANDLE_EOF), false));
}

bool write(HANDLE file, const void* data, size_t size)
{
    DWORD done = 0;
    return WriteFile(file, data, (DWORD)size, &done, nullptr) && done == size;
}

// A new file with a temporary name. Windows deletes it when it is closed, even if the program is killed, unless it is kept.
class PartialFile
{
public:
    explicit PartialFile(const std::filesystem::path& target)
    {
        const std::wstring name = target.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".part";
        file_ = UniqueHandle(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (file_) setTemporary(true);
    }
    ~PartialFile() { if (file_ && !kept_) setTemporary(true); }
    PartialFile(const PartialFile&) = delete;
    PartialFile& operator=(const PartialFile&) = delete;

    HANDLE get() const { return file_.get(); }
    explicit operator bool() const { return (bool)file_; }

    // Without `replace` it fails if there is already a file with that name.
    bool keepAs(const std::filesystem::path& target, bool replace)
    {
        const std::wstring name = target.wstring();
        std::vector<std::byte> storage(sizeof(FILE_RENAME_INFO) + name.size() * sizeof(wchar_t));
        auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
        rename->ReplaceIfExists = replace;
        rename->FileNameLength = (DWORD)(name.size() * sizeof(wchar_t));
        memcpy(rename->FileName, name.c_str(), name.size() * sizeof(wchar_t));
        return kept_ = setTemporary(false) && SetFileInformationByHandle(file_.get(), FileRenameInfo, rename, (DWORD)storage.size());
    }

private:
    bool setTemporary(bool temporary)
    {
        FILE_DISPOSITION_INFO info{ temporary };
        return SetFileInformationByHandle(file_.get(), FileDispositionInfo, &info, sizeof(info));
    }

    UniqueHandle file_;
    bool kept_ = false;
};

// Fills buffers with events and writes each one when it is full.
class BufferWriter
{
public:
    BufferWriter(HANDLE file, size_t bufferSize, int64_t time, uint16_t session, uint64_t first)
        : file_(file), buffer_(bufferSize), time_(time), session_(session), next_(first) {}

    bool add(const GUID& provider, const EVENT_DESCRIPTOR& kind, std::span<const uint8_t> data)
    {
        const size_t size = etl::aligned(sizeof(EVENT_HEADER) + data.size());
        if (used_ + size > buffer_.size() && !flush()) return false;
        const EVENT_HEADER header = ownEventHeader(provider, kind, time_, data.size());
        memcpy(buffer_.data() + used_, &header, sizeof(header));
        if (!data.empty()) memcpy(buffer_.data() + used_ + sizeof(header), data.data(), data.size());
        used_ += size;
        return true;
    }

    bool flush()
    {
        if (used_ == sizeof(etl::BufferHeader)) return true;
        completeRawBuffer({ .bytes = buffer_, .used = (uint32_t)used_, .time = time_, .cpu = 0, .session = session_ }, next_++);
        const bool done = write(file_, buffer_.data(), buffer_.size());
        std::ranges::fill(buffer_, uint8_t{ 0 });
        used_ = sizeof(etl::BufferHeader);
        ++written_;
        return done;
    }

    uint32_t written() const { return written_; }

private:
    HANDLE file_;
    std::vector<uint8_t> buffer_;
    size_t used_ = sizeof(etl::BufferHeader);
    int64_t time_;
    uint16_t session_;
    uint64_t next_;                     // number of the next buffer
    uint32_t written_ = 0;
};
}

Result<EtlCopy> EtlCopy::open(const std::filesystem::path& source)
{
    EtlCopy copy;
    copy.path_ = source;
    copy.file_ = UniqueHandle(CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    LARGE_INTEGER size{};
    if (!copy.file_ || !GetFileSizeEx(copy.file_.get(), &size)) return fail("Could not open the trace: " + describeWin32(GetLastError()));
    copy.size_ = (uint64_t)size.QuadPart;
    const TRACE_LOGFILE_HEADER& header = copy.header_;
    if (!seek(copy.file_.get(), offsetof(etl::BufferHeader, session)) || !read(copy.file_.get(), &copy.session_, sizeof(copy.session_))
        || !seek(copy.file_.get(), etl::kFileHeaderOffset) || !read(copy.file_.get(), &copy.header_, sizeof(header)) || !etl::isSupported(header))
        return fail("Nothing can be added to this trace: its format is not the expected one.");
    if (header.LogFileMode & EVENT_TRACE_COMPRESSED_MODE) return fail("Nothing can be added to a compressed trace.");
    if (copy.size_ % header.BufferSize) return fail("Nothing can be added to this trace: it is cut short.");
    return copy;
}

size_t EtlCopy::largestEvent() const { return std::min(kLargestEvent, ((size_t)header_.BufferSize - sizeof(etl::BufferHeader) - sizeof(EVENT_HEADER)) & ~size_t{ 7 }); }

Result<uint64_t> EtlCopy::write(const std::filesystem::path& target, const GUID& provider, const EVENT_DESCRIPTOR& kind,
    std::span<const std::vector<uint8_t>> events, const Options& options) const
{
    std::error_code error;
    const std::filesystem::path path = std::filesystem::absolute(target, error);
    if (error) return fail("Not a valid name for a file: " + narrow(target.wstring()));
    if (std::filesystem::equivalent(path, path_, error)) return fail("The copy cannot replace the capture itself: choose another name.");
    if (!options.replace && std::filesystem::exists(path, error)) return fail("There is already a file with that name: " + narrow(path.wstring()));
    if (std::ranges::any_of(events, [&](const auto& data) { return data.size() > largestEvent(); })) return fail("An event is too long.");

    PartialFile out(path);
    if (!out) return notWritten(path, GetLastError());

    const size_t bufferSize = header_.BufferSize, chunk = std::max(kChunk / bufferSize, size_t{ 1 }) * bufferSize;
    std::vector<uint8_t> bytes((size_t)std::min<uint64_t>(chunk, size_));
    int64_t last = 0;
    if (!seek(file_.get(), 0)) return fail("Could not read the trace: " + describeWin32(GetLastError()));
    for (uint64_t offset = 0; offset < size_;)
    {
        if (options.stop.stop_requested()) return fail("Canceled.");
        const size_t size = (size_t)std::min<uint64_t>(bytes.size(), size_ - offset);
        if (!read(file_.get(), bytes.data(), size)) return fail("Could not read the trace: " + describeWin32(GetLastError()));
        if (!kprof::write(out.get(), bytes.data(), size)) return notWritten(path, GetLastError());
        for (size_t buffer = 0; buffer < size; buffer += bufferSize)
        {
            int64_t time = 0;
            memcpy(&time, bytes.data() + buffer + offsetof(etl::BufferHeader, time), sizeof(time));
            last = std::max(last, time);
        }
        offset += size;
        if (options.progress) options.progress((double)offset / (double)size_);
    }

    BufferWriter writer(out.get(), bufferSize, last, session_, size_ / bufferSize);
    for (const std::vector<uint8_t>& data : events)
        if (!writer.add(provider, kind, data)) return notWritten(path, GetLastError());
    if (!writer.flush()) return notWritten(path, GetLastError());

    // The count is raised by the new buffers only: if the original was missing some, the copy still shows it.
    TRACE_LOGFILE_HEADER header = header_;
    header.BuffersWritten += writer.written();
    if (!seek(out.get(), etl::kFileHeaderOffset) || !kprof::write(out.get(), &header, sizeof(header)) || !out.keepAs(path, options.replace)) return notWritten(path, GetLastError());
    return size_ + (uint64_t)writer.written() * bufferSize;
}
}
