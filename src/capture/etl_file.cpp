#include "capture/etl_file.h"
#include "base/etl_format.h"
#include "base/unique_handle.h"

#include <windows.h>
#include <evntrace.h>
#include <algorithm>
#include <vector>

// To join two traces it is enough to copy the buffers of one after those of the other, except the first
// one, which only describes the file (see base/etl_format.h). When Windows reads a trace that was
// recorded in memory, it sorts the buffers by time. One recorded into a file is read as it comes, so only
// later events can follow.
namespace kprof
{
namespace
{
UniqueHandle openFile(const std::filesystem::path& path, DWORD access)
{
    return UniqueHandle(CreateFileW(path.c_str(), access, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
}

bool seek(HANDLE file, LONGLONG offset) { return SetFilePointerEx(file, LARGE_INTEGER{ .QuadPart = offset }, nullptr, FILE_BEGIN); }

bool read(HANDLE file, void* data, DWORD size)
{
    DWORD done = 0;
    return ReadFile(file, data, size, &done, nullptr) && done == size;
}

bool write(HANDLE file, const void* data, DWORD size)
{
    DWORD done = 0;
    return WriteFile(file, data, size, &done, nullptr) && done == size;
}

// 0 if it cannot be read.
LONGLONG bufferTime(HANDLE file, LONGLONG buffer)
{
    LONGLONG time = 0;
    return seek(file, buffer + offsetof(etl::BufferHeader, time)) && read(file, &time, sizeof(time)) ? time : 0;
}

struct TraceFile
{
    TRACE_LOGFILE_HEADER header{};
    LONGLONG size = 0;

    // False if anything looks wrong: then the file must be left alone.
    bool load(HANDLE file)
    {
        LARGE_INTEGER length{};
        if (!GetFileSizeEx(file, &length) || !seek(file, etl::kFileHeaderOffset) || !read(file, &header, sizeof(header))) return false;
        size = length.QuadPart;
        return etl::isSupported(header) && size % header.BufferSize == 0 && header.NumberOfProcessors > 0;
    }
};
}

double snapshotSeconds(const std::filesystem::path& trace)
{
    const UniqueHandle file = openFile(trace, GENERIC_READ);
    TraceFile content;
    if (!file || !content.load(file.get()) || content.header.PerfFreq.QuadPart <= 0) return 0;
    LONGLONG first = MAXLONGLONG, last = 0;
    for (LONGLONG buffer = content.header.BufferSize; buffer < content.size; buffer += content.header.BufferSize)
    {
        const LONGLONG time = bufferTime(file.get(), buffer);
        if (time <= 0) return 0;
        first = std::min(first, time);
        last = std::max(last, time);
    }
    return last > first ? (double)(last - first) / (double)content.header.PerfFreq.QuadPart : 0;
}

Result<void> appendTrace(const std::filesystem::path& trace, const std::filesystem::path& extra)
{
    UniqueHandle target = openFile(trace, GENERIC_READ | GENERIC_WRITE), source = openFile(extra, GENERIC_READ);
    if (!target || !source) return fail(describeWin32(GetLastError()));

    TraceFile to, from;
    if (!to.load(target.get()) || !from.load(source.get()) || to.header.BufferSize != from.header.BufferSize) return fail("unexpected trace format.");
    if (from.size == from.header.BufferSize) return {};         // only its description
    if (!(to.header.LogFileMode & EVENT_TRACE_BUFFERING_MODE))
    {
        const LONGLONG last = bufferTime(target.get(), to.size - to.header.BufferSize), next = bufferTime(source.get(), from.header.BufferSize);
        if (to.size == to.header.BufferSize || last <= 0 || next <= last) return fail("unexpected trace format.");
    }

    const DWORD bufferSize = to.header.BufferSize;
    std::vector<char> buffer(bufferSize);
    bool ok = seek(target.get(), to.size) && seek(source.get(), bufferSize);
    for (LONGLONG offset = bufferSize; ok && offset < from.size; offset += bufferSize)
        ok = read(source.get(), buffer.data(), bufferSize) && write(target.get(), buffer.data(), bufferSize);

    // The header is written last: until then the original trace is still valid.
    if (ok)
    {
        to.header.BuffersWritten += (ULONG)(from.size / bufferSize) - 1;
        to.header.EventsLost += from.header.EventsLost;
        to.header.BuffersLost += from.header.BuffersLost;
        ok = seek(target.get(), etl::kFileHeaderOffset) && write(target.get(), &to.header, sizeof(to.header));
    }
    if (ok) return {};

    const DWORD error = GetLastError();
    if (seek(target.get(), to.size)) SetEndOfFile(target.get());
    return fail(describeWin32(error));
}
}
