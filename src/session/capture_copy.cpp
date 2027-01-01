#include "session/capture_copy.h"
#include "analysis/cpu_usage.h"
#include "analysis/game_study.h"
#include "analysis/interrupt_costs.h"
#include "analysis/memory_requests.h"
#include "analysis/module_choice.h"
#include "base/event_sources.h"
#include "session/name_table.h"
#include "symbols/image_description.h"
#include "symbols/local_path.h"
#include "trace/etl_copy.h"
#include "trace/packed_names_event.h"

#include <algorithm>
#include <unordered_set>
#include <vector>

namespace kprof
{
const char* const kCopyIsWholeCapture = "It is still the whole capture, with the paths and the command lines of the programs that were open and the identifier of their account. "
    "Those can hold a user name, and sometimes a password: only give it to somebody you trust.";

SymbolOptions symbolOptions(const NamingOptions& naming)
{
    return { .cacheDir = naming.symbolCache.empty() ? defaultSymbolCache() : naming.symbolCache, .allowDownload = naming.allowDownload, .folders = splitFolders(naming.symbolPath).folders };
}

namespace
{
// Progress at the end of each step. Naming takes longer than copying the file.
constexpr double kChosen = 0.12, kNamed = 0.8;

// Downloads the missing symbols of the modules that the window and the reports name by themselves. The rest
// are not worth it: a capture has hundreds of modules with a handful of samples.
void downloadWhatMatters(const Trace& trace, const SymbolOptions& options, std::stop_token stop)
{
    constexpr double kMinShare = 0.001;
    const CpuUsage usage = analyzeCpuUsage(trace);
    std::vector<const ProcessUsage*> busy;
    for (const ProcessUsage& process : usage.processes)
        if ((double)process.running >= kMinShare * (double)usage.capacity) busy.push_back(&process);
    std::vector<uint32_t> modules = modulesToSymbolize(trace, busy);
    for (const ProcessUsage* process : busy)
    {
        if (stop.stop_requested()) return;
        modules.append_range(waitingModules(trace, *process));
    }

    Symbolizer symbols(trace, options);
    const std::unordered_set<uint32_t> drivers = diagnosisModules(trace);
    symbols.load(std::vector<uint32_t>(drivers.begin(), drivers.end()), {}, stop);
    const GameStudy study = studyGame(trace, symbols, kNoIndex, stop);
    if (stop.stop_requested()) return;
    modules.append_range(causeModules(trace, study.blame));
    modules.append_range(requestModules(trace));
    symbols.load(modules, {}, stop);
}

// All the addresses of the trace, sorted and therefore grouped by module.
struct Addresses
{
    std::vector<Frame> all, samples, returns;

    Addresses(const Trace& trace, std::stop_token stop) : all(distinctFrames(trace, stop))
    {
        std::unordered_set<Frame> seen[2];
        for (const auto& stack : trace.stacks)
        {
            if (stop.stop_requested()) return;
            for (size_t i = 0; i < stack.size(); ++i) seen[i != 0].insert(stack[i]);
        }
        for (const Sample& sample : trace.samples) seen[0].insert(sample.ip);
        samples.assign(seen[0].begin(), seen[0].end());
        returns.assign(seen[1].begin(), seen[1].end());
        std::ranges::sort(samples);
        std::ranges::sort(returns);
    }

    std::vector<uint32_t> modules() const
    {
        std::vector<uint32_t> out;
        for (Frame frame : all)
            if (const uint32_t module = frameModule(frame); module != kNoModule && (out.empty() || out.back() != module)) out.push_back(module);
        return out;
    }

    static std::vector<uint32_t> of(uint32_t module, const std::vector<Frame>& frames)
    {
        std::vector<uint32_t> rvas;
        for (Frame frame : std::ranges::equal_range(frames, module, {}, frameModule)) rvas.push_back(frameRva(frame));
        return rvas;
    }
};
}

CaptureNames gatherNames(const Trace& trace, const std::vector<Module>& called, const SymbolOptions& options, size_t largest,
    const std::function<void(double)>& progress, std::stop_token stop)
{
    CaptureNames result;
    const auto report = [&](double done) { if (progress) progress(done); };
    const Addresses addresses(trace, stop);
    const std::vector<uint32_t> modules = addresses.modules();
    if (options.allowDownload) downloadWhatMatters(trace, options, stop);
    if (stop.stop_requested()) return result;
    report(kChosen);

    // All the modules, with what this PC already has. Missing files are only counted: there can be hundreds.
    SymbolOptions local = options;
    local.allowDownload = false;
    local.onProgress = {};
    const std::unordered_set<uint32_t> drivers = interruptModules(trace);
    size_t done = 0;
    Symbolizer symbols(trace, local);
    symbols.load(modules, [&](uint32_t module) {
        const std::vector<uint32_t> all = Addresses::of(module, addresses.all), samples = Addresses::of(module, addresses.samples), returns = Addresses::of(module, addresses.returns);
        auto names = symbols.pack(module, { all, samples, returns }, stop);
        report(kChosen + (1 - kChosen) * (double)++done / (double)modules.size());
        if (!names)
        {
            ++result.unnamed;
            return;
        }
        if (drivers.contains(module)) names->description = describeImage(trace.modules[module]);
        ++result.modules;
        result.functions += (uint32_t)std::ranges::count_if(names->functions, &PackedNames::Function::known);
        result.events.append_range(encodePackedNames(called[module], *names, largest));
    }, stop);
    return result;
}

Result<CaptureCopy> saveWithNames(const std::filesystem::path& source, const Trace& trace, const std::filesystem::path& target,
    const CaptureCopyOptions& options, std::stop_token stop)
{
    const auto canceled = [] { return fail("Canceled."); };
    const auto report = [&](double done) { if (options.progress) options.progress(done); };
    if (!trace.packedNames.empty()) return fail("This capture already brings the names of its functions.");
    // Checked before the long part.
    auto etl = EtlCopy::open(source);
    if (!etl) return std::unexpected(etl.error());
    std::error_code ignored;
    if (!options.replace && std::filesystem::exists(target, ignored)) return fail("There is already a file with that name.");

    const CaptureNames names = gatherNames(trace, trace.modules, options.symbols, etl->largestEvent(), [&](double done) { report(kNamed * done); }, stop);
    if (stop.stop_requested()) return canceled();
    if (names.events.empty()) return fail("None of the files of this capture is on this PC in the same version: there are no names to save.");

    const auto written = etl->write(target, source::OwnNames, kPackedNamesEvent, names.events,
        { .replace = options.replace, .progress = [&](double part) { report(kNamed + (1 - kNamed) * part); }, .stop = stop });
    if (!written) return std::unexpected(written.error());
    CaptureCopy result{ .modules = names.modules, .functions = names.functions, .unnamed = names.unnamed };
    result.bytes = *written;
    result.added = *written - std::filesystem::file_size(source, ignored);
    return result;
}
}
