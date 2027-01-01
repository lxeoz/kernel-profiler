#pragma once
#include <cstdint>
#include <span>
#include <vector>

// A statistical test: whether something was counted more often on one side than on the other, or it is only chance.
namespace kprof
{
// Each side is cut into consecutive stretches. The exposure of a stretch is how much there was to count in it: its
// frames, for example. Random counts already vary from one stretch to another. If these vary more, because they come in
// bursts, a larger difference is needed. There are two tests, and passing either is enough: one on the counts, which
// works with few of them, and one between the stretches, for when one side has many more counts than the other.
class RateTest
{
public:
    // Fewer counts than this, adding up both sides, never prove anything.
    static constexpr uint64_t kFewest = 20;
    // Two captures of the same thing can differ by this much, however long they are, so a smaller change is never proven.
    static constexpr double kSmallestChange = 0.05;

    RateTest(std::vector<double> before, std::vector<double> now);
    // How many comparisons are made at once. They share the probability of a false alarm, so the more there are, the
    // more proof each one needs.
    void setQuestions(size_t count);

    struct Answer
    {
        double before = 0, now = 0;     // counted per unit of exposure
        double needed = 0;              // smallest difference that could be told from chance; 0 = not known
        bool proven = false;
    };
    // One count per stretch.
    Answer compare(std::span<const uint32_t> before, std::span<const uint32_t> now) const;

private:
    struct Side
    {
        std::vector<double> exposure;
        double total = 0;
        size_t freedom = 0;             // stretches with something to count, minus one
    };
    struct Limit { double deviations = 0, chance = 0; };        // the same limit, as standard deviations and as a probability
    static Side side(std::vector<double> exposure);
    static Limit limitFor(size_t freedom, size_t questions);
    double betweenStretches(std::span<const uint32_t> before, std::span<const uint32_t> now) const;     // smallest difference it can prove; 0 = none

    Side before_, now_;
    std::vector<Limit> limits_;         // by degrees of freedom
};

// Student's t distribution with df degrees of freedom: the probability of |T| <= t, and the t with that probability above it.
double centralT(double t, size_t df);
double quantileT(double upperTail, size_t df);

// Binomial distribution: the probability of k or more successes out of n with probability p. k and n can have decimals.
double chanceOfAtLeast(double k, double n, double p);
}
