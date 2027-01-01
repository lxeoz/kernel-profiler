#pragma once
#include "model/trace.h"

namespace kprof
{
// An ISR can interrupt a DPC or another ISR. Fills Interrupt::nested so that t1 - t0 - nested is the
// time of each one alone, and no instant counts twice.
void computeNesting(std::vector<Interrupt>& interrupts);

// Flags the samples taken while their CPU was servicing a DPC or ISR.
void flagSamplesInInterrupts(std::vector<Sample>& samples, const std::vector<Interrupt>& interrupts);
}
