#include "analysis/frame_text.h"

#include <format>

namespace kprof
{
namespace
{
std::string percentText(double share) { return share > 0 && share < 0.005 ? "less than 1%" : std::format("{:.0f}%", 100 * share); }
}

std::string_view modeText(PresentMode mode)
{
    switch (mode)
    {
    case PresentMode::LegacyFlip:       return "Exclusive fullscreen (legacy flip)";
    case PresentMode::LegacyCopy:       return "Exclusive fullscreen (legacy copy)";
    case PresentMode::IndependentFlip:  return "Independent flip";
    case PresentMode::ComposedFlip:     return "Composed flip (through DWM)";
    case PresentMode::ComposedCopyGpu:  return "Composed copy on the GPU (through DWM)";
    case PresentMode::ComposedCopyCpu:  return "Composed copy on the CPU (through DWM)";
    case PresentMode::HardwareComposed: return "Hardware composed: independent flip";
    case PresentMode::Unknown:          break;
    }
    return "Unknown";
}

std::string_view limitName(FrameLimit limit)
{
    switch (limit)
    {
    case FrameLimit::Cpu:     return "CPU";
    case FrameLimit::Gpu:     return "Graphics card";
    case FrameLimit::Limiter: return "FPS limiter";
    case FrameLimit::Vsync:   return "VSync";
    default:                  return "Unclear";
    }
}

std::string_view limitKey(FrameLimit limit)
{
    switch (limit)
    {
    case FrameLimit::Cpu:     return "cpu";
    case FrameLimit::Gpu:     return "gpu";
    case FrameLimit::Limiter: return "limiter";
    case FrameLimit::Vsync:   return "vsync";
    default:                  return "unclear";
    }
}

LimitText limitText(const FrameStats& stats, const FrameSeries& series)
{
    if (series.onDemand) return { "Nothing, it draws on demand", "This program only draws when something changes, so its frames per second say nothing about its speed." };
    if (!series.limitsKnown) return { "Not recorded", "What the threads were doing was not recorded, and without it there is no telling." };
    if (!stats.frames) return { "Unclear", "There are no frames to judge." };
    const LimitVerdict& verdict = stats.limit;
    const std::string share = percentText(verdict.shares[(size_t)verdict.limit]);
    switch (verdict.limit)
    {
    case FrameLimit::Cpu:
        // Without graphics card data, only the work of the threads is known.
        return { "The CPU", stats.gpu.count ? std::format("During {} of the time, the graphics card had time to spare and each frame was waiting for the game's threads to finish. "
            "A faster graphics card or a lower resolution would hardly give more frames.", share)
            : std::format("During {} of the time, each frame was waiting for the game's threads to finish. What the graphics card was doing was not recorded.", share) };
    case FrameLimit::Gpu:
        return { "The graphics card", std::format("During {} of the time, the graphics card was busy for the whole frame or the game was waiting for it. Lower resolution or graphics settings would give more frames.", share) };
    case FrameLimit::Limiter:
        return { "An FPS limiter", std::format("During {} of the time, the work was done and the game slept on purpose until the next frame. Without that limit it would draw more.", share) };
    case FrameLimit::Vsync:
        return { "The screen (VSync)", std::format("During {} of the time, the frame was finished and was only waiting for the screen to refresh.", share) };
    default: break;
    }
    if (verdict.steadyCpu)
        return { "Unclear, the CPU or a limiter", "The game's threads were always busy, but almost every frame takes the same. Real work is rarely that even: it may be an FPS limiter that keeps the CPU busy while it waits." };
    std::string parts;
    for (size_t i = 1; i < verdict.shares.size(); ++i)
        if (verdict.shares[i] >= 0.1) parts += std::format("{}{} {}", parts.empty() ? "" : ", ", limitName((FrameLimit)i), percentText(verdict.shares[i]));
    if (parts.empty()) return { "Unclear", "It could not be told what most of the frames were waiting for. The names of the Windows functions help to know: if they are missing, download them (Symbols menu, or leave out --offline)." };
    return { "No single thing", "It changes from frame to frame. Of the time: " + parts + "." };
}

std::string syncText(const FrameStats& stats)
{
    if (!stats.syncKnown) return {};
    const double synced = (double)stats.synced / (double)stats.syncKnown, tearing = (double)stats.tearing / (double)stats.frames;
    std::string text = synced >= 0.995 ? "VSync requested by the game"
        : synced <= 0.005 ? "VSync not requested by the game" : std::format("VSync requested by the game in {} of the frames", percentText(synced));
    constexpr double kIgnored = 0.1;
    if ((double)stats.ignored > kIgnored * (double)stats.synced)
        text += ", but the frames did not wait for the screen: the graphics driver is probably set to ignore it, or the window was covered";
    else if (synced < 0.995) text += tearing >= 0.995 ? ", the picture can tear" : tearing <= 0.005 ? ", no tearing" : std::format(", the picture can tear in {} of them", percentText(tearing));
    return text;
}

std::string_view figureName(Figure figure)
{
    switch (figure)
    {
    case Figure::AverageFps:   return "Average FPS";
    case Figure::Low1:         return "1% low";
    case Figure::Low01:        return "0.1% low";
    case Figure::Median:       return "Median";
    case Figure::P95:          return "95th percentile";
    case Figure::P99:          return "99th percentile";
    case Figure::Worst:        return "Worst";
    case Figure::Variation:    return "Variation";
    case Figure::Dropped:      return "Never shown";
    case Figure::Cpu:          return "CPU busy";
    case Figure::Gpu:          return "GPU busy";
    case Figure::Latency:      return "Latency";
    case Figure::Input:        return "Input latency";
    case Figure::Motion:       return "Motion error";
    }
    return "";
}

std::string_view figureDefinition(Figure figure)
{
    switch (figure)
    {
    case Figure::AverageFps:   return "Frames divided by the time they took. Pauses of over 2 s are left out.";
    case Figure::Low1:         return "Average FPS of the slowest 1% of the frames. Other programs give the 99th percentile instead, which is a higher figure.";
    case Figure::Low01:        return "Average FPS of the slowest 0.1% of the frames. It takes 1,000 frames to have one, and many more to trust it.";
    case Figure::Median:       return "Half of the frames took less than this and half took more.";
    case Figure::P95:          return "95 of every 100 frames took this long or less.";
    case Figure::P99:          return "99 of every 100 frames took this long or less. It is also called the 99th percentile.";
    case Figure::Worst:        return "The longest frame.";
    case Figure::Variation:    return "How much each frame differs from the one before, on average. The lower, the more even the motion.";
    case Figure::Dropped:      return "Frames that were drawn but replaced by a newer one before the screen showed them. Normal when the game draws more frames than the screen can show.";
    case Figure::Cpu:          return "How long the thread that presents the frames was on a CPU. Other threads of the game may work more.";
    case Figure::Gpu:          return "How long the graphics card was working for the game during the frame.";
    case Figure::Latency:      return "From the start of the frame until it is seen on the screen. It does not count the time the screen itself takes.";
    case Figure::Input:        return "From when Windows reads a movement of the mouse until the first frame that the game made knowing it is seen. It does not count what the mouse and the screen themselves take.";
    case Figure::Motion:       return "How far the time between two frames on the screen was from the time between the moments when the game made them. What moves looks jerky when it is high. Up to one refresh of the screen is normal when the rate of the game does not fit in that of the screen.";
    }
    return "";
}
}
