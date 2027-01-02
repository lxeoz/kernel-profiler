#include "session/session_summary.h"
#include "analysis/formatters.h"
#include "base/text.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <unordered_set>

namespace kprof
{
namespace
{
constexpr double kBriefSeconds = 60;

struct Interval
{
    int64_t t0 = 0, t1 = 0;
};

// Whether two measurements, live or from captures, are of the same frame. The ends differ a little, but two different
// frames never share half of one.
bool sameFrame(Interval a, Interval b)
{
    const int64_t shared = std::min(a.t1, b.t1) - std::max(a.t0, b.t0), shorter = std::min(a.t1 - a.t0, b.t1 - b.t0);
    return shorter > 0 && shared * 2 >= shorter;
}

bool overlap(Interval a, Interval b) { return a.t0 < b.t1 && b.t0 < a.t1; }

struct Found
{
    SessionStutter stutter;
    const SlowDigest* cause = nullptr;      // null if it is not known
};

class Summary
{
public:
    Summary(const PlaySession& session, const std::vector<bool>& there) : session_(session), there_(there) {}

    SessionSummary make()
    {
        SessionSummary out;
        out.seconds = session_.seconds(session_.lastMoment());
        countCaptures(out);
        for (const SessionGame& game : session_.games) place(game, out);
        found_.resize(out.games.size());
        for (const SessionSlow& slow : session_.slow)
        {
            // With the figures seen live, so that the total does not change while the captures are being studied.
            const int64_t length = std::max(int64_t(1), (int64_t)(slow.ms * (double)session_.frequency / 1000));
            look(slow.game, { slow.end - length, slow.end }, slow.ms, slow.usualMs);
        }
        addOnlyInCaptures();
        for (size_t i = 0; i < out.games.size(); ++i) finish(out.games[i], found_[i]);
        // A program that was followed for a moment and had no slow frames is not worth a section.
        if (std::ranges::any_of(out.games, [](const SessionGameSummary& g) { return g.slow > 0; }))
            std::erase_if(out.games, [](const SessionGameSummary& g) { return !g.slow && g.seconds < kBriefSeconds; });
        std::ranges::stable_sort(out.games, std::ranges::greater(), [](const SessionGameSummary& g) { return std::pair(g.seconds, g.slow); });
        return out;
    }

private:
    bool isThere(size_t capture) const { return capture >= there_.size() || there_[capture]; }

    void countCaptures(SessionSummary& out) const
    {
        for (size_t i = 0; i < session_.captures.size(); ++i)
        {
            const SessionCapture::State state = session_.captures[i].state;
            if (!isThere(i)) ++out.missing;
            else if (state == SessionCapture::State::Waiting) ++out.waiting;
            else if (state == SessionCapture::State::Failed) ++out.failed;
        }
    }

    // A game that was closed and opened again is still the same game.
    void place(const SessionGame& game, SessionSummary& out)
    {
        const std::string name = lowerCase(game.name);
        auto same = std::ranges::find(out.games, name, [](const SessionGameSummary& g) { return lowerCase(g.name); });
        if (same == out.games.end()) same = out.games.insert(out.games.end(), SessionGameSummary{ .name = game.name });
        same->seconds += game.seconds;
        same->frames += game.frames;
        count(*same, SlowKnown::NotRecorded, game.leftOut, game.leftOutMs);
        place_.push_back((size_t)(same - out.games.begin()));
    }

    static void count(SessionGameSummary& game, SlowKnown known, uint32_t frames, double lostMs)
    {
        game.slow += frames;
        game.lostMs += lostMs;
        game.known[(size_t)known] += frames;
        game.knownMs[(size_t)known] += lostMs;
    }

    // Adds a frame, with everything that the captures say about it. Several of them can hold it.
    void look(uint32_t game, Interval frame, double ms, double usualMs)
    {
        Found found{ { .end = frame.t1, .ms = ms, .usualMs = usualMs, .pid = session_.games[game].pid } };
        bool waiting = false, read = false, lost = false;
        for (uint32_t i = 0; i < session_.captures.size(); ++i)
        {
            const SessionCapture& capture = session_.captures[i];
            if (!overlap(frame, { capture.t0, capture.t1 })) continue;
            if (capture.state == SessionCapture::State::Read) read = true;
            else if (capture.state == SessionCapture::State::Failed || !isThere(i)) lost = true;
            else waiting = true;
            if (found.stutter.capture == kNoIndex || !isThere(found.stutter.capture)) found.stutter.capture = i;
            for (const SlowDigest& digest : capture.frames)
            {
                if (digest.pid != found.stutter.pid || !sameFrame(frame, { digest.t0, digest.t1 })) continue;
                used_.insert(&digest);
                if (digest.key.empty() || (found.cause && !(digest.conclusive && !found.cause->conclusive))) continue;
                found.cause = &digest;
                found.stutter.capture = i;
            }
        }
        found.stutter.known = found.cause ? SlowKnown::Explained : waiting ? SlowKnown::Waiting : read ? SlowKnown::Unexplained : lost ? SlowKnown::Lost : SlowKnown::NotRecorded;
        found_[place_[game]].push_back(std::move(found));
    }

    // Slow frames that were not seen live, because the game had not been recognized yet, but are in a capture.
    void addOnlyInCaptures()
    {
        for (const SessionCapture& capture : session_.captures)
            for (const SlowDigest& digest : capture.frames)
            {
                if (used_.contains(&digest)) continue;
                const auto game = std::ranges::find(session_.games, digest.pid, &SessionGame::pid);
                if (game == session_.games.end()) continue;
                // It may be one of those that were only counted, and it would count twice.
                if (game->leftOut && !session_.slow.empty() && digest.t1 > session_.slow.back().end) continue;
                look((uint32_t)(game - session_.games.begin()), { digest.t0, digest.t1 }, digest.ms, digest.usualMs);
            }
    }

    static void finish(SessionGameSummary& game, std::vector<Found>& found)
    {
        std::ranges::stable_sort(found, {}, [](const Found& f) { return f.stutter.end; });
        std::map<std::string_view, SessionCause> causes;
        for (Found& f : found)
        {
            SessionStutter& stutter = f.stutter;
            count(game, stutter.known, 1, stutter.lostMs());
            if (f.cause)
            {
                SessionCause& cause = causes[f.cause->key];
                if (!cause.frames) cause.key = f.cause->key, cause.title = f.cause->title, cause.group = f.cause->group;
                ++cause.frames;
                cause.conclusive += f.cause->conclusive;
                cause.lostMs += stutter.lostMs();
                if (cause.worst == kNoIndex || stutter.lostMs() > game.stutters[cause.worst].lostMs()) cause.worst = (uint32_t)game.stutters.size();
                stutter.group = f.cause->group;
                stutter.conclusive = f.cause->conclusive;
                stutter.title = f.cause->title;
                stutter.detail = f.cause->detail;
            }
            game.stutters.push_back(std::move(stutter));
        }
        for (auto& [key, cause] : causes) game.causes.push_back(std::move(cause));
        std::ranges::stable_sort(game.causes, std::ranges::greater(), &SessionCause::lostMs);
    }

    const PlaySession& session_;
    const std::vector<bool>& there_;
    std::vector<size_t> place_;                         // of each PlaySession::games in SessionSummary::games
    std::vector<std::vector<Found>> found_;             // parallel to SessionSummary::games
    std::unordered_set<const SlowDigest*> used_;        // matched to a frame seen live
};

// Saving a capture takes a few seconds of disk and CPU, which can affect the game.
constexpr double kSavingSeconds = 5;

uint32_t rightAfterSaving(const PlaySession& session, const SessionSummary& summary)
{
    uint32_t count = 0;
    for (const SessionGameSummary& game : summary.games)
        for (const SessionStutter& stutter : game.stutters)
            count += stutter.known == SlowKnown::NotRecorded && std::ranges::any_of(session.captures, [&](const SessionCapture& c) {
                return stutter.end > c.t1 && session.seconds(stutter.end) - session.seconds(c.t1) < kSavingSeconds; });
    return count;
}

std::string programText(const std::string& name) { return name.empty() ? "A program that could not be identified" : name; }

std::string framesText(uint32_t frames, double lostMs) { return countText(frames, "slow frame", "slow frames") + ", " + lostText(lostMs); }
}

std::string_view slowKnownText(SlowKnown known)
{
    switch (known)
    {
    case SlowKnown::Explained:   return "Explained by a capture";
    case SlowKnown::Unexplained: return "In a capture that shows no clear cause";
    case SlowKnown::Waiting:     return "In a capture that has not been looked at yet";
    case SlowKnown::Lost:        return "In a capture that is gone or could not be read";
    case SlowKnown::NotRecorded: break;
    }
    return "Not recorded, so the cause is not known";
}

std::string lostText(double ms) { return ms >= 1000 ? std::format("{:.2f} s", ms / 1000) : ms >= 100 ? std::format("{:.0f} ms", ms) : std::format("{:.1f} ms", ms); }

SessionSummary summarizeSession(const PlaySession& session, const std::vector<bool>& there) { return Summary(session, there).make(); }

std::string clockText(double seconds)
{
    const int64_t s = seconds > 0 ? std::llround(seconds) : 0;
    return s >= 3600 ? std::format("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60) : std::format("{}:{:02}", s / 60, s % 60);
}

std::string sessionDate(int64_t date)
{
    const FILETIME utc{ (DWORD)date, (DWORD)(date >> 32) };
    SYSTEMTIME time{}, local{};
    if (date <= 0 || !FileTimeToSystemTime(&utc, &time) || !SystemTimeToTzSpecificLocalTime(nullptr, &time, &local)) return "Unknown date";
    return std::format("{:04}-{:02}-{:02} {:02}:{:02}", local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute);
}

std::string gameText(const SessionGameSummary& game)
{
    const std::string played = std::format("{} in {}", countText(game.frames, "frame", "frames"), clockText(game.seconds));
    if (!game.slow) return std::format("{}: no slow frames. {}.", programText(game.name), played);
    return std::format("{}: {} cost {}. {}.", programText(game.name), countText(game.slow, "slow frame", "slow frames"), lostText(game.lostMs), played);
}

std::string causeText(const SessionCause& cause)
{
    std::string out = framesText(cause.frames, cause.lostMs) + ".";
    if (const std::string_view doubt = cause.doubt(); !doubt.empty()) out += std::format(" {}.", doubt);
    return out;
}

std::vector<std::string> sessionNotes(const PlaySession& session, const SessionSummary& summary)
{
    std::vector<std::string> notes;
    notes.push_back(std::format("A slow frame here is one that took more than {:g} ms and {:g} times the usual. What took longer than {:.0f} seconds counts as a pause or a loading screen. A capture can show more of them, because there shorter ones count too.",
        session.slowMs, session.slowRatio, PlaySession::kPauseMs / 1000));
    uint32_t unknown = 0;
    for (const SessionGameSummary& game : summary.games) unknown += game.known[(size_t)SlowKnown::NotRecorded];
    if (unknown) notes.push_back("Only a capture can tell the cause. Those that were not recorded may have had the same causes as the others or different ones.");
    if (const uint32_t after = rightAfterSaving(session, summary))
        notes.push_back(std::format("{} of them came less than {:.0f} seconds after a capture began to be saved. Saving can itself slow the game down.", after, kSavingSeconds));
    if (summary.waiting) notes.push_back(countText(summary.waiting, "capture has", "captures have") + " not been looked at yet.");
    if (summary.missing) notes.push_back(countText(summary.missing, "capture is", "captures are") + " no longer in the captures folder.");
    if (summary.failed) notes.push_back(countText(summary.failed, "capture", "captures") + " could not be read.");
    if (session.capturesLeftOut) notes.push_back(countText(session.capturesLeftOut, "capture was", "captures were") + " saved beyond what a session keeps, and nothing here comes from them.");
    if (session.missed) notes.push_back("Not all of the frames could be looked at while playing, so there may have been more slow ones.");
    if (!session.ended) notes.push_back("The session did not end normally or is still going on, so its last part may be missing.");
    return notes;
}

std::string sessionText(const PlaySession& session, const SessionSummary& summary)
{
    std::string out = std::format("Session of {}, {} long\n", sessionDate(session.date), clockText(summary.seconds));
    if (summary.games.empty()) out += "\nNo game was seen.\n";
    for (const SessionGameSummary& game : summary.games)
    {
        out += "\n" + gameText(game) + "\n";
        for (const SessionCause& cause : game.causes) out += "- " + cause.title + ": " + causeText(cause) + "\n";
        for (const SlowKnown known : { SlowKnown::Unexplained, SlowKnown::Waiting, SlowKnown::Lost, SlowKnown::NotRecorded })
            if (const uint32_t frames = game.known[(size_t)known]) out += std::format("- {}: {}.\n", slowKnownText(known), framesText(frames, game.knownMs[(size_t)known]));
    }
    out += "\n";
    for (const std::string& note : sessionNotes(session, summary)) out += note + "\n";
    return out;
}
}
