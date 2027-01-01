#pragma once
#include "analysis/frame_generation.h"
#include "analysis/frame_stats.h"
#include <string>
#include <string_view>

// The wording of the frame figures, shared by the console and the window.
namespace kprof
{
std::string_view modeText(PresentMode mode);

std::string_view limitName(FrameLimit limit);           // "Graphics card"
std::string_view limitKey(FrameLimit limit);            // stable, for the CSV
// What kept the game from drawing more frames, and how that is known.
struct LimitText
{
    std::string title, detail;
};
LimitText limitText(const FrameStats& stats, const FrameSeries& series);

// "VSync requested by the game, no tearing". Empty if it was not recorded.
std::string syncText(const FrameStats& stats);

// The definitions say exactly how each figure is calculated, to compare it with other programs.
enum class Figure : uint8_t { AverageFps, Low1, Low01, Median, P95, P99, Worst, Variation, Dropped, Cpu, Gpu, Latency, Input, Motion };
std::string_view figureName(Figure figure);
// Figure::P99 for readers who do not know what a percentile is.
inline constexpr std::string_view kPlainP99 = "99% of frames within";
std::string_view figureDefinition(Figure figure);
}
