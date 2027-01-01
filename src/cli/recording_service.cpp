#include "cli/recording_service.h"
#include "base/text.h"
#include "capture/capture_session.h"
#include "capture/etl_file.h"
#include "capture/flight_recorder.h"
#include "capture/kernel_session.h"
#include "capture/output_folder.h"
#include "capture/snapshot_policy.h"
#include "cli/live_watch.h"
#include "cli/requests.h"
#include "remote/pipe.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace kprof::cli
{
namespace
{
using namespace remote;
using Clock = std::chrono::steady_clock;
constexpr std::chrono::seconds kTick{ 1 };
constexpr uint32_t kProtocol = 1;

// A recording from start to stop.
struct Recording
{
    RecordingSettings settings;
    std::optional<CaptureSession> file;
    std::optional<FlightRecorder> memory;
    std::filesystem::path output;           // with `file`
    std::unique_ptr<LiveWatch> live;        // empty if the frames cannot be followed
    SnapshotPolicy policy;
    UniqueHandle game;                      // set when the game closes
    uint32_t gameProcess = 0;
    std::string gameName;                   // of the last game, which may have closed already
    uint32_t marks = 0;
    bool liveFailed = false;                // `live` was wanted but could not start
    bool severalGames = false;
    double followed = 0;                    // seconds with a game whose frames were followed
    std::map<uint32_t, PlayedGame> played;  // the same for each game, by PID
    SlowFrames late;                        // not sent to the window yet
    Clock::time_point lastTick = Clock::now();
    uint32_t slow = 0, saved = 0, failed = 0;       // with `memory`: stutters, files and files that could not be
    Clock::time_point start = Clock::now();
    std::optional<Clock::time_point> until;

    explicit Recording(RecordingSettings s) : settings(std::move(s)), policy(settings.snapshots) {}
    Following following() const
    {
        if (!live) return liveFailed ? Following::Failed : Following::Off;
        if (!live->alive()) return Following::Failed;
        // Seconds. Frames are only known about two seconds after they happen.
        constexpr double kFirstFrames = 4;
        return gameProcess || elapsed() > kFirstFrames ? Following::Working : Following::Starting;
    }
    double elapsed() const { return std::chrono::duration<double>(Clock::now() - start).count(); }
};

class RecordingService
{
public:
    RecordingService(Pipe& pipe, OutputFolder& folder, Requests& requests) : pipe_(pipe), folder_(folder), requests_(requests) {}

    void run(const KilledCapture& killed)
    {
        pipe_.send(Message("ready").set("version", kProtocol));
        tellRecovered(killed);
        while (!pipe_.closed())
        {
            requests_.alsoWaitFor(handles());
            const Request request = requests_.wait(nextDeadline());
            if (request == Request::Stop) break;
            if (request == Request::Toggle) toggle();
            if (request == Request::Snapshot) snapshot(SavedBecause::Hotkey);
            if (request == Request::Mark) mark();
            while (auto message = pipe_.receive()) handle(*message);
            advance();
        }
        stop(SavedBecause::Stopped);
    }

private:
    std::vector<HANDLE> handles() const
    {
        std::vector<HANDLE> all{ pipe_.readable() };
        if (recording_ && recording_->live) all.push_back(recording_->live->arrived());
        if (recording_ && recording_->game) all.push_back(recording_->game.get());
        return all;
    }

    std::optional<std::chrono::milliseconds> nextDeadline() const
    {
        std::optional<Clock::time_point> next;
        auto consider = [&](std::optional<Clock::time_point> time) { if (time && (!next || *time < *next)) next = time; };
        consider(countdownEnd_);
        if (countdownEnd_ || recording_) consider(nextTick_);
        if (recording_)
        {
            consider(recording_->until);
            consider(recording_->policy.due());
        }
        if (!next) return std::nullopt;
        return std::max(std::chrono::ceil<std::chrono::milliseconds>(*next - Clock::now()), std::chrono::milliseconds(0));
    }

    void problem(const std::string& text) { pipe_.send(toMessage(Problem{ text })); }
    void warn(const std::string& text) { pipe_.send(toMessage(Problem{ text, true })); }

    void tellRecovered(const KilledCapture& killed)
    {
        using enum KilledCapture::State;
        const bool undone = killed.state == Undone;
        Recovered found{ .state = killed.state == Live ? Recovered::State::Live : killed.state == Denied || !killed.problem.empty() ? Recovered::State::Failed
            : undone ? Recovered::State::Undone : Recovered::State::Nothing, .recording = killed.recording, .rate = killed.rate || killed.counters };
        if (killed.state != Live) found.captures = folder_.recoverCaptures() + killed.reopened;
        if (found.captures && found.state == Recovered::State::Nothing) found.state = Recovered::State::Undone;
        std::error_code ignored;
        if (!killed.file.empty() && std::filesystem::equivalent(killed.file.parent_path(), folder_.path(), ignored)) found.file = fileName(killed.file);
        pipe_.send(toMessage(found));
        if (!killed.problem.empty()) problem(killed.problem);
    }

    void sendStage(Stage stage)
    {
        Message message("stage");
        message.set("value", nameOf(stage));
        const RecordingSettings& s = recording_ ? recording_->settings : starting_;
        message.set("memory", s.memory).set("seconds", s.memory ? 0u : s.seconds);
        if (stage == Stage::Countdown) message.set("left", (uint32_t)std::max(0.0, std::ceil(std::chrono::duration<double>(*countdownEnd_ - Clock::now()).count())));
        pipe_.send(message);
    }

    void listenHotkeys()
    {
        const HotkeyState record = requests_.listenHotkey(Request::Toggle, settings_.record), save = requests_.listenHotkey(Request::Snapshot, settings_.save),
            mark = requests_.listenHotkey(Request::Mark, settings_.mark);
        pipe_.send(Message("hotkeys").set("record", nameOf(record)).set("save", nameOf(save)).set("mark", nameOf(mark)));
    }

    void handle(const Message& message)
    {
        if (message.verb() == "settings")
        {
            const Hotkey record = settings_.record, save = settings_.save, mark = settings_.mark;
            if (!apply(message, settings_)) problem("The recorder does not accept these settings.");
            // No hotkey is registered before the first settings arrive: the user may have changed the default ones because another program needs them.
            else if (!std::exchange(configured_, true) || settings_.record != record || settings_.save != save || settings_.mark != mark) listenHotkeys();
        }
        else if (message.verb() == "start")
        {
            RecordingSettings once = settings_;
            if (!apply(message, once)) problem("The recorder does not accept these settings.");
            else order(once);
        }
        else if (message.verb() == "stop") stop(SavedBecause::Stopped);
        else if (message.verb() == "snapshot") snapshot(SavedBecause::Hotkey);
        else if (message.verb() == "recover" && !recording_ && !countdownEnd_) tellRecovered(cleanUpKilledCapture());
    }

    void mark()
    {
        if (!recording_) return;
        if (recording_->file ? recording_->file->mark() : recording_->memory->mark())
        {
            ++recording_->marks;
            pipe_.send(Message("marked"));      // at once: the user is waiting for the sound that confirms it
        }
        else problem("The moment could not be marked.");
    }

    void toggle()
    {
        if (recording_ || countdownEnd_) stop(SavedBecause::Hotkey);
        else order(settings_);
    }

    // Starts now or after the delay.
    void order(const RecordingSettings& settings)
    {
        if (recording_ || countdownEnd_) return problem("Another recording is in progress.");
        starting_ = settings;
        if (!settings.delay) return begin();
        countdownEnd_ = Clock::now() + std::chrono::seconds(settings.delay);
        nextTick_ = Clock::now() + kTick;
        sendStage(Stage::Countdown);
    }

    // How many bytes may still be written without going over the limit for all the captures together.
    std::optional<uint64_t> allowed(const RecordingSettings& settings) const
    {
        if (!settings.folderGb) return std::nullopt;
        const uint64_t limit = (uint64_t)settings.folderGb << 30, used = folder_.used();
        return limit > used ? limit - used : 0;
    }

    static std::string folderFull(const RecordingSettings& settings)
    {
        return "Your captures already take up the " + std::to_string(settings.folderGb) + " GB they may use. Delete some, or raise the limit in Settings.";
    }

    Result<void> open(Recording& recording)
    {
        const RecordingSettings& s = recording.settings;
        const CaptureProfile profile = *profileFromName(s.profile);
        const auto space = allowed(s);
        constexpr uint64_t kSmallest = 256ull << 20;
        if (space && *space < std::max(kSmallest, s.memory ? (uint64_t)s.megabytes << 20 : 0)) return fail(folderFull(s));
        if (s.memory)
        {
            RecorderOptions options{ profile, s.hertz, s.megabytes };
            options.counters.wanted = s.counters;
            options.extras = s.extras;
            auto memory = FlightRecorder::start(options);
            if (!memory) return std::unexpected(memory.error());
            recording.memory.emplace(std::move(*memory));
        }
        else
        {
            auto file = folder_.newCapture();
            if (!file) return std::unexpected(file.error());
            CaptureOptions options{ .output = file->path(), .sampleHz = s.hertz, .profile = profile, .maxBytes = space };
            if (s.seconds) options.duration = std::chrono::seconds(s.seconds);
            options.counters.wanted = s.counters;
            options.extras = s.extras;
            auto session = CaptureSession::start(options);
            if (!session)
            {
                file->remove();
                return std::unexpected(session.error());
            }
            recording.output = file->path();
            recording.file.emplace(std::move(*session));
            if (s.seconds) recording.until = Clock::now() + std::chrono::seconds(s.seconds);
        }
        recording.start = Clock::now();
        return {};
    }

    void begin()
    {
        countdownEnd_.reset();
        auto recording = std::make_unique<Recording>(starting_);
        if (auto opened = open(*recording); !opened)
        {
            problem(opened.error().message);
            return sendStage(Stage::Idle);
        }
        for (const std::string& warning : recording->file ? recording->file->warnings() : recording->memory->warnings()) warn(warning);
        // The light profile is there to disturb the game as little as possible.
        if (starting_.profile != profileName(CaptureProfile::Light) || starting_.stopWithGame || starting_.memory)
        {
            auto live = LiveWatch::start({ .ratio = starting_.slowRatio, .minMs = starting_.slowMs }, pipe_.owner());
            if (live) recording->live = std::move(*live);
            else recording->liveFailed = true, warn(live.error().message);
        }
        recording_ = std::move(recording);
        nextTick_ = Clock::now() + kTick;
        sendStage(Stage::Recording);
    }

    void stop(SavedBecause because)
    {
        if (std::exchange(countdownEnd_, std::nullopt)) return sendStage(Stage::Idle);
        if (!recording_) return;
        const double seconds = recording_->elapsed();
        pipe_.send(Message("ending"));
        sendStage(Stage::Saving);
        const auto recording = std::move(recording_);
        const bool missed = recording->live && recording->memory && recording->live->missedAny();
        const Following following = recording->following();
        if (recording->live) noticeSlow(*recording);
        tellSlow(*recording);
        recording->live.reset();
        if (recording->file)
        {
            auto summary = recording->file->stop();
            SavedCapture saved{ .file = fileName(recording->output), .because = because, .game = recording->gameName, .seconds = seconds };
            if (summary && summary->cut) saved.because = SavedBecause::SizeLimit;
            if (summary) saved.warning = warningText(summary->eventsLost + summary->buffersLost, summary->warnings);
            if (summary) pipe_.send(toMessage(saved));
            else problem(summary.error().message);
        }
        else
        {
            if (auto stopped = recording->memory->stop(); !stopped) problem(stopped.error().message);
            const RecordingSettings& s = recording->settings;
            pipe_.send(toMessage(WatchSummary{ .followed = recording->followed, .game = recording->severalGames ? "" : recording->gameName, .following = following,
                .automatic = s.automatic, .slowMs = s.slowMs, .slowRatio = s.slowRatio, .slow = recording->slow, .saved = recording->saved, .failed = recording->failed, .missed = missed }));
        }
        sendStage(Stage::Idle);
    }

    static std::string fileName(const std::filesystem::path& path) { return narrow(path.filename().wstring()); }
    // Each one is a whole sentence.
    static std::string warningText(uint32_t lost, const std::vector<std::string>& warnings)
    {
        std::string all = lost ? "Windows lost " + std::to_string(lost) + " events while recording: there may be gaps." : "";
        for (const std::string& warning : warnings) (all += all.empty() ? "" : " ") += warning;
        return all;
    }

    void snapshot(SavedBecause because, const LiveSlowFrame& slow = {})
    {
        if (!recording_ || !recording_->memory) return;
        Recording& r = *recording_;
        if (const auto space = allowed(r.settings); space && *space < (uint64_t)r.settings.megabytes << 20)
        {
            r.policy.rest(Clock::now());
            ++r.failed;
            return problem(folderFull(r.settings));
        }
        sendStage(Stage::Saving);
        LARGE_INTEGER until{};
        QueryPerformanceCounter(&until);
        auto file = folder_.newCapture();
        auto summary = file ? r.memory->snapshot(file->path()) : Result<SnapshotSummary>(std::unexpected(file.error()));
        r.policy.rest(Clock::now());
        if (summary)
        {
            if (because == SavedBecause::Stutter) r.policy.kept();
            ++r.saved;
            SavedCapture saved{ .file = fileName(file->path()), .because = because, .game = r.gameName, .seconds = summary->seconds, .slowMs = slow.ms,
                .process = r.gameProcess, .until = until.QuadPart };
            saved.warning = warningText(summary->eventsLost, summary->warnings);
            pipe_.send(toMessage(saved));
        }
        else
        {
            if (file) file->remove();
            ++r.failed;
            problem(summary.error().message);
        }
        sendStage(Stage::Recording);
    }

    void noticeSlow(Recording& r)
    {
        for (const LiveSlowFrame& slow : r.live->collect())
        {
            ++r.slow;
            if (!r.memory) continue;
            if (r.settings.automatic) r.policy.slowFrame(slow, Clock::now());
            if (r.late.process != slow.process || r.late.frames.size() == SlowFrames::kMost) tellSlow(r);
            r.late.process = slow.process;
            r.late.game = slow.process == r.gameProcess ? r.gameName : r.live->gameName();
            r.late.frames.push_back({ slow.end, slow.ms, slow.typicalMs });
        }
    }

    // Sent together once per second, because each message wakes the window up.
    void tellSlow(Recording& r)
    {
        if (!r.late.frames.empty()) pipe_.send(toMessage(r.late));
        r.late = {};
    }

    // Whatever depends on the time or on the game rather than on a message.
    void advance()
    {
        const auto now = Clock::now();
        if (countdownEnd_)
        {
            if (now >= *countdownEnd_) begin();
            else if (now >= nextTick_)
            {
                nextTick_ += kTick;
                sendStage(Stage::Countdown);
            }
            return;
        }
        if (!recording_) return;
        Recording& r = *recording_;
        if (r.live) noticeSlow(r);
        if (r.game && WaitForSingleObject(r.game.get(), 0) == WAIT_OBJECT_0)
        {
            r.game = UniqueHandle();
            if (r.settings.stopWithGame) return stop(SavedBecause::GameClosed);
        }
        if (r.until && now >= *r.until) return stop(SavedBecause::TimeLimit);
        if (now >= nextTick_)
        {
            // Counted from now and not from the previous tick: after a slow snapshot several would come in a row.
            nextTick_ = now + kTick;
            if (tick(r)) return stop(SavedBecause::SizeLimit);
        }
        if (const auto slow = r.policy.take(now)) snapshot(SavedBecause::Stutter, *slow);
    }

    // Once per second. Returns whether the recording has to stop.
    bool tick(Recording& r)
    {
        LiveStatus status;
        bool full = false;
        const auto now = Clock::now();
        const double since = std::chrono::duration<double>(now - std::exchange(r.lastTick, now)).count();
        if (r.live)
        {
            // These frames belong to the game there was until now, before looking for a new one.
            if (const uint64_t frames = r.live->takeFrames(); frames && r.gameProcess) r.played[r.gameProcess].frames += frames;
            r.live->update();
            followGame(r);
            const LiveSecond second = r.live->lastSecond(kSlicesPerSecond);
            status.game = r.live->gameName();
            if (!status.game.empty() && r.live->alive() && r.gameProcess)
            {
                r.followed += since;
                PlayedGame& played = r.played[r.gameProcess];
                played.process = r.gameProcess;
                played.seconds += since;
                status.played = played;
            }
            status.fps = second.fps;
            status.typicalMs = second.typicalMs;
            status.worstMs = second.worstMs;
            status.recentMs = second.slicesMs;
        }
        tellSlow(r);
        if (r.file)
        {
            const CaptureProgress progress = r.file->progress();
            status.bytes = progress.bytes;
            status.lost = progress.eventsLost;
            full = progress.full;
        }
        else status.lost = r.memory->eventsLost();
        status.following = r.following();
        status.saved = r.policy.saved();
        status.spent = r.memory && r.settings.automatic && r.policy.exhausted();
        status.marks = r.marks;
        if (r.until) status.left = std::max(0.0, std::chrono::duration<double>(*r.until - Clock::now()).count());
        pipe_.send(toMessage(status));
        return full;
    }

    static void followGame(Recording& r)
    {
        const uint32_t process = r.live->game();
        if (!process || process == r.gameProcess) return;
        r.gameProcess = process;
        const std::string before = std::exchange(r.gameName, r.live->gameName());
        r.severalGames |= !before.empty() && before != r.gameName;
        r.game = UniqueHandle(OpenProcess(SYNCHRONIZE, FALSE, process));
    }

    Pipe& pipe_;
    OutputFolder& folder_;
    Requests& requests_;
    bool configured_ = false;
    RecordingSettings settings_, starting_;
    std::unique_ptr<Recording> recording_;
    std::optional<Clock::time_point> countdownEnd_;
    Clock::time_point nextTick_;
};
}

Result<void> serve(const Options& options)
{
    auto pipe = Pipe::connect(options.pipe);
    if (!pipe) return std::unexpected(pipe.error());
    auto failed = [&](const Error& error) {
        (*pipe)->send(toMessage(Problem{ error.message }));
        return std::unexpected(error);
    };
    const KilledCapture killed = cleanUpKilledCapture();
    auto folder = OutputFolder::open(options.folder, options.proof);
    if (!folder) return failed(folder.error());
    auto requests = Requests::open(options);
    if (!requests) return failed(requests.error());
    RecordingService(**pipe, *folder, **requests).run(killed);
    return {};
}
}
