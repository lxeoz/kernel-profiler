#pragma once
#include "analysis/html_report.h"
#include "base/error.h"
#include "capture/capture_profile.h"
#include "capture/counter_plan.h"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace kprof::cli
{
enum class Command { Help, Version, Run, Record, Watch, Report, Summary, Html, Frames, Files, Events, Network, Memory, Code, Export, Diff, Pack, Session, Counters, Stop, Leftovers, Serve };
enum class ExportFormat { Folded, Speedscope, Json, PresentMon };
constexpr bool holdsStacks(ExportFormat format) { return format == ExportFormat::Folded || format == ExportFormat::Speedscope; }

// What the command line asks for. Many fields only matter to some commands.
struct Options
{
    Command command = Command::Help;
    std::filesystem::path trace = L"kprof.etl";
    bool namesTrace = false;                    // in run and record, `trace` was asked for and is not the usual name
    bool replace = false;                       // in run and record, overwrite the trace if it exists

    std::optional<std::chrono::milliseconds> duration = std::chrono::seconds(10);  // empty = until Ctrl+C
    uint32_t sampleHz = 1000;
    CaptureProfile profile = CaptureProfile::Diagnose;
    uint32_t memoryMb = 256;
    CounterRequest counters;
    CaptureExtras extras;                       // with Diagnose
    // Names of events that the launching program has already created in the same user session.
    std::wstring stopEvent, snapshotEvent, markEvent;       // empty = none

    // In watch, also save by itself after a frame this slow (ms).
    std::optional<double> automaticMs;
    uint32_t snapshots = 20;                    // at most this many saved by itself

    std::wstring pipe, proof;                   // in serve; see RecordingService
    std::filesystem::path folder;

    std::string process;            // name or PID; empty = the ones using the most CPU
    size_t rows = 15;
    bool offline = false;
    bool onlyPacked = false;                    // only the names that came with the capture
    bool paths = false;
    bool localTraffic = false;                  // in network, the traffic between programs of this PC
    std::filesystem::path symbolCache;
    std::vector<std::filesystem::path> symbolFolders;       // more folders with PDBs

    std::string function;                       // name or part of it, in code
    std::vector<std::filesystem::path> sourceFolders;       // in code, where to look for sources
    bool wholeFunction = false;                 // in code, also the stretches without samples
    std::optional<uint32_t> thread;             // TID
    std::optional<std::pair<double, double>> rangeMs;       // from the start of the trace
    ExportFormat format = ExportFormat::Folded;
    bool share = false;                         // in diff, shares of the CPU time instead of time per frame
    bool waiting = false;                       // in export, the time spent waiting instead of the CPU time

    NamedPrograms programs = NamedPrograms::Relevant;       // in html and JSON, which of the running programs are named

    std::filesystem::path output;               // CSV in frames, summary, network and diff, the page in html, whatever export writes ("-": to the console), the copy in pack
    // In pack, cut the capture around one slow frame and leave out private data: the one nearest to momentAt (in seconds), or the worst one.
    bool moment = false;
    std::optional<double> momentAt;
    double around = 5;                          // seconds kept on each side of it
    std::filesystem::path stacks;               // in diff, where to write the stacks of both captures
    std::filesystem::path before;               // in diff, the earlier capture; `trace` is the later one
    std::filesystem::path captures;             // in session, the folder with the captures; empty = the usual ones
};

Result<Options> parseOptions(std::span<const wchar_t* const> args);
const char* usageText();
}
