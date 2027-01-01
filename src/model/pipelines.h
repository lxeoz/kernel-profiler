#pragma once
#include "model/schedule.h"
#include <cstdint>
#include <vector>

// When programs created Direct3D 12 pipelines. The driver compiles the shaders inside that call, which does not return until
// they are ready. Times in QPC ticks.
namespace kprof
{
// The function called. Direct3D does not say whether a pipeline is for drawing or for compute work.
enum class PipelineCall : uint8_t { Pipeline, StateObject, AddToStateObject };

struct PipelineBuild
{
    int64_t t0 = 0, t1 = 0;         // the whole call, whether it succeeded or not
    uint32_t process = kNoIndex;    // index into Trace::processes
    uint32_t thread = kNoIndex;     // index into Trace::threads
    PipelineCall call = PipelineCall::Pipeline;
    // How many shaders the driver looked up in its cache, and how many it found and used. Both are usually 0, which means
    // unknown: only the Direct3D shipped with newer games asks, and not every driver answers.
    uint32_t lookups = 0, hits = 0;

    bool fromCache() const { return lookups > 0 && hits >= lookups; }
};

struct Pipelines
{
    bool recorded = false;          // if false, an empty list does not mean that no pipeline was created
    std::vector<PipelineBuild> builds;      // by t0
    uint32_t unpaired = 0;          // calls whose start or end is missing. They are not in builds
    uint32_t unknown = 0;           // events in an unknown format, such as that of a newer Direct3D
};
}
