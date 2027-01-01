#include "analysis/rhythm.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <vector>

namespace kprof
{
namespace
{
// Follows a period from one stutter towards both sides. Each stutter that fits becomes the new reference,
// because many periodic tasks count from when they last finished.
Periodicity followRhythm(std::span<const int64_t> times, size_t start, double period, double tolerance)
{
    struct Beat { double step; double time; };
    std::vector<Beat> beats{ { 0, 0 } };
    for (int direction : { 1, -1 })
    {
        double step = 0, last = 0;
        for (size_t i = start + direction; i < times.size(); i += direction)
        {
            double time = (double)(times[i] - times[start]);
            double steps = std::round((time - last) / period);
            if (steps * direction < 1 || std::abs(time - last - steps * period) > tolerance) continue;
            step += steps;
            last = time;
            beats.push_back({ step, time });
        }
    }
    if (beats.size() < 2) return {};

    // Least squares line: the slope is the period.
    double n = (double)beats.size(), meanStep = 0, meanTime = 0, cross = 0, square = 0, error = 0;
    for (auto& beat : beats) { meanStep += beat.step / n; meanTime += beat.time / n; }
    for (auto& beat : beats)
    {
        cross += (beat.step - meanStep) * (beat.time - meanTime);
        square += (beat.step - meanStep) * (beat.step - meanStep);
    }
    const double slope = cross / square;
    for (auto& beat : beats) error += std::pow(beat.time - meanTime - slope * (beat.step - meanStep), 2) / n;
    auto [first, last] = std::ranges::minmax(beats, {}, &Beat::step);

    Periodicity result;
    result.period = std::llround(slope);
    result.matched = (uint32_t)beats.size();
    result.regularity = n / (double)times.size() * (n / (last.step - first.step + 1));
    result.jitter = std::sqrt(error) / slope;
    return result;
}
}

Periodicity findPeriod(std::span<const int64_t> times, int64_t tolerance)
{
    constexpr size_t kMinBeats = 4, kMaxStarts = 256;
    constexpr double kMinRegularity = 0.6;

    // A stutter split between two consecutive frames counts once.
    std::vector<int64_t> hitches;
    for (int64_t time : times)
        if (hitches.empty() || time - hitches.back() > 4 * tolerance) hitches.push_back(time);
    if (hitches.size() < kMinBeats) return {};

    Periodicity best;
    const size_t stride = hitches.size() / kMaxStarts + 1;
    for (size_t i = 0; i < hitches.size(); i += stride)
    {
        // The one after the next is also tried, in case there is an unrelated stutter in between.
        for (size_t j = i + 1; j <= i + 2 && j < hitches.size(); ++j)
        {
            double period = (double)(hitches[j] - hitches[i]);
            if ((double)tolerance > period / 10) continue;      // almost any time would fit
            Periodicity found = followRhythm(hitches, i, period, std::max((double)tolerance, period / 20));
            if (std::tie(found.regularity, best.jitter) > std::tie(best.regularity, found.jitter)) best = found;
        }
    }
    // Four random stutters can easily look like a rhythm, so the minimum only counts if it is perfect.
    double required = best.matched > kMinBeats ? kMinRegularity : 1;
    return best.matched >= kMinBeats && best.regularity >= required - 1e-9 ? best : Periodicity{};
}
}
