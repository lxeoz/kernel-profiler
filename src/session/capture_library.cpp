#include "session/capture_library.h"
#include "base/text.h"

#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <numeric>

namespace fs = std::filesystem;

namespace kprof
{
namespace
{
constexpr std::wstring_view kExtension = L".etl";
constexpr size_t kMaxNotes = 2000, kMaxText = 200, kMaxName = 200;
constexpr double kLongestSeconds = 7 * 86'400;      // the header of a damaged file can say anything

bool isCapture(const fs::path& file) { return equalsNoCase(narrow(file.extension().wstring()), ".etl"); }

bool directlyIn(const fs::path& folder, const fs::path& file)
{
    std::error_code error;
    return file.is_absolute() && isCapture(file) && fs::equivalent(folder, file.parent_path(), error) && !error
        && fs::is_regular_file(fs::symlink_status(file, error)) && !error;
}

// Takes the number before the next tab and leaves the rest of the line.
template <class Number> bool take(std::string_view& line, Number& value)
{
    const size_t end = line.find('\t');
    if (end == std::string_view::npos) return false;
    const auto [stop, error] = std::from_chars(line.data(), line.data() + end, value);
    if (error != std::errc() || stop != line.data() + end) return false;
    line.remove_prefix(end + 1);
    return true;
}
}

std::vector<CaptureFile> listCaptures(const fs::path& folder)
{
    std::vector<CaptureFile> files;
    std::error_code error;
    for (fs::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
    {
        std::error_code bad;
        CaptureFile file{ .path = entry->path() };
        if (!isCapture(file.path) || !entry->is_regular_file(bad)) continue;
        file.bytes = entry->file_size(bad);
        if (!bad) file.written = entry->last_write_time(bad).time_since_epoch().count();
        if (!bad) files.push_back(std::move(file));
    }
    std::ranges::sort(files, std::ranges::greater(), &CaptureFile::written);
    return files;
}

double recordedSeconds(const fs::path& file)
{
    std::wstring name = file.wstring();
    EVENT_TRACE_LOGFILEW log{};
    log.LogFileName = name.data();
    log.ProcessTraceMode = PROCESS_TRACE_MODE_EVENT_RECORD;
    const TRACEHANDLE trace = OpenTraceW(&log);
    if (trace == INVALID_PROCESSTRACE_HANDLE) return 0;
    CloseTrace(trace);
    const TRACE_LOGFILE_HEADER& header = log.LogfileHeader;
    const double seconds = (double)(header.EndTime.QuadPart - header.StartTime.QuadPart) / 1e7;
    const bool known = !(header.LogFileMode & EVENT_TRACE_BUFFERING_MODE) && header.EndTime.QuadPart > 0 && header.StartTime.QuadPart > 0;
    return known && seconds > 0 && seconds < kLongestSeconds ? seconds : 0;
}

Result<void> deleteCapture(const fs::path& folder, const fs::path& file)
{
    if (!directlyIn(folder, file)) return fail("Only captures in the captures folder can be deleted here.");
    std::error_code error;
    if (!fs::remove(file, error)) return fail("Could not delete " + narrow(file.filename().wstring()) + (error ? ": " + describeWin32((unsigned long)error.value()) : "."));
    return {};
}

Result<fs::path> renameCapture(const fs::path& folder, const fs::path& file, std::string_view name)
{
    if (!directlyIn(folder, file)) return fail("Only captures in the captures folder can be renamed here.");
    std::wstring wide = widen(name);
    while (!wide.empty() && (wide.back() == L' ' || wide.back() == L'.')) wide.pop_back();      // Windows drops them
    if (equalsNoCase(narrow(wide.substr(wide.size() - std::min(wide.size(), kExtension.size()))), ".etl")) wide.resize(wide.size() - kExtension.size());
    if (wide.empty() || wide.size() > kMaxName || wide.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos || std::ranges::any_of(wide, [](wchar_t c) { return c < 0x20; }))
        return fail("A file cannot have that name.");
    const fs::path renamed = file.parent_path() / (wide + std::wstring(kExtension));
    if (!MoveFileExW(file.c_str(), renamed.c_str(), 0))
    {
        const DWORD error = GetLastError();
        return fail(error == ERROR_ALREADY_EXISTS ? "There is already a capture with that name." : "Could not rename the capture: " + describeWin32(error));
    }
    return renamed;
}

CaptureNotes CaptureNotes::load(const fs::path& file)
{
    CaptureNotes notes;
    std::ifstream in(file, std::ios::binary);
    for (std::string text; notes.entries_.size() < kMaxNotes && std::getline(in, text);)
    {
        std::string_view line = text;
        Entry entry;
        CaptureNote& note = entry.note;
        if (!take(line, entry.bytes) || !take(line, entry.written) || !take(line, note.seconds) || !take(line, note.slowMs)) continue;
        if (!(note.seconds >= 0 && note.seconds < 1e6 && note.slowMs >= 0 && note.slowMs < 1e6)) continue;
        note.game = line.substr(0, kMaxText);
        notes.entries_.push_back(std::move(entry));
    }
    return notes;
}

void CaptureNotes::save(const fs::path& file) const
{
    std::error_code ignored;
    fs::create_directories(file.parent_path(), ignored);
    fs::path part = file;
    part += L".part";
    {
        std::ofstream out(part, std::ios::trunc | std::ios::binary);
        for (const Entry& e : entries_)
        {
            std::string game = e.note.game.substr(0, kMaxText);
            std::ranges::replace_if(game, [](char c) { return (unsigned char)c < 0x20; }, ' ');
            out << e.bytes << '\t' << e.written << '\t' << e.note.seconds << '\t' << e.note.slowMs << '\t' << game << '\n';
        }
        if (!out.flush()) return;
    }
    fs::rename(part, file, ignored);
}

const CaptureNote* CaptureNotes::find(const CaptureFile& capture) const
{
    const auto entry = std::ranges::find_if(entries_, [&](const Entry& e) { return e.bytes == capture.bytes && e.written == capture.written; });
    return entry == entries_.end() ? nullptr : &entry->note;
}

void CaptureNotes::set(const CaptureFile& capture, CaptureNote note)
{
    std::erase_if(entries_, [&](const Entry& e) { return e.bytes == capture.bytes && e.written == capture.written; });
    if (entries_.size() >= kMaxNotes) entries_.erase(entries_.begin());
    entries_.push_back({ capture.bytes, capture.written, std::move(note) });
}

CaptureLibrary::CaptureLibrary(fs::path notesFile, std::function<void()> onChange)
    : notesFile_(std::move(notesFile)), onChange_(std::move(onChange)), notes_(CaptureNotes::load(notesFile_)), thread_([this](std::stop_token stop) { run(stop); })
{
}

CaptureLibrary::~CaptureLibrary() { thread_.request_stop(); }

void CaptureLibrary::open(fs::path folder)
{
    submit([this, folder = std::move(folder)]() -> Result<void> { folder_ = folder; return {}; });
}

void CaptureLibrary::remember(fs::path file, CaptureNote note)
{
    submit([this, file = std::move(file), note = std::move(note)]() -> Result<void> {
        std::error_code error;
        CaptureFile capture{ .path = file, .bytes = fs::file_size(file, error) };
        if (error) return {};
        capture.written = fs::last_write_time(file, error).time_since_epoch().count();
        if (error) return {};
        CaptureNote merged = note;
        // Opening a capture tells the game and the length, but not why it was saved.
        if (const CaptureNote* known = notes_.find(capture))
        {
            if (merged.game.empty()) merged.game = known->game;
            if (!merged.seconds) merged.seconds = known->seconds;
            if (!merged.slowMs) merged.slowMs = known->slowMs;
        }
        notes_.set(capture, std::move(merged));
        notes_.save(notesFile_);
        return {};
    });
}

void CaptureLibrary::remove(fs::path file)
{
    submit([this, file = std::move(file)] { return deleteCapture(folder_, file); });
}

void CaptureLibrary::rename(fs::path file, std::string name)
{
    submit([this, file = std::move(file), name = std::move(name)]() -> Result<void> {
        auto renamed = renameCapture(folder_, file, name);
        if (!renamed) return std::unexpected(renamed.error());
        return {};
    });
}

void CaptureLibrary::submit(Work work)
{
    {
        std::scoped_lock lock(mutex_);
        queue_.push_back(std::move(work));
    }
    changed_.notify_one();
}

void CaptureLibrary::run(std::stop_token stop)
{
    for (;;)
    {
        std::vector<Work> batch;
        {
            std::unique_lock lock(mutex_);
            // Pending work is done even when closing: a rename must not be lost.
            if (!changed_.wait(lock, stop, [&] { return !queue_.empty(); })) return;
            batch = std::exchange(queue_, {});
            working_ = true;
        }
        std::string error;
        for (const Work& work : batch)
            if (auto done = work(); !done) error = done.error().message;
        std::vector<CaptureFile> files = listCaptures(folder_);
        for (CaptureFile& file : files)
        {
            if (stop.stop_requested()) break;
            if (const CaptureNote* note = notes_.find(file)) file.note = *note;
            else if ((file.note.seconds = recordedSeconds(file.path)) > 0) notes_.set(file, file.note);
        }
        {
            std::scoped_lock lock(mutex_);
            found_ = std::move(files);
            if (!error.empty()) error_ = std::move(error);
            fresh_ = true;
            working_ = false;
        }
        onChange_();
    }
}

bool CaptureLibrary::poll()
{
    std::scoped_lock lock(mutex_);
    if (!std::exchange(fresh_, false)) return false;
    shown_ = std::move(found_);
    return true;
}

uint64_t CaptureLibrary::bytes() const
{
    return std::accumulate(shown_.begin(), shown_.end(), uint64_t(0), [](uint64_t sum, const CaptureFile& f) { return sum + f.bytes; });
}

std::string CaptureLibrary::takeError()
{
    std::scoped_lock lock(mutex_);
    return std::exchange(error_, {});
}

bool CaptureLibrary::settled() const
{
    std::scoped_lock lock(mutex_);
    return queue_.empty() && !working_ && !fresh_;
}
}
