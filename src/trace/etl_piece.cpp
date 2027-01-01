#include "trace/etl_piece.h"
#include "base/etl_format.h"
#include "base/event_sources.h"
#include "base/text.h"
#include "trace/etl_buffers.h"
#include "trace/payload_reader.h"
#include "trace/piece_event.h"
#include "trace/piece_filter.h"
#include "trace/private_text.h"
#include "trace/raw_events.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <utility>

namespace kprof
{
namespace
{
constexpr size_t kLargestBuffer = 128 << 10;            // of the new file: any event fits, and little of the last one of each CPU is wasted

// The first buffer of the new file: its header, the event that describes the file and the few that say how it was recorded.
// Empty if the original is not as expected.
std::vector<uint8_t> firstBuffer(const RawBuffer& buffer, const PrivateText& texts, size_t newSize)
{
    std::vector<uint8_t> out(buffer.bytes.begin(), buffer.bytes.begin() + sizeof(etl::BufferHeader));
    RawEvents events(buffer);
    bool first = true;
    while (const auto event = events.next())
    {
        constexpr uint16_t kFlags = 5, kHeaderEnds = 8, kPartition = 0x20, kPlace = 0x50;
        constexpr size_t kSmall = 64;                   // most bytes of data that those have
        if (!std::exchange(first, false))
        {
            if (!event->plain || event->data.size() > kSmall || !std::ranges::contains(std::initializer_list<uint16_t>{ kFlags, kHeaderEnds, kPartition, kPlace }, event->hook)) continue;
            out.insert(out.end(), event->bytes.begin(), event->bytes.end());
            out.resize(etl::aligned(out.size()));
            continue;
        }
        if (!event->kernel || event->hook || event->data.size() < sizeof(TRACE_LOGFILE_HEADER) || event->bytes.size() - event->data.size() != etl::kFileEventHeader) return {};
        TRACE_LOGFILE_HEADER header;
        memcpy(&header, event->data.data(), sizeof(header));
        Reader in(event->data.subspan(sizeof(header)));
        std::wstring session = in.wide();
        texts.cover(session);
        header.BufferSize = (ULONG)newSize;
        header.LoggerName = header.LogFileName = nullptr;
        header.TimeZone = {};
        // The start and the end stay those of the whole capture, because all the times are counted from them.
        constexpr ULONG kInFile = EVENT_TRACE_FILE_MODE_SEQUENTIAL | EVENT_TRACE_FILE_MODE_CIRCULAR | etl::kRewritten;
        header.LogFileMode = (header.LogFileMode & ~kInFile) | EVENT_TRACE_BUFFERING_MODE;
        std::vector<uint8_t> written(event->bytes.begin(), event->bytes.begin() + etl::kFileEventHeader);
        written.insert(written.end(), reinterpret_cast<const uint8_t*>(&header), reinterpret_cast<const uint8_t*>(&header + 1));
        const auto* name = reinterpret_cast<const uint8_t*>(session.c_str());
        written.insert(written.end(), name, name + (session.size() + 1) * sizeof(wchar_t));
        written.resize(written.size() + sizeof(wchar_t));       // an empty path: the original says where it was recorded
        setRawSize(written, true);
        out.insert(out.end(), written.begin(), written.end());
        out.resize(etl::aligned(out.size()));
    }
    return first || events.damaged() || out.size() > newSize ? std::vector<uint8_t>() : out;
}

// Searches the file buffer by buffer: no event, and so no text, is in two of them.
Result<void> lookForPrivate(HANDLE file, size_t bufferSize, const PrivateText& texts, const std::stop_token& stop, const std::function<void(double)>& progress)
{
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) return unexpectedFormat();
    std::vector<uint8_t> bytes(bufferSize);
    const uint64_t count = (uint64_t)size.QuadPart / bufferSize;
    for (uint64_t i = 0; i < count; ++i)
    {
        if (stop.stop_requested()) return canceled();
        if (!readAt(file, i * bufferSize, bytes)) return fail("Could not read back what was written: " + describeWin32(GetLastError()));
        if (texts.remains(bytes)) return fail("Some private data of the capture could not be taken out, so nothing was saved.");
        if (progress) progress((double)(i + 1) / (double)count);
    }
    return {};
}

PrivateText textsOf(const PieceOptions& options) { return PrivateText(options.privateWords, options.programFolder, options.personalFolders); }
}

Result<void> checkNothingPrivate(const std::filesystem::path& trace, const PieceOptions& options)
{
    EtlSource in;
    if (auto opened = in.open(trace); !opened) return opened;
    return lookForPrivate(in.handle(), in.header().BufferSize, textsOf(options), options.stop, options.progress);
}

std::wstring coveredPath(const std::wstring& path, const PieceOptions& options, bool isModule)
{
    std::wstring text = path;
    textsOf(options).coverFile(text, isModule);
    return text;
}

Result<PieceWritten> writePiece(const std::filesystem::path& source, const std::filesystem::path& target, const PieceOptions& options)
{
    constexpr double kLooked = 0.4, kWritten = 0.9;     // progress after each pass
    const Piece& piece = options.piece;
    if (!decodePiece(encodePiece(piece))) return fail("There is nothing to cut there.");
    EtlSource in;
    if (auto opened = in.open(source); !opened) return std::unexpected(opened.error());
    const PrivateText texts = textsOf(options);
    const auto step = [&](double from, double to) {
        return [&progress = options.progress, from, to](double done) { if (progress) progress(from + (to - from) * done); };
    };

    Mentions mentions(piece, options.programs);
    auto read = in.forEach(options.stop, step(0, kLooked), [&](const RawBuffer& buffer) {
        RawEvents events(buffer);
        while (const auto event = events.next()) mentions.onEvent(*event);
        return !events.damaged();
    });
    if (!read) return std::unexpected(read.error());
    mentions.finish();

    EtlTarget out(std::min<size_t>(in.header().BufferSize, kLargestBuffer));
    if (auto opened = out.open(target); !opened) return std::unexpected(opened.error());
    const auto first = in.first();
    const std::vector<uint8_t> start = first ? firstBuffer(*first, texts, out.bufferSize()) : std::vector<uint8_t>();
    if (start.empty()) return unexpectedFormat();
    const uint16_t session = first->session;

    Copier copier(piece, texts, mentions, in.header().PerfFreq.QuadPart);
    bool written = true;
    read = in.forEach(options.stop, step(kLooked, kWritten), [&](const RawBuffer& buffer) {
        RawEvents events(buffer);
        while (const auto event = events.next())
        {
            const std::span<const uint8_t> bytes = copier.take(*event);
            if (!bytes.empty()) written &= out.add(buffer.session, buffer.cpu, event->time, bytes);
        }
        return written && !events.damaged();
    });
    const auto notWritten = [&] { return fail("Could not write " + narrow(target.wstring()) + ": " + describeWin32(GetLastError())); };
    if (!written) return notWritten();
    if (!read) return std::unexpected(read.error());

    const std::vector<uint8_t> about = encodePiece(piece);
    const EVENT_HEADER own = ownEventHeader(source::OwnPiece, kPieceEvent, std::max(out.last(), piece.t1), about.size());
    std::vector<uint8_t> ownEvent(reinterpret_cast<const uint8_t*>(&own), reinterpret_cast<const uint8_t*>(&own + 1));
    ownEvent.append_range(about);
    if (!out.add(session, 0, own.TimeStamp.QuadPart, ownEvent) || !out.finish(start)) return notWritten();

    // Check the result itself: private data may have been somewhere that was not covered.
    if (auto clean = lookForPrivate(out.handle(), out.bufferSize(), texts, options.stop, step(kWritten, 1)); !clean) return std::unexpected(clean.error());
    out.keep();
    return PieceWritten{ out.bytes(), out.events(), copier.unreadable() };
}
}
