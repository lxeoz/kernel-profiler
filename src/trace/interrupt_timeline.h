#pragma once
#include "model/trace.h"
#include <unordered_map>

namespace kprof
{
// An ISR can interrupt a DPC or another ISR. Fills Interrupt::nested so that t1 - t0 - nested is the
// time of each one alone, and no instant counts twice.
void computeNesting(std::vector<Interrupt>& interrupts);

// When each CPU was servicing a DPC or ISR.
class InterruptTimes
{
public:
    explicit InterruptTimes(const std::vector<Interrupt>& interrupts);
    bool inside(uint32_t cpu, int64_t time) const;

private:
    struct Busy { int64_t t0, t1; };
    std::unordered_map<uint32_t, std::vector<Busy>> byCpu_;     // by t0, without overlaps
};

// Flags the samples taken while their CPU was servicing a DPC or ISR.
void flagSamplesInInterrupts(std::vector<Sample>& samples, const std::vector<Interrupt>& interrupts);
}
