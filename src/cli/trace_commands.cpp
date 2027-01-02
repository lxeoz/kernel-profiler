#include "cli/trace_commands.h"
#include "analysis/annotated_code.h"
#include "analysis/call_tree.h"
#include "analysis/file_costs.h"
#include "analysis/findings.h"
#include "analysis/frames_csv.h"
#include "analysis/function_costs.h"
#include "analysis/html_report.h"
#include "analysis/json_report.h"
#include "analysis/memory_requests.h"
#include "analysis/module_choice.h"
#include "analysis/program_choice.h"
#include "analysis/stack_export.h"
#include "base/identity.h"
#include "base/text.h"
#include "cli/audio_report.h"
#include "cli/code_report.h"
#include "cli/event_report.h"
#include "cli/file_report.h"
#include "cli/counter_report.h"
#include "cli/diff_report.h"
#include "cli/findings_report.h"
#include "cli/frame_report.h"
#include "cli/memory_report.h"
#include "cli/network_report.h"
#include "cli/text_report.h"
#include "symbols/source_finder.h"
#include "symbols/symbolizer.h"
#include "trace/trace_loader.h"

#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>

namespace kprof::cli
{
namespace
{
constexpr size_t kDefaultProcesses = 3;

SymbolOptions symbolOptions(const Options& options)
{
    return { options.symbolCache, !options.offline, [](const std::string& m) { fprintf(stderr, "%s\n", m.c_str()); }, options.symbolFolders, options.onlyPacked };
}

// The part of the trace that the options select.
struct Part
{
    std::vector<const ProcessUsage*> processes;     // the ones asked for, or the ones using the most CPU
    std::vector<uint32_t> samples;
    std::vector<uint32_t> threads;                  // of the process or thread asked for; empty without one
    TickRange range;
    std::string title;
};

TickRange rangeOf(const Trace& trace, std::pair<double, double> ms)
{
    auto at = [&](double value) { return trace.start + (int64_t)(value / 1000 * (double)trace.frequency); };
    return { at(ms.first), at(ms.second) };
}

Result<Part> choosePart(const Trace& trace, const CpuUsage& usage, const Options& options)
{
    Part part{ .title = "All processes" };
    if (options.rangeMs) part.range = rangeOf(trace, *options.rangeMs);
    for (const ProcessUsage& p : usage.processes)
    {
        const bool holdsThread = options.thread && std::ranges::contains(p.threads, *options.thread, [&](uint32_t t) { return trace.threads[t].tid; });
        if (options.thread && !holdsThread) continue;
        if (!options.process.empty() && !matchesProcess(trace.processes[p.process], options.process)) continue;
        part.processes.push_back(&p);
    }
    if (part.processes.empty())
        return fail(options.thread ? "No active thread matches the options." : "No active process matches \"" + options.process + "\".");
    if (options.thread || !options.process.empty()) part.title = trace.processes[part.processes[0]->process].name;

    for (const ProcessUsage* p : part.processes)
    {
        for (uint32_t i : p->samples)
        {
            const Sample& sample = trace.samples[i];
            if (sample.time < part.range.t0 || sample.time >= part.range.t1) continue;
            if (!options.thread || trace.threads[sample.thread].tid == *options.thread) part.samples.push_back(i);
        }
        if (!options.thread && options.process.empty()) continue;
        for (uint32_t t : p->threads)
            if (!options.thread || trace.threads[t].tid == *options.thread) part.threads.push_back(t);
    }
    // Interrupts also run on idle CPUs. Those samples belong to the idle process, which is not in the list.
    if (!options.thread && options.process.empty())
        for (uint32_t i = 0; i < trace.samples.size(); ++i)
        {
            const Sample& sample = trace.samples[i];
            if (sample.inInterrupt && !trace.processes[trace.threads[sample.thread].process].pid && sample.time >= part.range.t0 && sample.time < part.range.t1) part.samples.push_back(i);
        }
    std::ranges::sort(part.samples);
    return part;
}

// Says first what the trace lacks: it may be why the rest fails.
Result<Trace> openTrace(const std::filesystem::path& file, FILE* notes = stdout)
{
    auto trace = loadTrace(file);
    if (trace) printLosses(*trace, notes);
    return trace;
}

// kNoIndex if nothing was asked for: then the report looks for the game, and is still useful without one.
Result<uint32_t> chosenGame(const Trace& trace, const Options& options)
{
    return options.process.empty() ? Result<uint32_t>(kNoIndex) : presentingProcess(trace, options.process);
}

// Checked before the analysis, so that neither the trace nor the time is lost.
Result<void> refuseToOverwriteTrace(const std::filesystem::path& output, const std::filesystem::path& trace)
{
    std::error_code ignored;        // the output may not exist yet
    if (output.empty() || !std::filesystem::equivalent(output, trace, ignored)) return {};
    return fail("The output is the trace itself: " + narrow(output.wstring()));
}

// "-" is the console. Another program reads what goes there, so nothing else may be printed to it.
bool isConsole(const std::filesystem::path& output) { return output == L"-"; }

Result<void> save(const std::filesystem::path& file, const std::string& text)
{
    if (isConsole(file))
    {
        _setmode(_fileno(stdout), _O_BINARY);       // the format sets its own line breaks
        const bool written = fwrite(text.data(), 1, text.size(), stdout) == text.size() && fflush(stdout) == 0;
        return written ? Result<void>() : fail("Could not finish writing to the console.");
    }
    std::ofstream out(file, std::ios::binary);
    out << text;
    out.close();
    return out ? Result<void>() : fail("Could not write " + narrow(file.wstring()));
}

// What a report needs from a capture.
struct ReportStudy
{
    CpuUsage usage;
    GameStudy study;
    Findings findings;
};
// functions: also resolve the names of everything the game ran, and not only of what slowed it down.
ReportStudy studyForReport(const Trace& trace, uint32_t game, Symbolizer& symbols, bool functions)
{
    ReportStudy report{ .usage = analyzeCpuUsage(trace) };
    symbols.load(diagnosisModules(trace));
    report.study = studyGame(trace, symbols, game);
    std::unordered_set<uint32_t> modules = causeModules(trace, report.study.blame);
    for (const ProcessUsage& p : report.usage.processes)
        if (functions && p.process == report.study.process)
        {
            const ProcessUsage* const wanted[] = { &p };
            modules.insert_range(modulesToSymbolize(trace, wanted));
        }
    symbols.load(modules);
    report.findings = findWhatStandsOut(trace, report.usage, report.study, symbols);
    return report;
}
}

Result<void> report(const Options& options)
{
    auto trace = loadTrace(options.trace);
    if (!trace) return std::unexpected(trace.error());

    CpuUsage usage = analyzeCpuUsage(*trace);
    printOverview(*trace, usage, options.rows);
    const CounterUsage counted = counterUsage(*trace);
    printCounters(*trace, usage, counted, options.rows);

    std::vector<const ProcessUsage*> selected;
    for (auto& p : usage.processes)
        if (options.process.empty() ? selected.size() < kDefaultProcesses : matchesProcess(trace->processes[p.process], options.process))
            selected.push_back(&p);
    if (selected.empty() && !options.process.empty())
        return fail("No active process matches \"" + options.process + "\".");

    if (!options.process.empty() && selected.size() > 1) printGroup(*trace, usage, selected);

    const std::vector<uint32_t> modules = modulesToSymbolize(*trace, selected);

    fflush(stdout);
    Symbolizer symbols(*trace, symbolOptions(options));
    symbols.load({ modules.begin(), modules.end() });

    printInterrupts(*trace, symbols, options.rows);
    for (auto* p : selected)
    {
        printProcess(*trace, *p, symbols, options.rows);
        printProcessCounters(*trace, *p, counted, symbols, options.rows);
    }
    return {};
}

Result<void> frames(const Options& options)
{
    if (auto safe = refuseToOverwriteTrace(options.output, options.trace); !safe) return safe;
    auto trace = openTrace(options.trace);
    if (!trace) return std::unexpected(trace.error());
    auto process = presentingProcess(*trace, options.process);
    if (!process) return std::unexpected(process.error());

    Symbolizer symbols(*trace, symbolOptions(options));
    symbols.load(diagnosisModules(*trace));
    const GameStudy study = studyGame(*trace, symbols, *process);
    symbols.load(causeModules(*trace, study.blame));

    printFindings(findWhatStandsOut(*trace, analyzeCpuUsage(*trace), study, symbols));
    for (const FrameSeries& chain : study.series) printFrameStats(*trace, chain, study.generation);
    printFrames(*trace, study.blame, symbols, options.rows);
    return options.output.empty() ? Result<void>() : writeFramesCsv(options.output, *trace, study.blame, study.series, symbols);
}

Result<void> summary(const Options& options)
{
    if (auto safe = refuseToOverwriteTrace(options.output, options.trace); !safe) return safe;
    auto trace = openTrace(options.trace);
    if (!trace) return std::unexpected(trace.error());
    auto game = chosenGame(*trace, options);
    if (!game) return std::unexpected(game.error());

    Symbolizer symbols(*trace, symbolOptions(options));
    symbols.load(diagnosisModules(*trace));
    const GameStudy study = studyGame(*trace, symbols, *game);
    symbols.load(causeModules(*trace, study.blame));
    const Findings findings = findWhatStandsOut(*trace, analyzeCpuUsage(*trace), study, symbols);
    printFindings(findings);
    if (study.hasFrames()) printPipelineSummary(*trace, study.frames());
    printNetworkSummary(*trace, study.process);
    printMemorySummary(*trace, study.process);
    printAudioSummary(*trace, study.process);
    return options.output.empty() ? Result<void>() : writeFindingsCsv(options.output, findings);
}

Result<void> exportHtml(const Options& options)
{
    std::filesystem::path file = options.output;
    if (file.empty()) file = std::filesystem::path(options.trace).replace_extension(L".html");
    if (auto safe = refuseToOverwriteTrace(file, options.trace); !safe) return safe;
    auto trace = openTrace(options.trace, isConsole(file) ? stderr : stdout);
    if (!trace) return std::unexpected(trace.error());
    auto game = chosenGame(*trace, options);
    if (!game) return std::unexpected(game.error());

    Symbolizer symbols(*trace, symbolOptions(options));
    const auto [usage, study, findings] = studyForReport(*trace, *game, symbols, true);
    const HtmlReportOptions reportOptions{ .programs = options.programs, .privateWords = privateNames(), .rows = options.rows };
    if (auto saved = save(file, htmlReport(*trace, usage, study, findings, symbols, reportOptions)); !saved) return saved;
    if (!isConsole(file)) printf("Report saved: %s\nIt ends with the list of what it contains: read it before sending it to anybody.\n", narrow(file.wstring()).c_str());
    return {};
}

Result<void> files(const Options& options)
{
    auto trace = openTrace(options.trace);
    if (!trace) return std::unexpected(trace.error());
    FileScope scope;
    if (!options.process.empty())
    {
        for (uint32_t i = 0; i < trace->processes.size(); ++i)
            if (matchesProcess(trace->processes[i], options.process)) scope.processes.push_back(i);
        if (scope.processes.empty()) return fail("No process matches \"" + options.process + "\".");
    }
    printFiles(*trace, fileCosts(*trace, scope), options.rows, options.paths);
    return {};
}

Result<void> events(const Options& options)
{
    auto trace = openTrace(options.trace);
    if (!trace) return std::unexpected(trace.error());
    auto game = chosenGame(*trace, options);
    if (!game)
    {
        // Of a program that draws nothing there are still the priorities of its threads.
        std::vector<uint32_t> matching;
        for (uint32_t i = 0; i < trace->processes.size() && !options.process.empty(); ++i) if (matchesProcess(trace->processes[i], options.process)) matching.push_back(i);
        if (matching.empty()) return std::unexpected(game.error());
        printEvents(*trace, pcEvents(*trace, nullptr), options.rows);
        for (uint32_t process : matching) printThreadEvents(*trace, process, threadEvents(*trace, process, nullptr), options.rows);
        return {};
    }
    // Nothing is downloaded, because which frames were slow does not depend on the names of functions.
    Symbolizer symbols(*trace, { .cacheDir = options.symbolCache, .allowDownload = false });
    const GameStudy study = studyGame(*trace, symbols, *game);
    const SequenceBlame* frames = study.hasFrames() ? &study.frames() : nullptr;
    printEvents(*trace, pcEvents(*trace, frames), options.rows);
    printThreadEvents(*trace, study.process, threadEvents(*trace, study.process, frames), options.rows);
    return {};
}

Result<void> network(const Options& options)
{
    if (auto safe = refuseToOverwriteTrace(options.output, options.trace); !safe) return safe;
    auto trace = openTrace(options.trace);
    if (!trace) return std::unexpected(trace.error());
    NetworkScope scope{ .local = options.localTraffic };
    if (options.rangeMs)
    {
        const TickRange range = rangeOf(*trace, *options.rangeMs);
        scope.t0 = range.t0, scope.t1 = range.t1;
    }
    std::vector<uint32_t> paced;
    if (!options.process.empty())
    {
        for (uint32_t i = 0; i < trace->processes.size(); ++i)
            if (matchesProcess(trace->processes[i], options.process)) scope.processes.push_back(i);
        if (scope.processes.empty()) return fail("No process matches \"" + options.process + "\".");
        paced = scope.processes;
    }
    else if (auto game = presentingProcess(*trace, {})) paced.push_back(*game);
    printNetwork(*trace, scope, paced, options.rows);
    return options.output.empty() ? Result<void>() : writeNetworkCsv(options.output, *trace, scope);
}

Result<void> memory(const Options& options)
{
    if (auto safe = refuseToOverwriteTrace(options.output, options.trace); !safe) return safe;
    auto trace = openTrace(options.trace);
    if (!trace) return std::unexpected(trace.error());
    const TickRange range = options.rangeMs ? rangeOf(*trace, *options.rangeMs) : TickRange{ trace->start, trace->end };
    std::vector<uint32_t> processes;
    for (uint32_t i = 0; !options.process.empty() && i < trace->processes.size(); ++i)
        if (matchesProcess(trace->processes[i], options.process)) processes.push_back(i);
    if (processes.empty() && !options.process.empty()) return fail("No process matches \"" + options.process + "\".");
    printMemory(*trace, range, processes, options.rows);
    if (requestsRecorded(*trace))
    {
        const MemoryScope scope{ range.t0, range.t1, processes };
        Symbolizer symbols(*trace, symbolOptions(options));
        symbols.load(requestModules(*trace, scope));
        printMemoryCosts(*trace, memoryCosts(*trace, symbols, scope), options.rows);
    }
    return options.output.empty() ? Result<void>() : writeMemoryCsv(options.output, *trace, range, processes);
}

Result<void> showCode(const Options& options)
{
    auto trace = openTrace(options.trace);
    if (!trace) return std::unexpected(trace.error());
    const CpuUsage usage = analyzeCpuUsage(*trace);
    auto part = choosePart(*trace, usage, options);
    if (!part) return std::unexpected(part.error());

    // When the name includes the module, only the symbols of that module are needed.
    Symbolizer symbols(*trace, symbolOptions(options));
    std::vector<uint32_t> modules;
    if (const size_t at = options.function.find('!'); at != std::string::npos)
        for (uint32_t i = 0; i < trace->modules.size(); ++i)
            if (equalsNoCase(narrow(fileNameOf(trace->modules[i].path)), options.function.substr(0, at))) modules.push_back(i);
    if (modules.empty()) modules = modulesToSymbolize(*trace, part->processes);
    symbols.load({ modules.begin(), modules.end() });

    const std::vector<std::string> matches = matchFunctions(*trace, part->samples, symbols, options.function);
    const AnnotatedCode code = annotateCode(*trace, part->samples, symbols, symbols, matches.empty() ? options.function : matches[0]);
    if (!code.code) return fail(matches.empty() ? "No function with samples matches \"" + options.function + "\"." : code.error);

    std::vector<Result<SourceText>> sources;
    for (const SourceFile& file : code.code->files) sources.push_back(readSource(file, options.sourceFolders));
    printCode(code, sources, options.rows, options.wholeFunction);
    printOtherMatches(matches);
    return {};
}

namespace
{
Result<void> exportStacks(const Options& options, const std::filesystem::path& file)
{
    const bool folded = options.format == ExportFormat::Folded;
    auto trace = openTrace(options.trace, isConsole(file) ? stderr : stdout);
    if (!trace) return std::unexpected(trace.error());
    const CpuUsage usage = analyzeCpuUsage(*trace);
    auto part = choosePart(*trace, usage, options);
    if (!part) return std::unexpected(part.error());
    if (options.waiting && part->threads.empty()) return fail("Waiting time needs a process (-p) or a thread (-t).");

    Symbolizer symbols(*trace, symbolOptions(options));
    std::vector<uint32_t> modules = modulesToSymbolize(*trace, part->processes);
    if (options.waiting)
        for (const ProcessUsage* process : part->processes) modules.append_range(waitingModules(*trace, *process));
    symbols.load({ modules.begin(), modules.end() });
    const CallTree tree = options.waiting ? waitCallTree(*trace, part->threads, part->range, symbols, GapPart::Waiting) : sampleCallTree(*trace, part->samples, symbols);
    if (!tree.total()) return fail("There is nothing to export in that part of the trace.");

    const StackUnits units = stackUnits(*trace, options.waiting, folded);
    const std::string stacks = folded ? foldedStacks(tree, units) : speedscopeStacks(tree, units, part->title + (options.waiting ? ", waiting time" : ", CPU time"));
    if (auto saved = save(file, stacks); !saved) return saved;
    if (!isConsole(file)) printf("Stacks saved: %s\n", narrow(file.wstring()).c_str());
    return {};
}

Result<void> exportJson(const Options& options, const std::filesystem::path& file)
{
    auto trace = openTrace(options.trace, isConsole(file) ? stderr : stdout);
    if (!trace) return std::unexpected(trace.error());
    auto game = chosenGame(*trace, options);
    if (!game) return std::unexpected(game.error());
    Symbolizer symbols(*trace, symbolOptions(options));
    const auto [usage, study, findings] = studyForReport(*trace, *game, symbols, false);
    if (auto saved = save(file, jsonReport(*trace, usage, study, findings, symbols, { options.programs, privateNames() })); !saved) return saved;
    if (!isConsole(file)) printf("Results saved: %s\nRead it before sending it to anybody.\n", narrow(file.wstring()).c_str());
    return {};
}

Result<void> exportFrames(const Options& options, const std::filesystem::path& file)
{
    auto trace = openTrace(options.trace, isConsole(file) ? stderr : stdout);
    if (!trace) return std::unexpected(trace.error());
    auto process = presentingProcess(*trace, options.process);
    if (!process) return std::unexpected(process.error());
    const FramesCsv csv = presentMonCsv(*trace, *process, privateNames());
    if (!csv.frames) return fail("There are no frames to export.");
    if (auto saved = save(file, csv.text); !saved) return saved;
    if (!isConsole(file)) printf("Saved %zu frames: %s\n", csv.frames, narrow(file.wstring()).c_str());
    return {};
}
}

Result<void> exportData(const Options& options)
{
    std::filesystem::path file = options.output;
    if (file.empty()) file = std::filesystem::path(options.trace).replace_extension(options.format == ExportFormat::Folded ? L".folded" : options.format == ExportFormat::PresentMon ? L".csv" : L".json");
    if (auto safe = refuseToOverwriteTrace(file, options.trace); !safe) return safe;
    switch (options.format)
    {
    case ExportFormat::Json:       return exportJson(options, file);
    case ExportFormat::PresentMon: return exportFrames(options, file);
    default:                       return exportStacks(options, file);
    }
}

Result<void> diff(const Options& options)
{
    for (const auto& output : { options.output, options.stacks })
        for (const auto& input : { options.before, options.trace })
            if (auto safe = refuseToOverwriteTrace(output, input); !safe) return safe;
    auto before = openTrace(options.before);
    if (!before) return std::unexpected(before.error());
    auto now = openTrace(options.trace);
    if (!now) return std::unexpected(now.error());

    // Symbols are loaded for the same modules on both sides: a function named in only one of them could not be paired.
    std::set<std::string> files;
    for (const Trace* trace : { &*before, &*now })
    {
        std::vector<const ProcessUsage*> active;
        const CpuUsage usage = analyzeCpuUsage(*trace);
        const ProgramChoice programs = choosePrograms(*trace);
        for (const ProcessUsage& p : usage.processes)
            if (options.process.empty() ? !programs.game() || p.process == programs.game()->process : matchesProcess(trace->processes[p.process], options.process)) active.push_back(&p);
        for (uint32_t module : modulesToSymbolize(*trace, active)) files.insert(lowerCase(narrow(fileNameOf(trace->modules[module].path))));
    }
    auto profileOf = [&](const Trace& trace) {
        Symbolizer symbols(trace, symbolOptions(options));
        std::unordered_set<uint32_t> modules;
        for (uint32_t i = 0; i < trace.modules.size(); ++i)
            if (files.contains(lowerCase(narrow(fileNameOf(trace.modules[i].path))))) modules.insert(i);
        symbols.load(modules);
        return profileStacks(trace, symbols);
    };
    const StackProfile a = profileOf(*before), b = profileOf(*now);

    ProfileScope scope;
    if (!options.process.empty())
    {
        const CpuUsage usage = analyzeCpuUsage(*now);
        const auto found = std::ranges::find_if(usage.processes, [&](const ProcessUsage& p) { return matchesProcess(now->processes[p.process], options.process); });
        if (found == usage.processes.end()) return fail("No active process matches \"" + options.process + "\" in the second trace.");
        scope.process = found->process;
    }
    else if (b.game()) scope.process = b.game()->process;
    const ScopeMatch match = matchScope(b, scope, a);
    if (!match.problem.empty()) return fail(match.problem);
    const std::string why = options.share ? "" : whyNotPerFrame(a, match.scope, b, scope);
    const ProfileDiff diff = compareProfiles(a, match.scope, b, scope, options.share || !why.empty() ? DiffUnit::Share : DiffUnit::PerFrame);
    if (!diff.problem.empty()) return fail(diff.problem);

    std::vector<std::string> remarks;
    if (!why.empty()) remarks.push_back(why + " Shares are compared instead.");
    if (!match.note.empty()) remarks.push_back(match.note);
    printDiff(scope.process ? b.processes[*scope.process].name : "all the programs", remarks, a, b, diff, options.rows);
    for (const auto& [file, contents] : { std::pair{ options.stacks, &differentialStacks }, std::pair{ options.output, &diffCsv } })
    {
        if (file.empty()) continue;
        std::ofstream out(file, std::ios::binary);
        out << contents(diff);
        out.close();
        if (!out) return fail("Could not write " + narrow(file.wstring()));
        printf("Saved: %s\n", narrow(file.wstring()).c_str());
    }
    return {};
}
}
