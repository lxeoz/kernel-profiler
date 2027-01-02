#include "cli/capture_commands.h"
#include "base/text.h"
#include "capture/capture_session.h"
#include "capture/flight_recorder.h"
#include "capture/kernel_session.h"
#include "capture/new_file.h"
#include "capture/snapshot_policy.h"
#include "cli/live_watch.h"
#include "cli/requests.h"
#include "session/session_files.h"

#include <cstdio>

namespace kprof::cli
{
namespace
{
constexpr std::chrono::seconds kSizeCheck{ 1 };

void printWarnings(const std::vector<std::string>& warnings)
{
    for (auto& w : warnings) fprintf(stderr, "Warning: %s\n", w.c_str());
}

void listenMarks(Requests& requests)
{
    const remote::Hotkey key = remote::RecordingSettings().mark;
    if (requests.listenHotkey(Request::Mark, key) == remote::HotkeyState::Working) printf("%s marks the moment when you notice something.\n", describe(key).c_str());
    else fprintf(stderr, "Warning: another program already uses %s, so moments cannot be marked with it.\n", describe(key).c_str());
}

template <class Session> void mark(Session& session)
{
    printf(session.mark() ? "Moment marked.\n" : "The moment could not be marked.\n");
    fflush(stdout);
}

constexpr int kMostNumbered = 100'000;

// trace-001.etl, trace-002.etl...
std::filesystem::path numbered(const std::filesystem::path& base, int number)
{
    wchar_t suffix[16];
    swprintf(suffix, std::size(suffix), L"-%03d", number);
    std::filesystem::path path = base;
    path.replace_filename(base.stem().wstring() + suffix + base.extension().wstring());
    return path;
}
}

Result<std::filesystem::path> chooseTrace(const Options& options)
{
    std::error_code ignored;
    const auto taken = [&](const std::filesystem::path& path) { return std::filesystem::exists(path, ignored); };
    const std::string name = narrow(options.trace.wstring());
    if (!taken(options.trace)) return options.trace;
    if (options.replace)
    {
        printf("Replacing %s\n", name.c_str());
        return options.trace;
    }
    if (options.namesTrace) return fail("There is already a file with that name: " + name + ". Choose another one, or add --replace to replace it.");
    for (int i = 1; i <= kMostNumbered; ++i)
        if (std::filesystem::path path = numbered(options.trace, i); !taken(path))
        {
            printf("There is already a %s, so this trace will be %s\n", name.c_str(), narrow(path.wstring()).c_str());
            return path;
        }
    return fail("There are too many traces in this folder. Choose a name with -o.");
}

Result<Recorded> record(const Options& options)
{
    auto requests = Requests::open(options);
    if (!requests) return std::unexpected(requests.error());
    auto session = CaptureSession::start({ options.trace, options.sampleHz, options.profile, options.duration, options.counters, {}, options.extras });
    if (!session) return std::unexpected(session.error());
    printWarnings(session->warnings());

    if (options.duration) printf("Recording %.1f s at %u Hz (Ctrl+C to stop early)...\n", options.duration->count() / 1000.0, options.sampleHz);
    else printf("Recording at %u Hz. Ctrl+C to stop...\n", options.sampleHz);
    listenMarks(**requests);
    fflush(stdout);
    (*requests)->setLimit(options.duration);
    Recorded recorded;
    while (!recorded.cutShort)
    {
        const Request request = (*requests)->wait(kSizeCheck);
        if (request == Request::Stop) break;
        if (request == Request::Mark) mark(*session);
        recorded.cutShort = request == Request::None && session->full();
    }

    auto summary = session->stop();
    if (!summary) return std::unexpected(summary.error());
    recorded.cutShort |= summary->cut;
    recorded.mustExit = (*requests)->mustHurry();
    printf("Trace saved: %s", narrow(std::filesystem::absolute(options.trace).wstring()).c_str());
    if (summary->cut) printf("\n");
    else printf(" (%u buffers)\n", summary->buffersWritten);
    if (summary->cut)
        printf("WARNING: recording ended early: it filled the space it had, or something else stopped it. The trace is valid but its last moments are missing.\n");
    else if (recorded.cutShort)
        printf("WARNING: recording ended early: it reached the size limit or the disk was filling up. The trace is valid.\n");
    if (summary->eventsLost || summary->buffersLost)
        printf("WARNING: %u events and %u buffers were lost; results are partial.\n", summary->eventsLost, summary->buffersLost);
    printWarnings(summary->warnings);
    return recorded;
}

namespace
{
// The first free name. A snapshot never overwrites another.
Result<NewFile> nextSnapshot(const std::filesystem::path& base)
{
    for (int i = 1;; ++i)
    {
        const std::filesystem::path path = numbered(base, i);
        auto file = NewFile::create(path);
        if (file) return std::move(*file);
        if (file.error() != ERROR_FILE_EXISTS || i == kMostNumbered) return fail("Could not create " + narrow(path.wstring()) + ": " + describeWin32(file.error()));
    }
}

// Writes what was seen while watching, next to the snapshots, where "kprof session" looks for it.
void keepSession(PlaySession& session, const std::filesystem::path& folder)
{
    endSession(session);
    if (session.empty()) return;
    const std::filesystem::path file = sessionFile(folder, session);
    if (auto saved = saveSession(file, session); !saved) fprintf(stderr, "Warning: %s\n", saved.error().message.c_str());
    else printf("What was seen is summed up by: kprof session \"%s\"\n", narrow(file.wstring()).c_str());
}
}

Result<void> watch(const Options& options)
{
    // The file is only written on the first snapshot, too late to find out that it cannot be.
    std::error_code error;
    const std::filesystem::path folder = std::filesystem::absolute(options.trace, error).parent_path();
    if (error || !std::filesystem::is_directory(folder, error))
        return fail("The folder for the snapshots does not exist: " + narrow(folder.wstring()));

    // Without the extension neither the window nor the summary would find the snapshots.
    std::filesystem::path base = options.trace;
    if (options.automaticMs && !equalsNoCase(narrow(base.extension().wstring()), ".etl")) base += L".etl";

    auto requests = Requests::open(options);
    if (!requests) return std::unexpected(requests.error());
    auto recorder = FlightRecorder::start({ options.profile, options.sampleHz, options.memoryMb, options.counters, options.extras });
    if (!recorder) return std::unexpected(recorder.error());
    printWarnings(recorder->warnings());

    printf("Recording in memory (%u MB at %u Hz). Ctrl+C to quit.\n", options.memoryMb, options.sampleHz);
    const remote::HotkeyState hotkey = (*requests)->listenHotkey(Request::Snapshot, remote::RecordingSettings().save);
    if (hotkey == remote::HotkeyState::Working) printf("Ctrl+Shift+F9 saves the latest, also from inside the game.\n");
    else fprintf(stderr, "Warning: another program already uses Ctrl+Shift+F9.\n");
    if ((*requests)->listenConsole()) printf("Space or Enter in this window does the same.\n");
    listenMarks(**requests);

    std::unique_ptr<LiveWatch> live;
    SnapshotPolicy policy(options.snapshots);
    if (options.automaticMs)
    {
        auto started = LiveWatch::start({ .minMs = *options.automaticMs }, 0);
        if (!started) return std::unexpected(started.error());
        live = std::move(*started);
        (*requests)->alsoWaitFor({ live->arrived() });
        printf("It is also saved by itself when a frame takes longer than %.0f ms, up to %u times.\n", *options.automaticMs, options.snapshots);
    }
    fflush(stdout);
    (*requests)->setLimit(options.duration);

    bool allSaved = true;
    PlaySession session = beginSession(options.automaticMs.value_or(0), SlowFrameRule().ratio);
    auto lookedAt = SnapshotPolicy::Clock::now();
    for (;;)
    {
        const Request request = live ? (*requests)->wait(kSizeCheck) : (*requests)->wait();
        if (request == Request::Stop) break;
        if (request == Request::Mark) mark(*recorder);
        bool save = request == Request::Snapshot;
        if (live)
        {
            const auto now = SnapshotPolicy::Clock::now();
            for (const LiveSlowFrame& slow : live->collect())
            {
                policy.slowFrame(slow, now);
                session.addSlow(slow.process, live->gameName(), slow.end, slow.ms, slow.typicalMs);
            }
            session.playedMore(live->game(), live->gameName(), std::chrono::duration<double>(now - lookedAt).count(), live->takeFrames());
            lookedAt = now;
            live->update();
            if (const auto slow = policy.take(now))
            {
                printf("%s: a frame took %.1f ms instead of %.1f.\n", live->gameName().c_str(), slow->ms, slow->typicalMs);
                save = true;
            }
        }
        if (!save) continue;
        auto file = nextSnapshot(base);
        auto saved = file ? recorder->snapshot(file->path()) : Result<SnapshotSummary>(std::unexpected(file.error()));
        policy.rest(SnapshotPolicy::Clock::now());
        if (saved)
        {
            if (live)
                if (auto capture = describeCapture(file->path(), live->game(), 0, saved->seconds)) session.addCapture(std::move(*capture));
            printf("Snapshot saved: %s\n", narrow(std::filesystem::absolute(file->path()).wstring()).c_str());
            if (saved->eventsLost) printf("WARNING: %u events lost since the start.\n", saved->eventsLost);
            printWarnings(saved->warnings);
        }
        else
        {
            // What is in memory is kept even if the disk is full: the user can try again.
            if (file) file->remove();
            fprintf(stderr, "Error: %s\n", saved.error().message.c_str());
            allSaved = false;
        }
        fflush(stdout);
    }
    if (auto stopped = recorder->stop(); !stopped) return stopped;
    if (live)
    {
        session.missed |= live->missedAny();
        keepSession(session, folder);
    }
    if (!allSaved) return fail("Not all snapshots were saved.");
    return {};
}

Result<void> stopLeftBehind()
{
    using enum KilledCapture::State;
    const KilledCapture found = cleanUpKilledCapture();
    if (found.state == Live) return fail("A recording is in progress, so nothing was touched. Stop it where it was started.");
    if (found.state == Denied) return fail("Ending a recording requires running as administrator.");
    if (found.recording) printf("Ended the recording that had been left behind.\n");
    if (!found.file.empty())
        printf(found.reopened ? "What it recorded can be opened again: %s\n" : "What it recorded is in %s\n", narrow(found.file.wstring()).c_str());
    if (found.rate) printf("Put the sampling rate back.\n");
    if (found.counters) printf("Put back what the hardware counters sample.\n");
    if (!found.problem.empty()) return fail(found.problem);
    if (found.state == Nothing) printf("There was nothing to end: no recording had been left behind.\n");
    return {};
}

Result<void> findLeftBehind()
{
    if (!captureLeftBehind()) return fail("No recording has been left behind.");
    printf("A recording has been left behind. \"kprof stop\" ends it.\n");
    return {};
}

Result<void> listCounters()
{
    auto available = queryCounters();
    if (!available) return std::unexpected(available.error());
    auto plan = planCounters(*available, {});
    if (!plan) return fail("Hardware counters cannot be recorded: " + plan.error().message + ".");
    printf("With --counters, a recording counts:\n");
    for (const CounterSource& source : plan->counted) printf("  %s\n", source.name.c_str());
    if (plan->sampled) printf("and samples the code behind %s.\n", plan->sampled->name.c_str());
    printf("\nThis PC can count %u at once besides the sampling timer. It offers:\n", available->atOnce - 1);
    for (const CounterSource& source : available->sources) printf("  %s\n", source.name.c_str());
    return {};
}
}
