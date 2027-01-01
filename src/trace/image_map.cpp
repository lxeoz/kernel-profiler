#include "trace/image_map.h"

#include <algorithm>

namespace kprof
{
namespace
{
constexpr uint32_t kKernelPid = 0;

uint32_t spaceOf(uint32_t pid, uint64_t address) { return isKernelAddress(address) ? kKernelPid : pid; }

// Distance from an instant to an interval; 0 if inside.
int64_t distance(int64_t time, int64_t t0, int64_t t1)
{
    return time < t0 ? t0 - time : time > t1 ? time - t1 : 0;
}
}

void ImageMap::record(const ImageEvent& image, Phase phase, int64_t time)
{
    Space& space = spaces_[spaceOf(image.pid, image.base)];
    auto it = space.latest.find(image.base);
    Range* previous = it == space.latest.end() ? nullptr : &space.ranges[it->second];
    bool loaded = previous && previous->t1 == INT64_MAX;

    if (phase == Phase::End)
    {
        // If its load was not seen, it was overwritten or lost.
        uint32_t unloaded = loaded ? previous->module : moduleIndex(image);
        if (previous && previous->module == unloaded) previous->t1 = time;
        else space.add(image, previous ? previous->t1 : 0, time, unloaded);
        return;
    }
    if (loaded)
    {
        if (phase != Phase::Start) return;      // the rundown repeats what is already known
        previous->t1 = time;                    // the previous unload was lost
    }
    uint32_t module = moduleIndex(image);
    if (previous && previous->module == module)
    {
        // Back at the same base: extend its range. Some programs load and unload the same library
        // thousands of times.
        previous->t1 = INT64_MAX;
        return;
    }
    // What only appears in a rundown was already loaded, but not before its base became free.
    int64_t t0 = phase == Phase::Start ? time : previous ? previous->t1 : 0;
    space.add(image, t0, INT64_MAX, module);
}

void ImageMap::Space::add(const ImageEvent& image, int64_t t0, int64_t t1, uint32_t module)
{
    latest[image.base] = ranges.size();
    ranges.push_back({ image.base, image.base + image.size, t0, t1, module, 0 });
}

void ImageMap::unloadAll(uint32_t pid, int64_t time)
{
    managed_.unloadAll(pid, time);
    auto it = spaces_.find(pid);
    if (pid == kKernelPid || it == spaces_.end()) return;
    Space& space = it->second;
    for (auto& [base, index] : space.latest)
        if (space.ranges[index].t1 == INT64_MAX) space.ranges[index].t1 = time;
}

void ImageMap::finish(int64_t frequency)
{
    managed_.finish(frequency);
    for (auto& [pid, space] : spaces_)
    {
        std::ranges::stable_sort(space.ranges, {}, &Range::base);
        uint64_t reach = 0;
        for (Range& range : space.ranges) range.reach = reach = std::max(reach, range.end);
        space.latest.clear();       // its indices are no longer valid
    }
}

Frame ImageMap::resolve(uint32_t pid, uint64_t address, int64_t time, bool* permanent) const
{
    const Range* best = nullptr;
    size_t candidates = 0;
    if (auto it = spaces_.find(spaceOf(pid, address)); it != spaces_.end())
    {
        const auto& ranges = it->second.ranges;
        auto pos = std::ranges::upper_bound(ranges, address, {}, &Range::base);
        // Several images may have used the same address at different times. The one loaded at that
        // moment wins or, failing that, the nearest in time, because a load is logged once the image
        // is already mapped. On a tie, the most recent, in case an unload is missing.
        while (pos != ranges.begin() && std::prev(pos)->reach > address)
        {
            --pos;
            if (address >= pos->end) continue;
            ++candidates;
            if (!best)
            {
                best = &*pos;
                continue;
            }
            int64_t candidate = distance(time, pos->t0, pos->t1), current = distance(time, best->t0, best->t1);
            if (candidate < current || (candidate == current && pos->t0 > best->t0)) best = &*pos;
        }
    }
    bool fixed = candidates <= 1;
    std::optional<uint32_t> function;
    // .NET can put its functions where a library was before, and the other way around.
    if (!isKernelAddress(address) && (!best || distance(time, best->t0, best->t1)))
    {
        bool same = false;
        function = managed_.find(pid, address, time, same);
        fixed &= same;
    }
    if (permanent) *permanent = fixed;
    if (function) return managedFrame(*function);
    if (best) return ((uint64_t)best->module << 32) | (uint32_t)(address - best->base);
    return ((uint64_t)kNoModule << 32) | (isKernelAddress(address) ? 1u : 0u);
}

uint32_t ImageMap::moduleIndex(const ImageEvent& image)
{
    auto [it, added] = moduleIds_.try_emplace({ image.path, image.timeDateStamp, image.size }, (uint32_t)modules_.size());
    if (added) modules_.push_back({ image.path, image.timeDateStamp, image.size });
    return it->second;
}
}
