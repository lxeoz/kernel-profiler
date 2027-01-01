#pragma once
#include "analysis/frame_generation.h"
#include "analysis/frame_stats.h"
#include "base/error.h"
#include <filesystem>

namespace kprof::cli
{
void printFrameStats(const Trace& trace, const FrameSeries& series, const FrameGeneration& generation);
void printFrames(const Trace& trace, const FrameBlame& blame, FrameNamer& namer, size_t rows);
// The pipelines of Direct3D 12 that the game created, if they were recorded.
void printPipelineSummary(const Trace& trace, const SequenceBlame& blame);
// One row per frame, with its diagnosis if it is slow. UTF-8.
Result<void> writeFramesCsv(const std::filesystem::path& file, const Trace& trace, const FrameBlame& blame, std::span<const FrameSeries> series, FrameNamer& namer);
}
