#include "session/session_files.h"
#include "analysis/module_choice.h"
#include "analysis/program_choice.h"
#include "base/clock.h"
#include "base/data_folder.h"
#include "base/text.h"
#include "session/capture_copy.h"
#include "session/capture_library.h"
#include "symbols/symbolizer.h"

#include <windows.h>

#include <algorithm>
#include <format>
#include <fstream>

namespace fs = std::filesystem;

namespace kprof
{
namespace
{
constexpr std::string_view kExtension = ".session";
constexpr size_t kMostPerCapture = 1000;

bool isSession(const fs::path& file) { return equalsNoCase(narrow(file.extension().wstring()), kExtension); }

// The program that was being followed or, if the capture has no frames of it, the one that looks like the game.
Result<uint32_t> gameOf(const Trace& trace, const ProgramChoice& programs, uint32_t pid)
{
    if (pid)
        for (const ProgramFrames& program : programs.programs)
            if (trace.processes[program.process].pid == pid) return program.process;
    return presentingProcess(trace);
}

bool wasSeen(const PlaySession& session, uint32_t pid, int64_t t0, int64_t t1)
{
    for (auto slow = std::ranges::lower_bound(session.slow, t0, {}, &SessionSlow::end); slow != session.slow.end(); ++slow)
    {
        const int64_t start = slow->end - (int64_t)(slow->ms * (double)session.frequency / 1000);
        if (session.games[slow->game].pid == pid && start < t1) return true;
        if (start > t1) break;
    }
    return false;
}
}

fs::path sessionsFolder() { return dataFolder() / L"sessions"; }

PlaySession beginSession(double slowMs, double slowRatio, int64_t at)
{
    FILETIME date{};
    GetSystemTimeAsFileTime(&date);
    PlaySession session;
    session.date = (int64_t)((uint64_t)date.dwHighDateTime << 32 | date.dwLowDateTime);
    const int64_t current = currentTicks();
    session.began = at ? at : current;
    session.frequency = ticksPerSecond();
    session.date -= (int64_t)((double)(current - session.began) / (double)session.frequency * 1e7);
    session.slowMs = slowMs;
    session.slowRatio = slowRatio;
    return session;
}

void endSession(PlaySession& session, int64_t at)
{
    if (!session.ended) session.ended = std::max(at ? at : currentTicks(), session.began);
}

Result<SessionCapture> describeCapture(const fs::path& file, uint32_t pid, int64_t until, double seconds)
{
    // A name that is too long is shortened here, because the session would cut the extension off.
    constexpr size_t kLongest = PlaySession::kMostText / 3 - 4;
    const std::wstring name = file.filename().wstring();
    SessionCapture capture{ .file = narrow(name.size() > kLongest ? file.stem().wstring().substr(0, kLongest) + file.extension().wstring() : name), .pid = pid, .t1 = until ? until : currentTicks() };
    capture.t0 = capture.t1 - (int64_t)(std::clamp(seconds, 0.0, 3000.0) * (double)ticksPerSecond());
    std::error_code error;
    capture.bytes = fs::file_size(file, error);
    if (!error) capture.written = fs::last_write_time(file, error).time_since_epoch().count();
    if (error) return fail("Could not look at " + capture.file + ": " + describeWin32((unsigned long)error.value()));
    return capture;
}

fs::path sessionFile(const fs::path& folder, const PlaySession& session)
{
    // To the millisecond, so that two sessions never share a name.
    const FILETIME utc{ (DWORD)session.date, (DWORD)(session.date >> 32) };
    SYSTEMTIME time{}, local{};
    FileTimeToSystemTime(&utc, &time);
    SystemTimeToTzSpecificLocalTime(nullptr, &time, &local);
    return folder / std::format(L"{:04}-{:02}-{:02} {:02}-{:02}-{:02}.{:03}{}", local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute, local.wSecond, local.wMilliseconds,
        widen(kExtension));
}

Result<void> saveSession(const fs::path& file, const PlaySession& session)
{
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    fs::path part = file;
    part += L".part";
    {
        std::ofstream out(part, std::ios::trunc | std::ios::binary);
        out << writeSession(session);
        if (!out.flush()) return fail("Could not save the session in " + narrow(file.parent_path().wstring()));
    }
    fs::rename(part, file, error);
    if (error) return fail("Could not save the session: " + describeWin32((unsigned long)error.value()));
    return {};
}

Result<PlaySession> loadSession(const fs::path& file)
{
    std::error_code error;
    const uint64_t size = fs::file_size(file, error);
    if (error) return fail("Could not open the session: " + describeWin32((unsigned long)error.value()));
    if (size > kMostSessionBytes) return fail("The file is too large to be a session.");
    std::ifstream in(file, std::ios::binary);
    const std::string text{ std::istreambuf_iterator(in), {} };
    if (!in.good() && !in.eof()) return fail("Could not read the session.");
    return readSession(text);
}

std::vector<fs::path> listSessions(const fs::path& folder, size_t most)
{
    std::vector<fs::path> files;
    std::error_code error;
    for (fs::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
    {
        std::error_code bad;
        if (isSession(entry->path()) && entry->is_regular_file(bad)) files.push_back(entry->path());
    }
    // By name, which begins with the date.
    std::ranges::sort(files, std::ranges::greater());
    if (files.size() > most) files.resize(most);
    return files;
}

Result<void> deleteSession(const fs::path& folder, const fs::path& file)
{
    std::error_code error;
    if (!isSession(file) || !fs::equivalent(folder, file.parent_path(), error) || error) return fail("Only the summaries that are listed can be deleted here.");
    if (!fs::remove(file, error)) return fail("Could not delete the summary" + (error ? ": " + describeWin32((unsigned long)error.value()) : std::string(".")));
    return {};
}

std::vector<fs::path> findCaptures(const PlaySession& session, const fs::path& folder)
{
    std::vector<fs::path> found(session.captures.size());
    if (found.empty()) return found;
    const std::vector<CaptureFile> files = listCaptures(folder);
    for (size_t i = 0; i < found.size(); ++i)
        for (const CaptureFile& file : files)
            if (file.bytes == session.captures[i].bytes && file.written == session.captures[i].written) { found[i] = file.path; break; }
    return found;
}

Result<DigestedCapture> digestCapture(const fs::path& file, const PlaySession& session, const SessionCapture& capture, const NamingOptions& naming, std::stop_token stop,
    const std::function<void(double)>& progress)
{
    constexpr double kLoaded = 0.6, kNamed = 0.7, kStudied = 0.8;       // progress at the end of each step
    auto trace = loadTrace(file, { stop, [&](double part) { if (progress) progress(part * kLoaded); } });
    if (!trace) return std::unexpected(trace.error());
    if (trace->frequency != session.frequency || trace->end < session.began || (session.ended && trace->start > session.ended))
        return fail("The capture is not of the time when the session was.");
    const ProgramChoice programs = choosePrograms(*trace);
    const auto game = gameOf(*trace, programs, capture.pid);
    if (!game) return std::unexpected(game.error());

    Symbolizer symbols(*trace, symbolOptions(naming));
    auto name = [&](const std::unordered_set<uint32_t>& modules) {
        const std::vector<uint32_t> order(modules.begin(), modules.end());
        symbols.load(order, {}, stop);
    };
    name(diagnosisModules(*trace));
    if (progress) progress(kNamed);
    const GameStudy study = studyGame(*trace, symbols, *game, stop, {}, &programs);
    if (progress) progress(kStudied);
    if (!stop.stop_requested()) name(causeModules(*trace, study.blame));
    if (stop.stop_requested()) return fail("Stopped.");

    DigestedCapture out{ .capture = capture, .game = trace->processes[*game].name, .pid = trace->processes[*game].pid };
    out.capture.state = SessionCapture::State::Read;
    out.capture.problem.clear();
    out.capture.t0 = trace->start;
    out.capture.t1 = trace->end;
    out.capture.frames = digestSlowFrames(*trace, study, symbols, [&](const SlowFrame& slow) {
        const int64_t t0 = slow.window.t0, t1 = slow.window.t1;
        return session.isSlow(trace->ms(t1 - t0), trace->ms(slow.typical)) || wasSeen(session, out.pid, t0, t1);
    });
    if (out.capture.frames.size() > kMostPerCapture) out.capture.frames.resize(kMostPerCapture);
    return out;
}

void applyDigest(PlaySession& session, size_t index, Result<DigestedCapture> digest)
{
    SessionCapture& capture = session.captures[index];
    if (!digest)
    {
        capture.state = SessionCapture::State::Failed;
        capture.problem = digest.error().message;
        return;
    }
    // It may not be the program that was followed.
    session.played(digest->pid, digest->game, 0, 0);
    capture = std::move(digest->capture);
    size_t frames = 0;
    for (const SessionCapture& other : session.captures) frames += other.frames.size();
    if (frames > PlaySession::kMostDigests) capture.frames.resize(capture.frames.size() - std::min(capture.frames.size(), frames - PlaySession::kMostDigests));
}
}
