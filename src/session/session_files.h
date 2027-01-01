#pragma once
#include "session/document.h"
#include "session/play_session.h"

#include <filesystem>
#include <functional>
#include <stop_token>
#include <vector>

// Where the sessions are kept, and how each one finds and studies its captures.
//
// A session does not store the folder of its captures, only what identifies each file. So a session that came from
// somebody else cannot make this program open a file of its choice, or one on a server.
namespace kprof
{
std::filesystem::path sessionsFolder();                         // of this user
// at: value of QueryPerformanceCounter; 0 = now.
PlaySession beginSession(double slowMs, double slowRatio, int64_t at = 0);
void endSession(PlaySession& session, int64_t at = 0);
// Describes a capture that was just saved. until: the last moment in it, as a value of QueryPerformanceCounter; 0 = now.
Result<SessionCapture> describeCapture(const std::filesystem::path& file, uint32_t pid, int64_t until, double seconds);

// The name comes from the date, so saving a session again replaces its file.
std::filesystem::path sessionFile(const std::filesystem::path& folder, const PlaySession& session);
Result<void> saveSession(const std::filesystem::path& file, const PlaySession& session);
Result<PlaySession> loadSession(const std::filesystem::path& file);
std::vector<std::filesystem::path> listSessions(const std::filesystem::path& folder, size_t most);     // latest first
Result<void> deleteSession(const std::filesystem::path& folder, const std::filesystem::path& file);     // keeps its captures

// The current path of each capture of the session, whatever its name; empty if it is not in the folder.
std::vector<std::filesystem::path> findCaptures(const PlaySession& session, const std::filesystem::path& folder);

struct DigestedCapture
{
    SessionCapture capture;             // with State::Read
    std::string game;                   // the program that the frames belong to
    uint32_t pid = 0;
};
// Opens a capture and finds the cause of its slow frames: the ones that the session saw, and the ones that are slow by
// the limits of the session. It takes seconds, and as much memory as opening the capture in the window.
Result<DigestedCapture> digestCapture(const std::filesystem::path& file, const PlaySession& session, const SessionCapture& capture, const NamingOptions& naming,
    std::stop_token stop, const std::function<void(double)>& progress);
// Stores the outcome of digestCapture in the session, also if it failed.
void applyDigest(PlaySession& session, size_t capture, Result<DigestedCapture> digest);
}
