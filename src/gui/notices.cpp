#include "gui/notices.h"
#include "base/text.h"

#include <algorithm>
#include <format>
#include <utility>

namespace fs = std::filesystem;

namespace kprof::gui
{
namespace
{
// Appends a sentence, with a space before it if needed.
void addSentence(std::string& text, std::string sentence)
{
    if (sentence.empty()) return;
    if (!text.empty()) text += ' ';
    text += std::move(sentence);
}

std::string savedText(uint32_t files) { return files == 1 ? "One capture was saved." : std::format("{} captures were saved.", files); }

std::string nothingSavedText(const remote::WatchSummary& s)
{
    if (s.failed) return "Nothing could be saved.";
    if (!s.automatic) return "Nothing was saved: saving by itself was off, and you did not ask for it.";
    if (s.following == remote::Following::Failed) return "The frames could not be followed, so nothing was saved by itself.";
    if (!s.followed) return "No program showed frames steadily, as a game does, so nothing was saved.";
    if (s.slow == 1) return "One frame took too long, but the recording ended before it was saved.";
    if (s.slow) return std::format("{} frames took too long, but the recording ended before they were saved.", s.slow);
    return std::format("No frame went over the limit of {:g} ms and {:g} times the usual, so nothing was saved.", s.slowMs, s.slowRatio);
}
}

void Notices::add(RecordingNotice notice)
{
    if (std::ranges::contains(all_, notice)) return;
    all_.push_back(std::move(notice));
    if (all_.size() <= kMost) return;
    const auto warning = std::ranges::find_if(all_, [](const RecordingNotice& n) { return n.tone == RecordingNotice::Tone::Warning && !n.leftBehind; });
    all_.erase(warning == all_.end() ? all_.begin() : warning);
    ++leftOut_;
}

void Notices::remove(size_t index)
{
    if (index < all_.size()) all_.erase(all_.begin() + (ptrdiff_t)index);
    if (all_.empty()) leftOut_ = 0;
}

void Notices::opened(const fs::path& file)
{
    std::erase_if(all_, [&](const RecordingNotice& n) { return n.files.size() == 1 && n.files[0] == file && n.session.empty(); });
    if (all_.empty()) leftOut_ = 0;
}

void Notices::openedSession(const fs::path& session)
{
    std::erase_if(all_, [&](const RecordingNotice& n) { return !n.session.empty() && n.session == session; });
    if (all_.empty()) leftOut_ = 0;
}

void Notices::forgetLeftBehind()
{
    std::erase_if(all_, [](const RecordingNotice& n) { return n.leftBehind; });
    if (all_.empty()) leftOut_ = 0;
}

void Notices::forgetWarnings()
{
    std::erase_if(all_, [](const RecordingNotice& n) { return n.tone == RecordingNotice::Tone::Warning && n.files.empty() && n.session.empty() && !n.leftBehind; });
    if (all_.empty()) leftOut_ = 0;
}

std::string formatClock(double seconds)
{
    const auto s = (long long)std::max(seconds, 0.0);
    return s >= 3600 ? std::format("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60) : std::format("{}:{:02}", s / 60, s % 60);
}

RecordingNotice recordedNotice(const remote::SavedCapture& saved, const fs::path& file)
{
    RecordingNotice notice{ .tone = saved.warning.empty() && saved.because != remote::SavedBecause::SizeLimit ? RecordingNotice::Tone::Done : RecordingNotice::Tone::Warning, .files = { file } };
    const std::string clock = formatClock(saved.seconds);
    notice.text = !(saved.seconds > 0) ? "A recording was saved." : saved.game.empty() ? std::format("Recorded {}.", clock) : std::format("Recorded {} of {}.", clock, saved.game);
    if (saved.because == remote::SavedBecause::GameClosed) addSentence(notice.text, "It ended because the game closed.");
    if (saved.because == remote::SavedBecause::TimeLimit) addSentence(notice.text, "It ended at the time that was set.");
    if (saved.because == remote::SavedBecause::SizeLimit)
        addSentence(notice.text, "It ended early because of its size, because the disk was filling up or because another program stopped it. The capture is valid.");
    addSentence(notice.text, saved.warning);
    return notice;
}

RecordingNotice watchedNotice(const remote::WatchSummary& s, std::vector<fs::path> files, fs::path session)
{
    RecordingNotice notice{ .tone = s.failed || s.following == remote::Following::Failed ? RecordingNotice::Tone::Warning : RecordingNotice::Tone::Done, .files = std::move(files), .session = std::move(session) };
    const std::string clock = formatClock(s.followed);
    notice.text = !s.followed ? "Stopped watching." : s.game.empty() ? std::format("Watched for {}.", clock) : std::format("Watched {} for {}.", s.game, clock);
    addSentence(notice.text, s.saved ? savedText(s.saved) : nothingSavedText(s));
    if (s.saved && s.failed) addSentence(notice.text, s.failed == 1 ? "Another one could not be saved." : std::format("{} more could not be saved.", s.failed));
    if (!s.saved && s.missed && s.followed && s.automatic) addSentence(notice.text, "Windows did not tell about all the frames, so one may have gone unnoticed.");
    if (s.automatic && s.followed)
        notice.detail = "The time is that in which there was a game whose frames could be followed. A stop of two seconds or more counts as a pause or a loading screen, not as a slow frame.";
    return notice;
}

RecordingNotice leftBehindNotice()
{
    return { .text = "A recording was left open, because kprof.exe was killed or crashed. Windows may still be recording on its own.",
        .detail = "Ending it needs administrator permission. The next recording also does it by itself.", .leftBehind = true };
}

std::optional<RecordingNotice> recoveredNotice(const remote::Recovered& r, const fs::path& folder, bool asked)
{
    using enum remote::Recovered::State;
    RecordingNotice notice{ .tone = RecordingNotice::Tone::Done };
    if (r.state == Undone)
    {
        if (r.recording) addSentence(notice.text, "A recording that had been left open has been ended.");
        if (!r.file.empty())
        {
            addSentence(notice.text, "What it recorded is among the captures.");
            notice.files = { folder / widen(r.file) };
        }
        if (r.rate) addSentence(notice.text, "The sampling of Windows, which it had changed, is as it was.");
        // The capture named above is one of them.
        if (const uint32_t others = r.captures - std::min<uint32_t>(r.captures, !r.file.empty()); others == 1) addSentence(notice.text, "One capture that could not be opened now can.");
        else if (others) addSentence(notice.text, std::format("{} captures that could not be opened now can.", others));
        return notice;
    }
    if (!asked) return std::nullopt;
    if (r.state == Nothing) notice.text = "There was no recording left to end.";
    else notice.tone = RecordingNotice::Tone::Warning, notice.text = r.state == Live ? "Another recording is running, so nothing was ended. Stop it where it was started." : "The recording that was left open could not be ended.";
    return notice;
}

std::optional<Sound> soundOf(const RecorderEvent& event)
{
    using enum RecorderEvent::Kind;
    switch (event.kind)
    {
    case Started: return Sound::Started;
    case Ending: return Sound::Ended;
    case Saved: return Sound::Saved;
    case Marked: return Sound::Marked;
    case Lost: return Sound::Failed;
    // A recording that continues with something missing has not failed.
    case Problem: return event.goesOn ? std::nullopt : std::optional(Sound::Failed);
    default: return std::nullopt;
    }
}
}
