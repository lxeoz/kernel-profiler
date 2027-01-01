#pragma once
#include "session/session_files.h"
#include "session/session_summary.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>

namespace kprof
{
struct StoredSession
{
    std::filesystem::path file;
    PlaySession session;
    std::vector<std::filesystem::path> captures;        // see findCaptures
    SessionSummary summary;

    bool waiting() const { return summary.waiting > 0; }
};

// The sessions of this user. It works on a thread of its own, which also studies their captures: one at a time and only
// on request, because it is as much work as opening them. It pauses while this window records or the game is in front,
// to take no time from the game. The result is saved after each capture, so closing the program loses nothing. Another
// window may be writing the same session, so what it added is read before saving.
class SessionLibrary
{
public:
    using Digester = std::function<Result<DigestedCapture>(const std::filesystem::path&, const PlaySession&, const SessionCapture&, const NamingOptions&, std::stop_token,
        const std::function<void(double)>&)>;
    struct Options
    {
        std::filesystem::path folder;                               // empty = the one of this user
        // Called from any thread when there is something for poll() to collect.
        std::function<void()> onChange;
        Digester digest = digestCapture;                            // this and the next one can be replaced by tests
        std::function<bool(const PlaySession&)> beingPlayed;        // empty = whether its window is in front
        std::chrono::milliseconds lookAgain{ 3000 };                // how often to check whether the pause is over
    };

    explicit SessionLibrary(Options options);
    ~SessionLibrary();
    SessionLibrary(const SessionLibrary&) = delete;
    SessionLibrary& operator=(const SessionLibrary&) = delete;

    void open(std::filesystem::path captures);              // the folder of the captures; call it again to refresh
    void store(PlaySession session);
    void remove(std::filesystem::path file);
    std::filesystem::path fileOf(const PlaySession& session) const { return sessionFile(folder_, session); }

    void study(std::filesystem::path file, NamingOptions naming);   // the captures that wait and, again, the ones that failed
    void stopStudying();
    void setRecording(bool recording);

    // ---- For the interface thread
    bool poll();                                            // whether there is anything new
    const std::vector<std::shared_ptr<const StoredSession>>& sessions() const { return shown_; }     // latest first
    std::shared_ptr<const StoredSession> find(const std::filesystem::path& file) const;

    struct Work
    {
        std::filesystem::path file;                         // of the session; empty = nothing is being studied
        uint32_t left = 0;                                  // captures left, including the current one
        double progress = 0;                                // of the current one
        bool paused = false;                                // until the game or the recording ends
    };
    Work work() const;
    std::string takeError();
    bool settled() const;

private:
    using Order = std::function<void()>;
    void submit(Order order);
    void run(std::stop_token stop);
    void readAll();
    void refresh(StoredSession& stored);
    void publish();
    bool studyNext(std::stop_token stop);                   // false if it has to wait
    void showWork(const StoredSession& stored, double progress, bool paused);
    void complain(std::string message);

    const std::filesystem::path folder_;
    const Options options_;

    std::vector<std::shared_ptr<const StoredSession>> shown_;       // interface thread only

    std::map<std::filesystem::path, StoredSession, std::greater<>> stored_;        // working thread only, like the next ones
    std::filesystem::path captures_;
    std::set<std::filesystem::path> asked_;
    NamingOptions naming_;

    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    std::vector<Order> queue_;
    std::optional<std::vector<std::shared_ptr<const StoredSession>>> found_;
    std::stop_source study_;                                // stops the capture that is being studied
    Work work_;
    std::string error_;
    bool working_ = true, fresh_ = false;
    std::atomic<bool> recording_ = false;
    std::jthread thread_;                                   // last, because it uses the rest
};
}
