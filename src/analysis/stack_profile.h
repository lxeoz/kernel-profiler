#pragma once
#include "analysis/call_tree.h"
#include "analysis/frame_generation.h"
#include <algorithm>
#include <compare>
#include <stop_token>

// What the comparison of two captures needs from each one: its call tree, when each sample was taken and when each frame
// was drawn. It takes a few MB, so the capture itself can be closed.
namespace kprof
{
struct StackProfile
{
    struct Module
    {
        std::string file;               // name only
        uint32_t timeDateStamp = 0, size = 0;
        auto operator<=>(const Module&) const = default;
    };
    struct Process
    {
        std::string name;
        uint32_t pid = 0;
    };
    struct Thread
    {
        std::string name;
        uint32_t tid = 0, process = 0;
    };
    struct Sample
    {
        int64_t time = 0;
        uint32_t thread = 0;
        uint32_t node = 0;              // in tree, where its stack ends
        uint32_t cpu = 0;
        bool stack = false;             // whether it has a stack and not only the instruction
    };
    // The frames that a program rendered, without pauses and generated frames.
    struct Drawing
    {
        uint32_t process = 0, thread = 0;   // the one that presents
        bool couldBeGame = false;
        FrameGeneration generation;
        std::vector<TickRange> frames;      // by time, without overlaps

        // How many frames were presented for each rendered one. 1 if the capture tells them apart, since `frames` only
        // has the rendered ones.
        double presentedPerRendered() const { return generation.state == GenerationState::Yes && !generation.toldApart ? std::max(generation.multiplier(), 1.0) : 1; }
    };

    CallTree tree;
    std::vector<Module> modules;            // the ones in the stacks, without duplicates
    std::vector<Process> processes;         // with the same indices as in the trace
    std::vector<Thread> threads;            // likewise
    std::vector<Sample> samples;            // by time; without Idle, except the interrupts on top of it
    std::vector<Drawing> drawing;           // the likeliest game first
    std::vector<std::pair<std::string, std::string>> environment;
    int64_t frequency = 0, start = 0, end = 0;
    int64_t startedAt = 0;                  // as in the trace
    // CPU time that a sample stands for; 0 if it changed while recording. With context switches it is measured, because
    // a busy PC does not sample exactly at the requested rate.
    double msPerSample = 0;
    uint32_t eventsLost = 0, buffersLost = 0;
    FileEnd fileEnd = FileEnd::Complete;

    const Drawing* game() const;            // null if there is none
    const Drawing* drawingOf(uint32_t process) const;
    bool complete() const { return !eventsLost && !buffersLost && fileEnd == FileEnd::Complete; }
};

// If a stop is requested the result is incomplete.
StackProfile profileStacks(const Trace& trace, FrameNamer& namer, std::stop_token stop = {});
}
