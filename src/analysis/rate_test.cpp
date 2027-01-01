#include "analysis/rate_test.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace kprof
{
namespace
{
constexpr double kFalseAlarm = 0.05;            // probability, for all the questions together
constexpr double kEachTest = kFalseAlarm / 2;
constexpr size_t kFewestStretches = 10;         // for the test between stretches

// Continued fraction of the incomplete beta function, by Lentz's method.
double betaFraction(double a, double b, double x)
{
    constexpr double kTiny = 1e-300;
    auto away = [](double value) { return std::abs(value) < kTiny ? kTiny : value; };
    double c = 1, d = 1 / away(1 - (a + b) * x / (a + 1)), result = d;
    for (int m = 1; m <= 500; ++m)
    {
        const double even = m * (b - m) * x / ((a + 2 * m - 1) * (a + 2 * m));
        d = 1 / away(1 + even * d);
        c = away(1 + even / c);
        result *= c * d;
        const double odd = -(a + m) * (a + b + m) * x / ((a + 2 * m) * (a + 2 * m + 1));
        d = 1 / away(1 + odd * d);
        c = away(1 + odd / c);
        result *= c * d;
        if (std::abs(c * d - 1) < 1e-12) break;
    }
    return result;
}

double incompleteBeta(double a, double b, double x)
{
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    const double front = std::exp(std::lgamma(a + b) - std::lgamma(a) - std::lgamma(b) + a * std::log(x) + b * std::log1p(-x));
    // The fraction only converges quickly on one side of the mean.
    return x < (a + 1) / (a + b + 2) ? front * betaFraction(a, b, x) / a : 1 - front * betaFraction(b, a, 1 - x) / b;
}
}

double chanceOfAtLeast(double k, double n, double p)
{
    if (k <= 0) return 1;
    if (k > n || p <= 0) return 0;
    if (p >= 1) return 1;
    // For large counts the normal distribution is just as accurate, and its cost does not grow with them.
    if (n * p * (1 - p) > 1000) return std::erfc((k - 0.5 - n * p) / std::sqrt(2 * n * p * (1 - p))) / 2;
    return incompleteBeta(k, n - k + 1, p);
}

RateTest::Side RateTest::side(std::vector<double> exposure)
{
    Side side;
    for (double& value : exposure) value = std::isfinite(value) && value > 0 ? value : 0;
    side.total = std::accumulate(exposure.begin(), exposure.end(), 0.0);
    const auto used = (size_t)std::ranges::count_if(exposure, [](double value) { return value > 0; });
    side.freedom = used ? used - 1 : 0;
    side.exposure = std::move(exposure);
    return side;
}

double centralT(double t, size_t df)
{
    // Exact finite series for whole degrees of freedom.
    double angle = std::atan(t / std::sqrt((double)df)), cosine = std::cos(angle), sine = std::sin(angle);
    bool odd = df % 2;
    double term = odd ? cosine : 1, series = 0;
    for (size_t k = odd ? 1 : 0; k + 2 <= df; k += 2)
    {
        series += term;
        term *= cosine * cosine * (double)(k + 1) / (double)(k + 2);
    }
    return odd ? 2 / std::numbers::pi * (angle + sine * series) : sine * series;
}

double quantileT(double upperTail, size_t df)
{
    double low = 0, high = 1000;
    for (int i = 0; i < 60; ++i)
    {
        double middle = (low + high) / 2;
        ((1 - centralT(middle, df)) / 2 > upperTail ? low : high) = middle;
    }
    return low;
}

RateTest::RateTest(std::vector<double> before, std::vector<double> now) : before_(side(std::move(before))), now_(side(std::move(now)))
{
    setQuestions(1);
}

RateTest::Limit RateTest::limitFor(size_t freedom, size_t questions)
{
    if (!freedom) return {};
    const double deviations = quantileT(kEachTest / 2 / (double)std::max<size_t>(questions, 1), freedom);
    return { deviations, std::erfc(deviations / std::numbers::sqrt2) / 2 };
}

void RateTest::setQuestions(size_t count)
{
    limits_.clear();
    for (size_t freedom = 0; freedom <= before_.freedom + now_.freedom; ++freedom) limits_.push_back(limitFor(freedom, count));
}

// Welch's t-test: how well the stretches of each side determine their own mean, whatever makes them vary. A side
// without counts has no variation, so the result depends only on how steady the other one is.
double RateTest::betweenStretches(std::span<const uint32_t> before, std::span<const uint32_t> now) const
{
    if (std::min(before_.freedom, now_.freedom) + 1 < kFewestStretches) return 0;
    double sum = 0, squares = 0;
    for (const auto& [side, counts] : { std::pair{ &before_, before }, std::pair{ &now_, now } })
    {
        const double rate = (double)std::accumulate(counts.begin(), counts.end(), uint64_t{ 0 }) / side->total;
        double spread = 0;
        for (size_t i = 0; i < std::min(counts.size(), side->exposure.size()); ++i) spread += std::pow(counts[i] - rate * side->exposure[i], 2);
        const double freedom = (double)side->freedom, variance = spread * (freedom + 1) / freedom / (side->total * side->total);
        sum += variance;
        squares += variance * variance / freedom;
    }
    if (sum <= 0 || squares <= 0) return 0;
    const auto freedom = std::clamp<size_t>((size_t)(sum * sum / squares), 1, limits_.size() - 1);
    return limits_[freedom].deviations * std::sqrt(sum);
}

RateTest::Answer RateTest::compare(std::span<const uint32_t> before, std::span<const uint32_t> now) const
{
    auto sum = [](std::span<const uint32_t> counts) { return std::accumulate(counts.begin(), counts.end(), uint64_t{ 0 }); };
    const uint64_t counted[] = { sum(before), sum(now) };
    Answer answer;
    if (before_.total <= 0 || now_.total <= 0) return answer;
    answer.before = (double)counted[0] / before_.total;
    answer.now = (double)counted[1] / now_.total;
    const uint64_t all = counted[0] + counted[1];
    if (!all) return answer;

    // How many times more the counts vary between stretches than random ones would. The side that varies most is used,
    // because bursts can be missing from the other one by chance. A side without counts says nothing about it.
    double times = 1;
    size_t freedom = 0;
    auto measure = [&](const Side& side, std::span<const uint32_t> counts, uint64_t total) {
        if (!total || !side.freedom) return;
        const double rate = (double)total / side.total;
        double variation = 0;
        for (size_t i = 0; i < std::min(counts.size(), side.exposure.size()); ++i)
            if (const double expected = rate * side.exposure[i]; expected > 0) variation += (counts[i] - expected) * (counts[i] - expected) / expected;
        times = std::max(times, variation / (double)side.freedom);
        freedom += side.freedom;
    };
    measure(before_, before, counted[0]);
    measure(now_, now, counted[1]);
    if (!freedom) return answer;
    const Limit& limit = limits_[freedom];

    const double least = kSmallestChange * std::max(answer.before, answer.now), difference = answer.now - answer.before;
    const double usual = (double)all / (before_.total + now_.total);
    answer.needed = limit.deviations * std::sqrt(usual * times * (1 / before_.total + 1 / now_.total));
    const double apart = betweenStretches(before, now);
    if (apart > 0) answer.needed = std::min(answer.needed, apart);
    answer.needed = std::max(answer.needed, least);
    if (all < kFewest || std::abs(difference) < least)
    {
        answer.needed = std::max(answer.needed, std::abs(difference));
        return answer;
    }

    // If nothing changed, the probability of a count being on one side depends only on the exposure of that side.
    // Counts that come in bursts are not independent, so they are worth fewer.
    const double effective = (double)all / times, share = now_.total / (before_.total + now_.total);
    const double chance = difference > 0 ? chanceOfAtLeast((double)counted[1] / times, effective, share) : chanceOfAtLeast((double)counted[0] / times, effective, 1 - share);
    answer.proven = chance < limit.chance || (apart > 0 && std::abs(difference) > apart);
    if (!answer.proven) answer.needed = std::max(answer.needed, std::abs(difference));
    return answer;
}
}
