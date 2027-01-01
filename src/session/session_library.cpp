#include "session/session_library.h"

#include <windows.h>

#include <algorithm>
#include <exception>
#include <new>

namespace fs = std::filesystem;

namespace kprof
{
namespace
{
constexpr size_t kMostSessions = 200;

bool isInFront(const PlaySession& session)
{
    DWORD pid = 0;
    if (const HWND window = GetForegroundWindow()) GetWindowThreadProcessId(window, &pid);
    return pid && std::ranges::contains(session.games, pid, &SessionGame::pid);
}

// The session of the file, where another window may have added something, with what is known here about its captures.
PlaySession joined(PlaySession file, const PlaySession& here)
{
    for (const SessionGame& game : here.games) file.played(game.pid, game.name, game.seconds, game.frames);
    for (SessionCapture& capture : file.captures)
    {
        const auto same = std::ranges::find_if(here.captures, [&](const SessionCapture& c) { return c.bytes == capture.bytes && c.written == capture.written; });
        if (same != here.captures.end() && capture.state != SessionCapture::State::Read) capture = *same;
    }
    return file;
}
}

SessionLibrary::SessionLibrary(Options options)
    : folder_(options.folder.empty() ? sessionsFolder() : options.folder), options_(std::move(options)), thread_([this](std::stop_token stop) { run(stop); })
{
}

SessionLibrary::~SessionLibrary()
{
    thread_.request_stop();
    std::scoped_lock lock(mutex_);
    study_.request_stop();
}

void SessionLibrary::open(fs::path captures)
{
    submit([this, captures = std::move(captures)] {
        captures_ = captures;
        for (auto& [file, stored] : stored_) refresh(stored);
    });
}

void SessionLibrary::store(PlaySession session)
{
    submit([this, session = std::move(session)] {
        StoredSession stored{ .file = fileOf(session), .session = session };
        if (auto saved = saveSession(stored.file, session); !saved) complain(saved.error().message);
        refresh(stored);
        stored_.insert_or_assign(stored.file, std::move(stored));
    });
}

void SessionLibrary::remove(fs::path file)
{
    submit([this, file = std::move(file)] {
        if (auto done = deleteSession(folder_, file); !done) return complain(done.error().message);
        stored_.erase(file);
        asked_.erase(file);
    });
    std::scoped_lock lock(mutex_);
    study_.request_stop();
}

void SessionLibrary::study(fs::path file, NamingOptions naming)
{
    submit([this, file = std::move(file), naming = std::move(naming)] {
        const auto stored = stored_.find(file);
        if (stored == stored_.end()) return;
        for (SessionCapture& capture : stored->second.session.captures)
            if (capture.state == SessionCapture::State::Failed) capture.state = SessionCapture::State::Waiting;
        refresh(stored->second);
        asked_.insert(file);
        naming_ = naming;
    });
}

void SessionLibrary::stopStudying()
{
    submit([this] { asked_.clear(); });
    std::scoped_lock lock(mutex_);
    study_.request_stop();
}

void SessionLibrary::setRecording(bool recording)
{
    if (recording_.exchange(recording) == recording) return;
    std::scoped_lock lock(mutex_);
    if (recording) study_.request_stop();
    else changed_.notify_one();
}

void SessionLibrary::submit(Order order)
{
    {
        std::scoped_lock lock(mutex_);
        queue_.push_back(std::move(order));
    }
    changed_.notify_one();
}

void SessionLibrary::run(std::stop_token stop)
{
    // Studying a capture can use all the CPU that is free, but nothing else on the PC should wait for it.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    readAll();
    publish();
    bool waits = true;
    for (;;)
    {
        std::vector<Order> batch;
        {
            std::unique_lock lock(mutex_);
            working_ = false;
            auto ordered = [&] { return !queue_.empty(); };
            if (asked_.empty()) changed_.wait(lock, stop, ordered);
            else if (waits) changed_.wait_for(lock, stop, options_.lookAgain, ordered);
            batch = std::exchange(queue_, {});
            // Pending orders are carried out even when closing: the last one stores the end of a session.
            if (batch.empty() && stop.stop_requested()) return;
            working_ = true;
        }
        for (const Order& order : batch) order();
        if (!batch.empty()) publish();
        waits = !studyNext(stop);
    }
}

void SessionLibrary::readAll()
{
    for (const fs::path& file : listSessions(folder_, kMostSessions))
        if (auto session = loadSession(file))      // the damaged ones are skipped
        {
            StoredSession stored{ .file = file, .session = std::move(*session) };
            refresh(stored);
            stored_.emplace(file, std::move(stored));
        }
}

// The captures may have been deleted, moved or renamed since the last time.
void SessionLibrary::refresh(StoredSession& stored)
{
    stored.captures = findCaptures(stored.session, captures_);
    std::vector<bool> there;
    for (const fs::path& capture : stored.captures) there.push_back(!capture.empty());
    stored.summary = summarizeSession(stored.session, there);
}

void SessionLibrary::publish()
{
    std::vector<std::shared_ptr<const StoredSession>> all;
    for (const auto& [file, stored] : stored_) all.push_back(std::make_shared<StoredSession>(stored));
    {
        std::scoped_lock lock(mutex_);
        found_ = std::move(all);
        fresh_ = true;
    }
    if (options_.onChange) options_.onChange();
}

void SessionLibrary::showWork(const StoredSession& stored, double progress, bool paused)
{
    {
        std::scoped_lock lock(mutex_);
        work_ = { stored.file, stored.summary.waiting, progress, paused };
    }
    if (options_.onChange) options_.onChange();
}

bool SessionLibrary::studyNext(std::stop_token stop)
{
    std::erase_if(asked_, [&](const fs::path& file) {
        const auto stored = stored_.find(file);
        return stored == stored_.end() || !stored->second.waiting();
    });
    if (asked_.empty())
    {
        std::scoped_lock lock(mutex_);
        const bool worked = !std::exchange(work_, {}).file.empty();
        if (worked) fresh_ = true;
        return false;
    }
    StoredSession& stored = stored_.at(*asked_.rbegin());
    auto mustWait = [&] { return recording_ || (options_.beingPlayed ? options_.beingPlayed(stored.session) : isInFront(stored.session)); };
    if (mustWait())
    {
        showWork(stored, 0, true);
        return false;
    }
    size_t next = 0;
    while (stored.captures[next].empty() || stored.session.captures[next].state != SessionCapture::State::Waiting) ++next;

    std::stop_source source;
    {
        std::scoped_lock lock(mutex_);
        if (stop.stop_requested() || recording_) return false;
        study_ = source;
    }
    showWork(stored, 0, false);
    auto digest = [&]() -> Result<DigestedCapture> {
        // A capture that is too large must not end the program.
        try
        {
            return options_.digest(stored.captures[next], stored.session, stored.session.captures[next], naming_, source.get_token(), [&](double progress) {
                // The user went back to playing.
                if (mustWait()) source.request_stop();
                showWork(stored, progress, false);
            });
        }
        catch (const std::bad_alloc&) { return fail("Not enough memory for this capture."); }
        catch (const std::exception& e) { return fail(std::string("Unexpected error: ") + e.what()); }
    }();
    if (source.stop_requested()) return false;      // the capture stays waiting
    // Another window, the one that was watching, may have added to this session meanwhile.
    applyDigest(stored.session, next, std::move(digest));
    if (auto latest = loadSession(stored.file)) stored.session = joined(std::move(*latest), stored.session);
    refresh(stored);
    if (auto saved = saveSession(stored.file, stored.session); !saved) complain(saved.error().message);
    publish();
    return true;
}

void SessionLibrary::complain(std::string message)
{
    std::scoped_lock lock(mutex_);
    error_ = std::move(message);
}

bool SessionLibrary::poll()
{
    std::scoped_lock lock(mutex_);
    if (!std::exchange(fresh_, false)) return false;
    if (found_) shown_ = *std::exchange(found_, {});
    return true;
}

std::shared_ptr<const StoredSession> SessionLibrary::find(const fs::path& file) const
{
    const auto stored = std::ranges::find(shown_, file, [](const auto& s) { return s->file; });
    return stored == shown_.end() ? nullptr : *stored;
}

SessionLibrary::Work SessionLibrary::work() const
{
    std::scoped_lock lock(mutex_);
    return work_;
}

std::string SessionLibrary::takeError()
{
    std::scoped_lock lock(mutex_);
    return std::exchange(error_, {});
}

bool SessionLibrary::settled() const
{
    std::scoped_lock lock(mutex_);
    return queue_.empty() && !working_ && !fresh_ && work_.file.empty();
}
}
