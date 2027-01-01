#pragma once
#include "analysis/network_use.h"
#include "session/document.h"
#include "session/selection.h"

// What the Network view shows, calculated in the background.
namespace kprof::gui
{
struct NetworkKey
{
    TimeRange range;                        // the chosen one
    std::optional<uint32_t> process;
    bool local = false;
    bool operator==(const NetworkKey&) const = default;
};

struct NetworkData
{
    NetworkKey key;
    double seconds = 0;                     // recorded in the range
    std::vector<ProgramTraffic> programs;   // in the range
    TimeRange shown;                        // what the chart covers: the range, or some more if it is very short
    std::vector<TrafficPoint> points;       // equal parts of `shown`, for the chosen program or for all of them
    // The program that `pace` is about: the chosen one or else the game. kNoIndex if there is neither.
    uint32_t paced = kNoIndex;
    IncomingPace pace;
};
NetworkData networkData(const Trace& trace, const NetworkKey& key, std::stop_token stop);
}
