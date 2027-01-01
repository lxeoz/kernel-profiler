#pragma once
#include "gui/session_tracker.h"
#include "session/selection.h"
#include "session/session_library.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace kprof::gui
{
// The play sessions: the one being watched, the saved ones and the page that sums one up. The page takes the place of
// the start page, and comes back when a capture opened from it is closed.
class SessionPage
{
public:
    // leaveFilesAlone: nothing of the user's is written. For preparing images.
    SessionPage(std::function<void()> onChange, bool leaveFilesAlone);

    // ---- The session being watched
    void handle(const RecorderEvent& event, const remote::RecordingSettings& settings);
    const PlaySession* watching() const { return tracker_.current(); }
    // The session being watched, or the one that has just ended, if it shows more than a single capture would; otherwise empty.
    std::filesystem::path worthSeeing() const;
    void poll(bool recording, const NamingOptions& naming);
    void setCaptures(const std::filesystem::path& folder);
    void close();                                           // when the window closes: saves the session being watched

    // ---- The page
    void show(const std::filesystem::path& session);
    bool isOpen() const { return !open_.empty(); }
    const SessionLibrary& library() const { return library_; }
    std::string takeError() { return library_.takeError(); }
    bool settled() const { return library_.settled(); }
    // Returns the capture to open, if one was asked for.
    std::optional<std::filesystem::path> draw(float width);
    // The frame to select in a capture opened from this page, if one was clicked. Returned only once.
    std::optional<SelectionChange> takeJump(const std::filesystem::path& capture, const Trace& trace);

private:
    struct Jump
    {
        std::filesystem::path capture;
        uint32_t pid = 0;
        int64_t end = 0;
        double ms = 0;
    };
    void drawHeader(const StoredSession& stored, float width);
    void drawWork(const StoredSession& stored);
    void drawGame(const StoredSession& stored, const SessionGameSummary& game, float width);
    void drawCause(const StoredSession& stored, const SessionGameSummary& game, const SessionCause& cause, double most);
    void drawRest(const StoredSession& stored, const SessionGameSummary& game, SlowKnown known);
    template <class Wanted> void drawFrames(const StoredSession& stored, const SessionGameSummary& game, Wanted wanted);
    void drawCaptures(const StoredSession& stored);
    void openAt(const StoredSession& stored, const SessionStutter& stutter);

    const bool leaveFilesAlone_;
    SessionTracker tracker_;
    SessionLibrary library_;
    NamingOptions naming_;
    std::filesystem::path open_;
    bool askedToLook_ = false;                              // set once each time the page opens
    std::optional<std::filesystem::path> wanted_;
    std::optional<Jump> jump_;
    double copiedAt_ = -1;
};

// The list of the latest sessions, without the one being watched. Returns the one that was clicked.
std::optional<std::filesystem::path> drawSessions(const SessionLibrary& library, const PlaySession* watching, bool& all, float width);
}
