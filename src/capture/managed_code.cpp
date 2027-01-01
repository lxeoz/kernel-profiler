#include "capture/managed_code.h"
#include "base/error.h"
#include "base/event_sources.h"
#include "capture/etl_file.h"
#include "capture/graphics_providers.h"
#include "capture/helper_file.h"
#include "capture/session_names.h"
#include "capture/session_properties.h"

#include <utility>

namespace kprof
{
namespace
{
// Keywords. The same number means something else in each of the two providers of the runtime.
constexpr ULONGLONG kCompiled = 0x10;               // functions compiled while running; those compiled in a file get their name from it
constexpr ULONGLONG kListWhenEnding = 0x80;         // the runtime provider: a program that ends lists its functions
constexpr ULONGLONG kListNow = 0x100;               // the rundown provider: list them now

constexpr USHORT kLoadedAndUnloaded[] = { 143, 144 }, kListed[] = { 144 };
// The events only carry names at the verbose level.
constexpr EventProvider kRuntime = { L".NET", source::DotNet, TRACE_LEVEL_VERBOSE, kCompiled | kListWhenEnding, kLoadedAndUnloaded };
constexpr EventProvider kRundown = { L".NET", source::DotNetRundown, TRACE_LEVEL_VERBOSE, kCompiled | kListNow, kListed };

constexpr ULONG kPatienceMs = 2000;                 // listing 100,000 functions takes half a second, or one with a busy processor
constexpr ULONG kMaxMb = 512;

// Every program that loads the runtime registers its provider.
bool anyManagedProgram()
{
    GUID id = source::DotNetRundown;
    TRACE_GUID_INFO none{};
    ULONG size = 0;
    const ULONG status = EnumerateTraceGuidsEx(TraceGuidQueryInfo, &id, sizeof(id), &none, sizeof(none), &size);
    return status == ERROR_INSUFFICIENT_BUFFER || (status == ERROR_SUCCESS && none.InstanceCount);
}

Result<void> recordList(const std::filesystem::path& file, ULONG bufferKb, std::vector<std::string>& warnings)
{
    TRACEHANDLE session = 0;
    auto open = [&]
    {
        SessionProperties properties(file.wstring());
        properties->LogFileMode = EVENT_TRACE_FILE_MODE_SEQUENTIAL;
        properties->BufferSize = bufferKb;
        properties->MinimumBuffers = 16 * 1024 / bufferKb;
        properties->MaximumBuffers = 256 * 1024 / bufferKb;
        properties->MaximumFileSize = kMaxMb;
        return StartTraceW(&session, kInventorySessionName, properties.get());
    };
    ULONG status = open();
    if (status == ERROR_ALREADY_EXISTS)
    {
        stopSessionNamed(kInventorySessionName);
        status = open();
    }
    if (status != ERROR_SUCCESS) return fail(describeWin32(status));

    // Each program writes its list while it is being told that somebody is listening, so waiting for that is waiting for the list.
    const ULONG asked = controlProvider(session, kRundown, kRundown.events, EVENT_CONTROL_CODE_ENABLE_PROVIDER, kPatienceMs);
    SessionProperties counters;
    status = controlSession(session, counters, EVENT_TRACE_CONTROL_STOP);
    if (asked != ERROR_SUCCESS && asked != ERROR_TIMEOUT) return fail(describeWin32(asked));
    if (status != ERROR_SUCCESS) return fail(describeWin32(status));
    if (asked == ERROR_TIMEOUT || counters->EventsLost || counters->LogBuffersLost)
        warnings.push_back("Some .NET programs did not tell all their functions in time: part of them may have no name.");
    return {};
}
}

void enableManagedCode(TRACEHANDLE session, std::vector<std::string>& warnings)
{
    if (const ULONG status = enableProvider(session, kRuntime); status != ERROR_SUCCESS)
        warnings.push_back("The functions that .NET programs compile while recording may have no name: " + describeWin32(status));
}

void appendManagedCode(const std::filesystem::path& trace, ULONG bufferKb, uint64_t maxBytes, std::vector<std::string>& warnings)
{
    if (!anyManagedProgram()) return;
    const HelperFile list(trace.wstring() + kInventoryExtension);
    Result<void> done = list.file ? recordList(list.file->path(), bufferKb, warnings) : fail(describeWin32(list.file.error()));
    std::error_code unknown;
    if (done && std::filesystem::file_size(trace, unknown) + std::filesystem::file_size(list.file->path(), unknown) > maxBytes)
        done = fail("the capture has already reached the size that it may have.");
    if (done) done = appendTrace(trace, list.file->path());
    if (!done) warnings.push_back("The functions of .NET programs may have no name: " + done.error().message);
}
}
