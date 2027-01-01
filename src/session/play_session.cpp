#include "session/play_session.h"
#include "base/text.h"

#include <algorithm>
#include <charconv>
#include <format>

namespace kprof
{
namespace
{
constexpr std::string_view kHeader = "kprof-session";
constexpr int kVersion = 1;
constexpr double kDay = 86'400, kLongestDays = 31, kLongestMs = 1e7;
constexpr int64_t kLongestBefore = 3600;    // seconds

// A name can contain anything, but in this format tabs and line breaks separate fields and lines.
std::string clean(std::string_view text)
{
    std::string out(text.substr(0, PlaySession::kMostText));
    if (out.size() < text.size())
        while (!out.empty() && ((unsigned char)text[out.size()] & 0xC0) == 0x80) out.pop_back();      // not half a UTF-8 character
    std::ranges::replace_if(out, [](char c) { return (unsigned char)c < 0x20 || c == 0x7F; }, ' ');
    return out;
}

bool isPlainName(std::string_view name)
{
    return !name.empty() && name.find_first_of("\\/:*?\"<>|") == std::string_view::npos && name.size() > 4 && equalsNoCase(name.substr(name.size() - 4), ".etl");
}

// Reads the fields of a line in order. One that is missing or wrong makes finished() false for the whole line.
class Fields
{
public:
    explicit Fields(std::string_view line) : rest_(line) {}

    std::string_view next()
    {
        if (over_) { good_ = false; return {}; }
        const size_t end = rest_.find('\t');
        const std::string_view piece = rest_.substr(0, end);
        if (end == std::string_view::npos) over_ = true;
        else rest_.remove_prefix(end + 1);
        return piece;
    }

    template <class Number> void read(Number& value, Number low, Number high)
    {
        const std::string_view piece = next();
        Number parsed{};
        const auto [stop, error] = std::from_chars(piece.data(), piece.data() + piece.size(), parsed);
        // Not "< low || > high", which would accept NaN.
        if (error != std::errc() || stop != piece.data() + piece.size() || !(parsed >= low && parsed <= high)) good_ = false;
        else value = parsed;
    }

    void read(bool& value)
    {
        int number = 0;
        read(number, 0, 1);
        value = number == 1;
    }

    void read(std::string& value) { value = clean(next()); }
    void check(bool condition) { good_ = good_ && condition; }
    bool finished() const { return good_ && over_; }

private:
    std::string_view rest_;
    bool good_ = true, over_ = false;
};

// Checks everything, because the file may be damaged or come from anybody.
class Reader
{
public:
    Result<PlaySession> read(std::string_view text)
    {
        if (text.size() > kMostSessionBytes) return damaged();
        if (auto header = readHeader(takeLine(text)); !header) return std::unexpected(header.error());
        while (!text.empty() && !ended_)
            if (!readLine(takeLine(text))) return damaged();
        // The "end" line proves that nothing is missing.
        if (!ended_ || !text.empty()) return damaged();
        std::ranges::stable_sort(session_.slow, {}, &SessionSlow::end);
        for (SessionCapture& capture : session_.captures) std::ranges::stable_sort(capture.frames, {}, &SlowDigest::t0);
        return std::move(session_);
    }

private:
    static std::unexpected<Error> damaged() { return fail("The file of this session is damaged."); }

    static std::string_view takeLine(std::string_view& text)
    {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        return line;
    }

    static Result<void> readHeader(std::string_view line)
    {
        Fields f(line);
        int version = 0;
        const bool named = f.next() == kHeader;
        f.read(version, 1, 1'000'000);
        if (!named || !f.finished()) return fail("This is not a session of Kernel-Profiler.");
        if (version > kVersion) return fail("This session was saved by a newer version of Kernel-Profiler.");
        return {};
    }

    bool readLine(std::string_view line)
    {
        Fields f(line);
        const std::string_view what = f.next();
        if (what == "began") return !began_ && (began_ = true) && readBeginning(f);
        if (!began_) return false;
        if (what == "game") return readGame(f);
        if (what == "slow") return readSlow(f);
        if (what == "capture") return readCapture(f);
        if (what == "frame") return readFrame(f);
        return what == "end" && readEnd(f);
    }

    bool readBeginning(Fields& f)
    {
        f.read(session_.date, INT64_MIN, INT64_MAX);
        f.read(session_.began, int64_t(1), INT64_MAX / 2);
        f.read(session_.frequency, int64_t(1000), int64_t(10'000'000'000));
        f.read(session_.slowMs, 0.0, kLongestMs);
        f.read(session_.slowRatio, 0.0, 1000.0);
        return f.finished();
    }

    // Moments can be a little before the beginning, because the captures hold what happened just before they were saved.
    void moment(Fields& f, int64_t& value) const
    {
        const int64_t second = session_.frequency;
        f.read(value, std::max(int64_t(1), session_.began - kLongestBefore * second), session_.began + (int64_t)(kDay * kLongestDays) * second);
    }

    bool readGame(Fields& f)
    {
        SessionGame game;
        f.read(game.pid, 1u, UINT32_MAX);
        f.read(game.seconds, 0.0, kDay * kLongestDays);
        f.read(game.frames, uint64_t(0), uint64_t(1) << 40);
        f.read(game.leftOut, 0u, UINT32_MAX);
        f.read(game.leftOutMs, 0.0, 1e12);
        f.read(game.name);
        if (!f.finished() || session_.games.size() == PlaySession::kMostGames) return false;
        session_.games.push_back(std::move(game));
        return true;
    }

    bool readSlow(Fields& f)
    {
        SessionSlow slow;
        f.read(slow.game, 0u, UINT32_MAX);
        moment(f, slow.end);
        f.read(slow.ms, 0.0, kLongestMs);
        f.read(slow.usualMs, 0.0, slow.ms);
        if (!f.finished() || slow.game >= session_.games.size() || session_.slow.size() == PlaySession::kMostSlow) return false;
        session_.slow.push_back(slow);
        return true;
    }

    bool readCapture(Fields& f)
    {
        SessionCapture capture;
        int state = 0;
        f.read(capture.bytes, uint64_t(0), UINT64_MAX);
        f.read(capture.written, INT64_MIN, INT64_MAX);
        f.read(capture.pid, 0u, UINT32_MAX);
        moment(f, capture.t0);
        moment(f, capture.t1);
        f.read(state, 0, (int)SessionCapture::State::Failed);
        f.read(capture.file);
        f.read(capture.problem);
        f.check(capture.t1 >= capture.t0 && isPlainName(capture.file));
        if (!f.finished() || session_.captures.size() == PlaySession::kMostCaptures) return false;
        capture.state = (SessionCapture::State)state;
        session_.captures.push_back(std::move(capture));
        return true;
    }

    // Belongs to the last capture read.
    bool readFrame(Fields& f)
    {
        SlowDigest frame;
        uint32_t group = 0;
        f.read(frame.pid, 1u, UINT32_MAX);
        moment(f, frame.t0);
        moment(f, frame.t1);
        f.read(frame.ms, 0.0, kLongestMs);
        f.read(frame.usualMs, 0.0, frame.ms);
        f.read(frame.conclusive);
        f.read(group, 0u, (uint32_t)kCauseGroups - 1);
        f.read(frame.key);
        f.read(frame.title);
        f.read(frame.detail);
        f.check(frame.t1 > frame.t0 && frame.key.empty() == frame.title.empty() && !(frame.key.empty() && frame.conclusive));
        if (!f.finished() || session_.captures.empty() || ++frames_ > PlaySession::kMostDigests) return false;
        frame.group = (CauseGroup)group;
        session_.captures.back().frames.push_back(std::move(frame));
        return true;
    }

    bool readEnd(Fields& f)
    {
        bool finished = false;
        int64_t ended = 0;
        f.read(finished);
        if (finished) moment(f, ended);
        else f.read(ended, int64_t(0), int64_t(0));
        f.read(session_.missed);
        f.read(session_.capturesLeftOut, 0u, UINT32_MAX);
        f.check(!finished || ended >= session_.began);
        session_.ended = ended;
        ended_ = f.finished();
        return ended_;
    }

    PlaySession session_;
    size_t frames_ = 0;
    bool began_ = false, ended_ = false;
};
}

SessionGame* PlaySession::game(uint32_t pid, std::string_view name)
{
    if (!pid) return nullptr;
    const std::string plain = clean(name);
    // The name is compared too, because Windows gives the number of a closed program to another one.
    const auto known = std::ranges::find_if(games, [&](const SessionGame& g) { return g.pid == pid && (g.name.empty() || plain.empty() || equalsNoCase(g.name, plain)); });
    if (known != games.end())
    {
        if (known->name.empty()) known->name = plain;
        return &*known;
    }
    if (games.size() == kMostGames)
    {
        missed = true;
        return nullptr;
    }
    return &games.emplace_back(SessionGame{ .name = plain, .pid = pid });
}

void PlaySession::played(uint32_t pid, std::string_view name, double seconds, uint64_t frames)
{
    SessionGame* g = game(pid, name);
    if (!g) return;
    g->seconds = std::max(g->seconds, seconds);
    g->frames = std::max(g->frames, frames);
}

void PlaySession::playedMore(uint32_t pid, std::string_view name, double seconds, uint64_t frames)
{
    if (SessionGame* g = game(pid, name)) g->seconds += seconds, g->frames += frames;
}

void PlaySession::addSlow(uint32_t pid, std::string_view name, int64_t end, double ms, double usualMs)
{
    SessionGame* g = game(pid, name);
    if (!g || !(ms > 0) || !(usualMs >= 0 && usualMs <= ms)) return;
    if (slow.size() == kMostSlow)
    {
        ++g->leftOut;
        g->leftOutMs += ms - usualMs;
        return;
    }
    const SessionSlow frame{ end, ms, usualMs, (uint32_t)(g - games.data()) };
    slow.insert(std::ranges::upper_bound(slow, end, {}, &SessionSlow::end), frame);
}

void PlaySession::addCapture(SessionCapture capture)
{
    if (captures.size() == kMostCaptures) ++capturesLeftOut;
    else captures.push_back(std::move(capture));
}

int64_t PlaySession::lastMoment() const
{
    int64_t last = std::max(began, ended);
    if (!slow.empty()) last = std::max(last, slow.back().end);
    for (const SessionCapture& capture : captures) last = std::max(last, capture.t1);
    return last;
}

std::string writeSession(const PlaySession& s)
{
    std::string out = std::format("{}\t{}\nbegan\t{}\t{}\t{}\t{}\t{}\n", kHeader, kVersion, s.date, s.began, s.frequency, s.slowMs, s.slowRatio);
    auto line = [&]<class... Args>(std::format_string<Args...> text, Args&&... args) { std::format_to(std::back_inserter(out), text, std::forward<Args>(args)...); };
    for (const SessionGame& g : s.games) line("game\t{}\t{:.1f}\t{}\t{}\t{:.2f}\t{}\n", g.pid, g.seconds, g.frames, g.leftOut, g.leftOutMs, clean(g.name));
    for (const SessionSlow& f : s.slow) line("slow\t{}\t{}\t{:.2f}\t{:.2f}\n", f.game, f.end, f.ms, f.usualMs);
    size_t frames = 0;
    for (const SessionCapture& c : s.captures)
    {
        line("capture\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n", c.bytes, c.written, c.pid, c.t0, c.t1, (int)c.state, clean(c.file), clean(c.problem));
        for (const SlowDigest& f : c.frames)
            if (++frames <= PlaySession::kMostDigests)
                line("frame\t{}\t{}\t{}\t{:.2f}\t{:.2f}\t{}\t{}\t{}\t{}\t{}\n", f.pid, f.t0, f.t1, f.ms, f.usualMs, (int)f.conclusive, (int)f.group, clean(f.key), clean(f.title), clean(f.detail));
    }
    line("end\t{}\t{}\t{}\t{}\n", (int)(s.ended > 0), s.ended, (int)s.missed, s.capturesLeftOut);
    return out;
}

Result<PlaySession> readSession(std::string_view text) { return Reader().read(text); }
}
