#include "remote/recording_messages.h"
#include "base/version.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <ranges>

namespace kprof::remote
{
namespace
{
constexpr std::string_view kProfiles[] = { "diagnose", "light", "cpu" };
constexpr double kMaxNumber = 1e15;
constexpr size_t kMaxText = 2000;
constexpr uint64_t kMaxFrames = 1ull << 40;
constexpr double kLongestMs = 1e7;

bool readHotkey(const Message& message, std::string_view key, Hotkey& hotkey)
{
    const std::string* text = message.find(key);
    if (!text) return true;
    auto parsed = parseHotkey(*text);
    if (parsed) hotkey = std::move(*parsed);
    return parsed.has_value();
}

// Whether it is only a name, which cannot lead out of its folder.
bool plainFileName(std::string_view name)
{
    return !name.empty() && name.size() <= 255 && name != "." && name != ".."
        && std::ranges::none_of(name, [](char c) { return (unsigned char)c < 0x20 || std::string_view("\\/:*?\"<>|").contains(c); });
}
}

const char* nameOf(Stage value)
{
    constexpr const char* names[] = { "idle", "countdown", "recording", "saving" };
    return names[(size_t)value];
}
const char* nameOf(SavedBecause value)
{
    constexpr const char* names[] = { "stopped", "hotkey", "stutter", "time", "game", "size" };
    return names[(size_t)value];
}
const char* nameOf(HotkeyState value)
{
    constexpr const char* names[] = { "off", "working", "taken" };
    return names[(size_t)value];
}
const char* nameOf(Following value)
{
    constexpr const char* names[] = { "starting", "working", "off", "failed" };
    return names[(size_t)value];
}
const char* nameOf(Recovered::State value)
{
    constexpr const char* names[] = { "nothing", "undone", "live", "failed" };
    return names[(size_t)value];
}

Message toMessage(std::string verb, const RecordingSettings& s)
{
    Message m(std::move(verb));
    m.set("memory", s.memory).set("profile", s.profile).set("hertz", s.hertz).set("counters", s.counters).set("delay", s.delay)
        .set("seconds", s.seconds).set("stopwithgame", s.stopWithGame).set("megabytes", s.megabytes).set("automatic", s.automatic)
        .set("slowms", s.slowMs).set("slowratio", s.slowRatio).set("snapshots", s.snapshots).set("foldergb", s.folderGb)
        .set("record", describe(s.record)).set("save", describe(s.save)).set("mark", describe(s.mark));
    for (const CaptureExtra& extra : kCaptureExtras) m.set(std::string(extra.key), s.extras.*extra.on);
    return m;
}

bool apply(const Message& m, RecordingSettings& settings)
{
    RecordingSettings s = settings;
    if (const std::string* profile = m.find("profile"))
    {
        // A settings file may call the light profile "compare".
        s.profile = *profile == "compare" ? "light" : *profile;
        if (!std::ranges::contains(kProfiles, s.profile)) return false;
    }
    const bool valid = m.read("memory", s.memory) && m.read("hertz", s.hertz, kMinHertz, kMaxHertz) && m.read("counters", s.counters)
        && std::ranges::all_of(kCaptureExtras, [&](const CaptureExtra& extra) { return m.read(extra.key, s.extras.*extra.on); })
        && m.read("delay", s.delay, 0u, 600u) && m.read("seconds", s.seconds, 0u, 86'400u) && m.read("stopwithgame", s.stopWithGame)
        && m.read("megabytes", s.megabytes, kMinMegabytes, kMaxMegabytes) && m.read("automatic", s.automatic)
        && m.read("slowms", s.slowMs, 5.0, 2000.0) && m.read("slowratio", s.slowRatio, 1.2, 100.0) && m.read("snapshots", s.snapshots, 1u, 1000u)
        && m.read("foldergb", s.folderGb, 0u, 1'000'000u) && readHotkey(m, "record", s.record) && readHotkey(m, "save", s.save) && readHotkey(m, "mark", s.mark);
    if (valid) settings = std::move(s);
    return valid;
}

Message toMessage(const LiveStatus& s)
{
    Message m("live");
    m.set("following", nameOf(s.following)).set("game", s.game).set("fps", s.fps).set("typical", s.typicalMs).set("worst", s.worstMs).set("bytes", s.bytes).set("lost", s.lost).set("saved", s.saved).set("spent", s.spent).set("marks", s.marks)
        .set("process", s.played.process).set("played", s.played.seconds).set("frames", s.played.frames);
    if (s.left) m.set("left", *s.left);
    std::string recent;
    for (float ms : s.recentMs) (recent += recent.empty() ? "" : " ") += std::to_string((int)std::lround(ms * 100));
    return m.set("recent", std::move(recent));
}

std::optional<LiveStatus> liveStatus(const Message& m)
{
    LiveStatus s;
    s.game = m.text("game");
    double left = 0;
    if (m.verb() != "live" || !m.read("fps", s.fps, 0.0, kMaxNumber) || !m.read("typical", s.typicalMs, 0.0, kMaxNumber) || !m.read("worst", s.worstMs, 0.0, kMaxNumber)
        || !m.read("bytes", s.bytes, uint64_t(0), UINT64_MAX) || !m.read("lost", s.lost, 0u, UINT32_MAX) || !m.read("saved", s.saved, 0u, UINT32_MAX) || !m.read("marks", s.marks, 0u, UINT32_MAX)
        || !m.read("spent", s.spent) || !m.read("left", left, 0.0, kMaxNumber) || !m.read("process", s.played.process, 0u, UINT32_MAX)
        || !m.read("played", s.played.seconds, 0.0, kMaxNumber) || !m.read("frames", s.played.frames, uint64_t(0), kMaxFrames)) return std::nullopt;
    if (m.find("left")) s.left = left;
    if (m.find("following"))
    {
        const auto following = valueOf(m, "following", Following::Failed);
        if (!following) return std::nullopt;
        s.following = *following;
    }
    const std::string recent = m.text("recent");
    for (const char *at = recent.data(), *end = at + recent.size(); at < end && s.recentMs.size() < kSlicesPerSecond; ++at)
    {
        int hundredths = 0;
        const auto [next, error] = std::from_chars(at, end, hundredths);
        if (error != std::errc() || hundredths < 0) return std::nullopt;
        s.recentMs.push_back((float)hundredths / 100);
        at = next;
    }
    return s;
}

// Three integers for each frame: when it ended, how long it took and how long was usual, both in hundredths of a millisecond.
Message toMessage(const SlowFrames& s)
{
    std::string frames;
    for (const SlowFrames::Frame& f : s.frames | std::views::take(SlowFrames::kMost))
        frames += std::format("{}{}:{}:{}", frames.empty() ? "" : " ", f.end, std::llround(f.ms * 100), std::llround(f.usualMs * 100));
    return Message("slow").set("process", s.process).set("game", s.game).set("frames", std::move(frames));
}

std::optional<SlowFrames> slowFrames(const Message& m)
{
    SlowFrames s;
    s.game = m.text("game");
    if (m.verb() != "slow" || !m.read("process", s.process, 1u, UINT32_MAX) || !s.process) return std::nullopt;
    const std::string text = m.text("frames");
    const char *at = text.data(), *const end = at + text.size();
    while (at < end)
    {
        int64_t values[3]{};
        for (int i = 0; i < 3; ++i)
        {
            const auto [next, error] = std::from_chars(at, end, values[i]);
            const bool ended = i == 2 ? next == end || *next == ' ' : next < end && *next == ':';
            if (error != std::errc() || !ended || values[i] < 0) return std::nullopt;
            at = next == end ? end : next + 1;
        }
        const SlowFrames::Frame frame{ values[0], (double)values[1] / 100, (double)values[2] / 100 };
        if (!frame.end || frame.ms > kLongestMs || frame.usualMs > frame.ms || s.frames.size() == SlowFrames::kMost) return std::nullopt;
        s.frames.push_back(frame);
    }
    if (s.frames.empty()) return std::nullopt;
    return s;
}

Message toMessage(const SavedCapture& s)
{
    Message m("saved");
    return m.set("file", s.file).set("because", nameOf(s.because)).set("game", s.game).set("seconds", s.seconds).set("slowms", s.slowMs).set("process", s.process).set("until", s.until).set("warning", s.warning);
}

std::optional<SavedCapture> savedCapture(const Message& m)
{
    SavedCapture s;
    s.file = m.text("file");
    s.game = m.text("game");
    s.warning = m.text("warning");
    const auto because = valueOf(m, "because", SavedBecause::SizeLimit);
    if (m.verb() != "saved" || !because || !plainFileName(s.file) || !m.read("seconds", s.seconds, 0.0, kMaxNumber) || !m.read("slowms", s.slowMs, 0.0, kMaxNumber)
        || !m.read("process", s.process, 0u, UINT32_MAX) || !m.read("until", s.until, int64_t(0), INT64_MAX)) return std::nullopt;
    s.because = *because;
    return s;
}

Message toMessage(const WatchSummary& s)
{
    Message m("watched");
    return m.set("followed", s.followed).set("game", s.game).set("following", nameOf(s.following)).set("automatic", s.automatic).set("slowms", s.slowMs).set("slowratio", s.slowRatio)
        .set("slow", s.slow).set("saved", s.saved).set("failed", s.failed).set("missed", s.missed);
}

std::optional<WatchSummary> watchSummary(const Message& m)
{
    WatchSummary s;
    s.game = m.text("game");
    const auto following = valueOf(m, "following", Following::Failed);
    if (m.verb() != "watched" || !following || !m.read("followed", s.followed, 0.0, kMaxNumber) || !m.read("automatic", s.automatic) || !m.read("slowms", s.slowMs, 0.0, kMaxNumber)
        || !m.read("slowratio", s.slowRatio, 0.0, kMaxNumber) || !m.read("slow", s.slow, 0u, UINT32_MAX) || !m.read("saved", s.saved, 0u, UINT32_MAX)
        || !m.read("failed", s.failed, 0u, UINT32_MAX) || !m.read("missed", s.missed)) return std::nullopt;
    s.following = *following;
    return s;
}

Message toMessage(const Recovered& r)
{
    Message m("recovered");
    return m.set("state", nameOf(r.state)).set("recording", r.recording).set("file", r.file).set("rate", r.rate).set("captures", r.captures);
}

std::optional<Recovered> recovered(const Message& m)
{
    Recovered r;
    r.file = m.text("file");
    const auto state = valueOf(m, "state", Recovered::State::Failed);
    if (m.verb() != "recovered" || !state || !m.read("recording", r.recording) || !m.read("rate", r.rate) || !m.read("captures", r.captures, 0u, UINT32_MAX)
        || (!r.file.empty() && !plainFileName(r.file))) return std::nullopt;
    r.state = *state;
    return r;
}

Message readyMessage() { return Message("ready").set("version", kProgramVersion); }
bool sameVersion(const Message& ready) { return ready.text("version") == kProgramVersion; }

Message toMessage(const Problem& p) { return Message("problem").set("text", p.text).set("goeson", p.goesOn); }

std::optional<Problem> problem(const Message& m)
{
    Problem p{ .text = m.text("text") };
    if (m.verb() != "problem" || p.text.empty() || !m.read("goeson", p.goesOn)) return std::nullopt;
    size_t length = std::min(p.text.size(), kMaxText);
    while (length < p.text.size() && length && ((unsigned char)p.text[length] & 0xC0) == 0x80) --length;      // never half a UTF-8 character
    p.text.resize(length);
    return p;
}
}
