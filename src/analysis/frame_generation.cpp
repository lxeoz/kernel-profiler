#include "analysis/frame_generation.h"
#include "base/text.h"

#include <algorithm>
#include <array>
#include <format>
#include <unordered_set>

namespace kprof
{
namespace
{
constexpr uint64_t kMinMarkers = 30;
constexpr double kMinMultiplier = 1.5;      // the smallest real one is 2, but it may be turned on halfway through the capture

GenerationKind kindOf(FrameOrigin origin)
{
    switch (origin)
    {
    case FrameOrigin::GeneratedXess: return GenerationKind::Xess;
    case FrameOrigin::GeneratedFsr: return GenerationKind::Fsr;
    case FrameOrigin::GeneratedAfmf: return GenerationKind::Afmf;
    default: return GenerationKind::None;
    }
}

struct Library { std::wstring_view name; GenerationKind kind; };
constexpr Library kLibraries[] = {
    { L"nvngx_dlssg.dll", GenerationKind::Dlss }, { L"sl.dlss_g.dll", GenerationKind::Dlss }, { L"libxess_fg.dll", GenerationKind::Xess },
    { L"amd_fidelityfx_framegeneration_dx12.dll", GenerationKind::Fsr }, { L"ffx_frameinterpolation_x64.dll", GenerationKind::Fsr } };

// The trace does not keep which process loaded a library, but if it was working, some sample is inside it.
GenerationKind libraryAtWork(const Trace& trace, uint32_t process)
{
    std::vector<GenerationKind> kinds(trace.modules.size());
    for (size_t i = 0; i < kinds.size(); ++i)
        for (const Library& library : kLibraries)
            if (equalsNoCase(narrow(fileNameOf(trace.modules[i].path)), narrow(library.name))) kinds[i] = library.kind;
    if (std::ranges::all_of(kinds, [](GenerationKind k) { return k == GenerationKind::None; })) return GenerationKind::None;

    auto kindIn = [&](Frame frame) { return frameModule(frame) < kinds.size() ? kinds[frameModule(frame)] : GenerationKind::None; };
    for (const Sample& sample : trace.samples)
    {
        if (trace.processOf(sample.thread) != process) continue;
        if (GenerationKind kind = kindIn(sample.ip); kind != GenerationKind::None) return kind;
        if (sample.userStack < 0 || (size_t)sample.userStack >= trace.stacks.size()) continue;
        for (Frame frame : trace.stacks[(size_t)sample.userStack])
            if (GenerationKind kind = kindIn(frame); kind != GenerationKind::None) return kind;
    }
    return GenerationKind::None;
}

struct Counts
{
    uint64_t rendered = 0, presents = 0;
    std::array<uint64_t, 5> generated{};    // by GenerationKind
    int64_t first = 0, last = 0;
};

Counts countFrames(const Trace& trace, uint32_t process)
{
    Counts counts;
    for (const GameFrame& frame : trace.graphics.frames)
    {
        if (frame.process != process) continue;
        if (!counts.presents++) counts.first = frame.presentStart;
        counts.last = frame.presentStart;
        if (isGenerated(frame.origin)) ++counts.generated[(size_t)kindOf(frame.origin)];
        else ++counts.rendered;
    }
    for (const GeneratedDisplay& display : trace.graphics.generated)
        if (display.frame < trace.graphics.frames.size() && trace.graphics.frames[display.frame].process == process) ++counts.generated[(size_t)kindOf(display.origin)];
    return counts;
}

uint64_t framesStarted(const Trace& trace, uint32_t process, const Counts& counts)
{
    std::unordered_set<uint64_t> ids;
    for (const GameMarker& marker : trace.graphics.markers)
        if (marker.step == GameStep::SimulationStart && marker.process == process && marker.time >= counts.first && marker.time <= counts.last) ids.insert(marker.id);
    return ids.size();
}
}

FrameGeneration detectFrameGeneration(const Trace& trace, uint32_t process)
{
    const Counts counts = countFrames(trace, process);
    if (!counts.presents) return {};
    FrameGeneration result{ .rendered = counts.rendered, .presented = counts.rendered };
    const auto most = std::ranges::max_element(counts.generated.begin() + 1, counts.generated.end());
    if (*most)
    {
        result.state = GenerationState::Yes;
        result.kind = (GenerationKind)(most - counts.generated.begin());
        result.presented += std::ranges::fold_left(counts.generated.begin() + 1, counts.generated.end(), 0ull, std::plus{});
        result.toldApart = true;
        return result;
    }
    if (const uint64_t started = framesStarted(trace, process, counts); started >= kMinMarkers)
    {
        const bool more = (double)counts.presents >= kMinMultiplier * (double)started;
        result.state = more ? GenerationState::Yes : GenerationState::No;
        if (!more) return result;
        result.kind = GenerationKind::Dlss;
        result.rendered = started;
        return result;
    }
    result.kind = libraryAtWork(trace, process);
    if (result.kind != GenerationKind::None) result.state = GenerationState::Possible;
    return result;
}

std::string_view generationName(GenerationKind kind)
{
    switch (kind)
    {
    case GenerationKind::Xess: return "XeSS frame generation";
    case GenerationKind::Fsr: return "FSR frame generation";
    case GenerationKind::Afmf: return "AMD Fluid Motion Frames";
    case GenerationKind::Dlss: return "DLSS frame generation";
    case GenerationKind::None: break;
    }
    return "";
}

std::string generationText(const FrameGeneration& generation)
{
    const std::string name(generationName(generation.kind));
    if (generation.state == GenerationState::Possible)
        return name + " may be on: its library was working, but the capture does not say which frames it made. If it is on, the game renders fewer frames than the figures say.";
    if (generation.state != GenerationState::Yes) return {};
    if (generation.toldApart)
        return std::format("{} was on: {} frames were rendered and {} more generated. All the figures here are of the rendered ones.", name, generation.rendered, generation.presented - generation.rendered);
    return std::format("{} seems to be on: the game started {} frames, but {} were presented ({:.1f} times as many). Which ones were rendered is not known, so the frame times here include the generated ones.",
        name, generation.rendered, generation.presented, generation.multiplier());
}
}
