#include "capture/live_frames.h"

#include <algorithm>
#include <array>
#include <tuple>

namespace kprof
{
namespace
{
constexpr int64_t kRecentSeconds = 3, kForgetSeconds = 30;
// A program with fewer updates its window now and then, it does not animate.
constexpr uint32_t kMinFrames = 10 * kRecentSeconds;
// A program is steady if in most tenths of a second it shows about as many frames as usual. The rest
// leaves room for stutters and changes of pace.
constexpr size_t kTenths = 10 * kRecentSeconds, kNeededTenths = 20;
constexpr double kSteadyShare = 0.8;
// A game that creates its surface again, for example to change the resolution, stops using the old one.
constexpr double kReplacedSeconds = 0.5;

int64_t framesSince(const auto& frames, int64_t since)
{
    return std::ranges::count_if(frames, [&](const auto& f) { return f.end >= since; });
}
}

std::optional<uint32_t> chooseGame(std::span<const ProgramPace> programs, uint32_t current)
{
    auto fits = [](const ProgramPace& p) { return p.frames >= kMinFrames && (p.steady || p.fillsScreen); };
    auto rank = [&](const ProgramPace& p) { return std::tuple(fits(p), p.fillsScreen, (uint64_t)p.frames * (p.process == current ? 2 : 1)); };
    const auto best = std::ranges::max_element(programs, {}, rank);
    if (best == programs.end() || !fits(*best)) return std::nullopt;
    return best->process;
}

void LiveFrames::ignore(uint32_t process)
{
    int64_t& last = ignored_[process];
    if (const auto program = programs_.find(process); program != programs_.end())
    {
        for (const auto& [id, surface] : program->second.surfaces) last = std::max(last, surface.last);
        programs_.erase(program);
    }
    if (game_ == process) game_ = 0;
}

double LiveFrames::typical(const std::deque<Frame>& frames)
{
    std::vector<double> recent;
    for (size_t i = frames.size() > kForPace ? frames.size() - kForPace : 0; i < frames.size(); ++i) recent.push_back(frames[i].ms);
    if (recent.empty()) return 0;
    const auto middle = recent.begin() + (ptrdiff_t)recent.size() / 2;
    std::ranges::nth_element(recent, middle);
    return *middle;
}

// Whether `surface`, of the game, takes over from the one being followed. It is checked on each frame because
// updateGame needs seconds to see it busier. One that was already there while the other was in use does not count.
bool LiveFrames::replacesFollowed(const Program& program, const Surface& surface, int64_t now) const
{
    const auto followed = program.surfaces.find(gameSurface_);
    if (followed == program.surfaces.end()) return surface.frames.size() >= kNeeded;
    const int64_t ended = followed->second.last;
    return surface.first > ended && surface.frames.size() >= kNeeded && (double)(now - ended) >= kReplacedSeconds * (double)frequency_;
}

std::optional<LiveSlowFrame> LiveFrames::add(const LivePresent& present)
{
    if (const auto ignored = ignored_.find(present.process); ignored != ignored_.end())
    {
        ignored->second = std::max(ignored->second, present.time);
        return std::nullopt;
    }
    if (!programs_.contains(present.process) && programs_.size() == kMaxPrograms) return std::nullopt;
    Program& program = programs_[present.process];
    // The kernel reports the same frames again: if the runtime reports them, those of the kernel are ignored.
    if (present.runtime && !program.runtime)
    {
        program.runtime = true;
        program.surfaces.clear();
    }
    if (present.runtime != program.runtime) return std::nullopt;
    if (!program.surfaces.contains(present.surface) && program.surfaces.size() == kMaxSurfaces) return std::nullopt;

    Surface& surface = program.surfaces[present.surface];
    const int64_t before = std::exchange(surface.last, std::max(surface.last, present.time));
    if (!before) surface.first = present.time;
    if (!before || present.time <= before) return std::nullopt;
    const double ms = (double)(present.time - before) * 1000 / (double)frequency_;

    const bool ofGame = present.process == game_;
    if (ofGame && present.surface != gameSurface_ && replacesFollowed(program, surface, present.time)) gameSurface_ = present.surface;
    const bool followed = ofGame && present.surface == gameSurface_;
    if (followed) ++gameFrames_;
    std::optional<LiveSlowFrame> slow;
    if (followed && surface.frames.size() >= kNeeded && ms > rule_.minMs && ms < rule_.pauseMs)
        if (const double usual = typical(surface.frames); ms > rule_.ratio * usual) slow = { present.process, present.time, ms, usual };
    // A pause is not part of the rhythm, and what comes after it starts from scratch.
    if (ms >= rule_.pauseMs) surface.frames.clear();
    else surface.frames.push_back({ present.time, ms });
    if (surface.frames.size() > kKept) surface.frames.pop_front();
    return slow;
}

const std::pair<const uint64_t, LiveFrames::Surface>* LiveFrames::busiest(const Program& program, int64_t since) const
{
    const std::pair<const uint64_t, Surface>* best = nullptr;
    int64_t most = 0;
    for (const auto& entry : program.surfaces)
        if (const int64_t frames = framesSince(entry.second.frames, since); frames > most) best = &entry, most = frames;
    return best;
}

bool LiveFrames::steady(const std::deque<Frame>& frames, int64_t since, int64_t now) const
{
    const auto first = std::ranges::lower_bound(frames, since, {}, &Frame::end);
    std::array<uint32_t, kTenths> counts{};
    if (first == frames.end() || first->end >= now) return false;
    const auto tenth = [&](int64_t time) { return (size_t)std::min<int64_t>((now - time) * 10 / frequency_, kTenths - 1); };
    const std::span lived(counts.data(), tenth(first->end));        // without the tenth in which it began
    if (lived.size() < kNeededTenths) return false;
    for (auto frame = first; frame != frames.end() && frame->end < now; ++frame) ++counts[tenth(frame->end)];
    std::array<uint32_t, kTenths> sorted = counts;
    const auto middle = sorted.begin() + (ptrdiff_t)lived.size() / 2;
    std::nth_element(sorted.begin(), middle, sorted.begin() + (ptrdiff_t)lived.size());
    // A difference of one frame can just depend on where the tenth begins.
    const uint32_t usual = *middle, few = usual / 2, many = 2 * usual + 1;
    const auto even = std::ranges::count_if(lived, [&](uint32_t n) { return n && n >= few && n <= many; });
    return (double)even >= kSteadyShare * (double)lived.size();
}

uint32_t LiveFrames::updateGame(int64_t now, const std::unordered_set<uint32_t>& fillScreen)
{
    const int64_t since = now - kRecentSeconds * frequency_;
    std::vector<ProgramPace> paces;
    for (auto& [process, program] : programs_)
    {
        std::erase_if(program.surfaces, [&](const auto& entry) { return entry.second.last < now - kForgetSeconds * frequency_; });
        const auto* busy = busiest(program, since);
        const Surface* surface = busy ? &busy->second : nullptr;
        if (surface) paces.push_back({ process, (uint32_t)framesSince(surface->frames, since), steady(surface->frames, since, now), fillScreen.contains(process) });
    }
    std::erase_if(programs_, [](const auto& entry) { return entry.second.surfaces.empty(); });
    // Ignored programs are forgotten sooner than the others: nothing is lost, and the next one with the PID may be a game.
    std::erase_if(ignored_, [&](const auto& entry) { return entry.second < since; });
    const std::optional<uint32_t> chosen = chooseGame(paces, game_);
    // While a game loads or shows a menu it may draw nothing, and it is still the game.
    const uint32_t before = game_;
    if (chosen) game_ = *chosen;
    else if (!programs_.contains(game_)) game_ = 0;
    if (game_ != before) gameFrames_ = 0;
    if (const auto program = programs_.find(game_); program != programs_.end())
        if (const auto* busy = busiest(program->second, since))
            // A surface that draws in bursts does not replace the one being followed, not even while that one is loading.
            if (game_ != before || !program->second.surfaces.contains(gameSurface_) || steady(busy->second.frames, since, now)) gameSurface_ = busy->first;
    return game_;
}

std::vector<uint32_t> LiveFrames::programs() const
{
    std::vector<uint32_t> all;
    for (const auto& [process, program] : programs_) all.push_back(process);
    return all;
}

LiveSecond LiveFrames::lastSecond(int64_t now, size_t slices) const
{
    LiveSecond out;
    out.slicesMs.assign(slices, 0);
    const auto program = programs_.find(game_);
    if (program == programs_.end()) return out;
    out.process = game_;
    const auto* busy = busiest(program->second, now - kRecentSeconds * frequency_);
    if (!busy) return out;
    const Surface* surface = &busy->second;
    out.typicalMs = typical(surface->frames);
    const int64_t start = now - frequency_;
    for (const Frame& frame : surface->frames)
    {
        if (frame.end < start || frame.end >= now) continue;
        ++out.fps;
        out.worstMs = std::max(out.worstMs, frame.ms);
        float& slice = out.slicesMs[(size_t)((frame.end - start) * (int64_t)slices / frequency_)];
        slice = std::max(slice, (float)frame.ms);
    }
    return out;
}
}
