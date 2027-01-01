#include "analysis/game_study.h"
#include "analysis/program_choice.h"

#include <algorithm>

namespace kprof
{
GameStudy studyGame(const Trace& trace, FrameNamer& namer, uint32_t process, std::stop_token stop, std::optional<uint64_t> swapChain, const ProgramChoice* programs)
{
    const ProgramChoice choice = programs ? *programs : choosePrograms(trace);
    GameStudy study;
    if (process == kNoIndex)
    {
        study.noGame = noGameText(trace, choice);
        if (!choice.game()) return study;
        process = choice.game()->process;
        study.notCounted = otherGamesText(trace, choice);
    }
    study.process = process;
    study.blame = blameFrames(trace, &namer, { .process = process, .programs = &choice });
    for (const SequenceBlame& blame : study.blame.sequences)
    {
        if (stop.stop_requested()) return study;
        study.series.push_back(measureFrameSeries(trace, blame.sequence, &namer, stop));
    }
    study.generation = detectFrameGeneration(trace, process);
    const auto main = std::ranges::find(study.series, swapChain ? *swapChain : mainSwapChain(trace, process), &FrameSeries::swapChain);
    studyWindow(study, trace, namer, (size_t)(main - study.series.begin()), stop);
    return study;
}

void studyWindow(GameStudy& study, const Trace& trace, FrameNamer& namer, size_t window, std::stop_token stop)
{
    study.main = window;
    study.stats = {};
    study.seen = {};
    study.motion = {};
    study.path = {};
    study.placement = {};
    if (!study.hasFrames()) return;
    const FrameSeries& series = study.series[window];
    study.stats = frameStats(trace, series);
    study.seen = checkSeen(trace, series, study.stats);
    // With generated frames in between, the times of the game's own frames do not describe the motion on the screen.
    const GenerationState generation = study.generation.state;
    if (generation != GenerationState::Yes && generation != GenerationState::Possible && !study.frames().display.rhythmDiffers)
        study.motion = checkMotion(trace, series, study.stats);
    study.path = followFrames(trace, series, &namer, stop);
    if (study.path.mainThread != kNoIndex)
        study.placement = placementOf(trace, study.path.mainThread, series.frames.front().window.t0, series.frames.back().window.t1);
}
}
