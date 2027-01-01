#include "analysis/frames_csv.h"
#include "analysis/program_choice.h"
#include "analysis/report_names.h"

#include <algorithm>
#include <format>
#include <optional>

namespace kprof
{
namespace
{
constexpr std::string_view kUnknown = "NA";     // what PresentMon writes
constexpr std::string_view kColumns = "Application,ProcessID,SwapChainAddress,Runtime,SyncInterval,PresentFlags,Dropped,TimeInSeconds,msInPresentAPI,msBetweenPresents,"
    "AllowsTearing,PresentMode,msUntilRenderComplete,msUntilDisplayed,msBetweenDisplayChange,msUntilRenderStart,msGPUActive,FrameType\r\n";

std::string_view runtimeName(PresentApi api)
{
    switch (api)
    {
    case PresentApi::Dxgi: return "DXGI";
    case PresentApi::D3D9: return "D3D9";
    default:               return "Other";
    }
}

std::string_view modeName(PresentMode mode)
{
    switch (mode)
    {
    case PresentMode::LegacyFlip:       return "Hardware: Legacy Flip";
    case PresentMode::LegacyCopy:       return "Hardware: Legacy Copy to front buffer";
    case PresentMode::IndependentFlip:  return "Hardware: Independent Flip";
    case PresentMode::ComposedFlip:     return "Composed: Flip";
    case PresentMode::ComposedCopyGpu:  return "Composed: Copy with GPU GDI";
    case PresentMode::ComposedCopyCpu:  return "Composed: Copy with CPU GDI";
    case PresentMode::HardwareComposed: return "Hardware Composed: Independent Flip";
    default:                            return "Other";
    }
}

std::string_view originName(FrameOrigin origin)
{
    switch (origin)
    {
    case FrameOrigin::Rendered:
    case FrameOrigin::Repeated:      return "Application";      // for PresentMon, whose frame it was
    case FrameOrigin::GeneratedXess: return "Intel XeSS-FG";
    case FrameOrigin::GeneratedAfmf: return "AMD AFMF";
    case FrameOrigin::GeneratedFsr:  return "AMD FSR-FG";
    default:                         return kUnknown;
    }
}

// Quoted only when necessary, because not every program that reads these files supports quotes. A spreadsheet runs
// text that starts with = + - @ as a formula.
std::string textField(std::string text)
{
    std::ranges::replace_if(text, [](unsigned char c) { return c < 0x20 || c == 0x7F; }, '?');
    if (!text.empty() && std::string_view("=+-@").contains(text[0])) text.insert(0, "'");
    if (text.find_first_of(",\"") == std::string::npos) return text;
    for (size_t at = 0; (at = text.find('"', at)) != std::string::npos; at += 2) text.insert(at, "\"");
    return '"' + text + '"';
}
}

FramesCsv presentMonCsv(const Trace& trace, uint32_t process, const std::vector<std::string>& privateWords, uint64_t swapChain)
{
    FramesCsv csv{ .text = std::string(kColumns) };
    if (process >= trace.processes.size()) return csv;
    const std::string program = textField(ReportNames(trace, { .privateWords = privateWords, .programs = { process } }).program(process));
    if (!swapChain) swapChain = mainSwapChain(trace, process);
    const auto ms = [&](std::optional<int64_t> ticks) { return ticks ? std::format("{:.4f}", trace.ms(*ticks)) : std::string(kUnknown); };

    const GameFrame* previous = nullptr;
    int64_t lastShown = 0;
    for (const GameFrame& frame : trace.graphics.frames)
    {
        if (frame.process != process || frame.swapChain != swapChain) continue;
        const GameFrame* before = std::exchange(previous, &frame);
        const int64_t shownBefore = frame.shown ? std::exchange(lastShown, frame.shown) : lastShown;
        if (!before) continue;

        const auto sincePresent = [&](int64_t time) { return time ? std::optional(time - frame.presentStart) : std::nullopt; };
        std::optional<int64_t> untilShown = sincePresent(frame.shown), betweenShown;
        if (frame.shown && shownBefore) betweenShown = std::max<int64_t>(frame.shown - shownBefore, 0);
        if (frame.dropped) untilShown = betweenShown = 0;       // as PresentMon does

        csv.text += std::format("{},{},0x{:016X},{},{},{},{},{:.7f},{},{},{},{},{},{},{},{},{},{}\r\n", program, trace.processes[process].pid, frame.swapChain, runtimeName(frame.api), frame.syncInterval, kUnknown,
            frame.dropped ? "1" : frame.shown ? "0" : kUnknown, trace.ms(frame.presentStart - trace.start) / 1000, ms(frame.presentEnd ? std::optional(frame.presentEnd - frame.presentStart) : std::nullopt),
            ms(frame.presentStart - before->presentStart), frame.tearing ? 1 : 0, modeName(frame.mode), ms(sincePresent(frame.gpuEnd)), ms(untilShown), ms(betweenShown),
            ms(sincePresent(frame.gpuStart)), ms(frame.gpuStart ? std::optional(frame.gpuBusy) : std::nullopt), originName(frame.origin));
        ++csv.frames;
    }
    return csv;
}
}
