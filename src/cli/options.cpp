#include "cli/options.h"
#include "base/text.h"
#include "symbols/local_path.h"
#include "symbols/symbolizer.h"

#include <windows.h>
#include <algorithm>
#include <array>

namespace kprof::cli
{
namespace
{
std::optional<double> number(const wchar_t* text, double min, double max)
{
    wchar_t* end = nullptr;
    double value = wcstod(text, &end);
    if (end == text || *end || !(value >= min && value <= max)) return std::nullopt;
    return value;
}

std::vector<std::string> commaSeparated(std::wstring_view text)
{
    std::vector<std::string> items;
    while (!text.empty())
    {
        const std::wstring_view item = text.substr(0, text.find(L','));
        text.remove_prefix(std::min(item.size() + 1, text.size()));
        if (!item.empty()) items.push_back(narrow(item));
    }
    return items;
}

// The name comes from another program and is opened as administrator: only a plain one in the
// session namespace is accepted, never `Global\\` or another object directory.
std::optional<std::wstring> eventName(std::wstring_view text)
{
    constexpr std::wstring_view kPrefix = L"Local\\";
    if (text.starts_with(kPrefix)) text.remove_prefix(kPrefix.size());
    auto allowed = [](wchar_t c)
    {
        return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'_' || c == L'.';
    };
    if (text.empty() || text.size() > 100 || !std::ranges::all_of(text, allowed)) return std::nullopt;
    return std::wstring(kPrefix).append(text);
}

std::wstring objectName(const std::wstring& name) { return name.substr(name.find(L'\\') + 1); }
}

const char* usageText()
{
    return R"(kprof - CPU, GPU and frame profiler for Windows

  kprof run    [options]              record and show the report
  kprof record [options]              only record
  kprof watch  [options]              record in memory and save the latest on request
  kprof summary <trace.etl> [options] what cost the game time and how it is known
  kprof report <trace.etl> [options]  CPU, DPC and ISR report on an existing trace
  kprof frames <trace.etl> [options]  figures of the frames and why each slow one was late
  kprof files  <trace.etl> [options]  which files the disks were busy with, and which took long to open or read
  kprof events <trace.etl> [options]  the moments that you marked, which programs opened and closed, and the priorities set in the game
  kprof network <trace.etl> [options] how much each program sent and received
  kprof memory <trace.etl> [options]  memory and video memory of each program, who asked for it, and speed of the
                                      processor and the graphics card
  kprof code   <trace.etl> -f <name>  which instructions and source lines of a function are slow
  kprof export <trace.etl> [options]  for other programs: call stacks for flame graph tools, the results in JSON, or the
                                      frames in a CSV like those of PresentMon, which CapFrameX opens
  kprof diff   <before.etl> <after.etl> [options]  what uses more CPU now, and what less
  kprof html   <trace.etl> [options]  all of it in a page to share, without your name or your folders
  kprof pack   <trace.etl> [options]  a copy that brings the names of its functions, to open it on another PC; with
                                      --moment, a small file about one slow frame, to send to the developer of the game
  kprof session [<file.session>]      all the slow frames of a time of watching, from the window or from watch --auto,
                                      grouped by cause (default: the latest one of the window)
  kprof counters                      which hardware counters this PC offers
  kprof stop                          end a recording that went on because kprof was killed, and put the sampling back
  kprof --version                     which version of Kernel Profiler this is

Recording (requires administrator):
  -d <seconds>    duration (default 10, unlimited in watch; 0 = until Ctrl+C)
  -r <hz>         samples per second and CPU, 100 to 8000 (default 1000)
  -o <file>       output trace (default kprof.etl; watch adds a number: kprof-001.etl...). It never replaces a file:
                  without -o, run and record add a number too if there is already a kprof.etl
  --replace       in run and record, replace the output trace if it exists
  --profile <p>   diagnose: everything, to find the cause of stutters (default)
                  light: no context switch stacks; it disturbs the game less
                  cpu: only CPU, DPCs and ISRs; no frames, GPU or disk
  --counters [<names>]     also read the counters of the processor, to tell more work from slower work:
                  cycles, instructions, cache misses and mispredicted branches. With names from
                  "kprof counters", separated by commas, those instead of the last two
  --no-network    do not record how much each program sends and receives. Only diagnose does, and it never
                  records what is sent nor to whom
  --no-input      do not record when the mouse moved and when each program found out, which gives the input
                  latency. Only diagnose does, and it never records anything of the keyboard
  --no-file-calls do not record each call to the file system, only what reaches a disk
  --no-waits      do not record in which function each thread waited, only who woke it up. The causes of the slow
                  frames stay the same, and it takes less CPU time from the game
  --allocations   with diagnose, record also who asks for memory. Some programs do it so often that it slows them
  --memory <MB>   in watch, memory for the latest data, 32 to 4096 (default 256)
  --auto <ms>     in watch, also save by itself when a frame of the game takes longer than this and
                  2.5 times the usual
  --max <n>       in watch, save by itself at most this many times (default 20). The first ones as they come, and the
                  rest further apart, to reach the end of a long session
  --stop-event <name>      stop when another program sets this event, which must already exist
  --snapshot-event <name>  same, to save a snapshot in watch
  --mark-event <name>      same, to mark the moment, like Ctrl+Shift+F11

Analysis:
  -p <process>    name or PID (default: the 3 using the most CPU, or the game in summary, frames, events, html, diff, pack
                  and the json and presentmon formats of export; in files, network and memory, all of them)
  -n <rows>       rows per table (default 15)
  --csv <file>    also write one row per frame in frames, per finding in summary, per program and second in
                  network, per reading in memory, or per function in diff
  -o <file>       in export, the file (default: the trace with extension .folded, .json or .csv);
                  in html, the page (default: the trace with extension .html). In both, - writes it to the console
                  and nothing else with it;
                  in diff, the stacks with both figures, for tools that draw differential flame graphs;
                  in pack, the copy (default: the name of the trace with -names, or with -developer and extension
                  .zip with --moment, where .etl leaves out the page with the results). It never replaces a file
  --moment <m>    in pack, only one slow frame of the game and what was around it: worst, or a second of the trace, for
                  the slow frame nearest to it. Without command lines, accounts, or your name and that of the PC
  --around <s>    with --moment, seconds to keep at each side of the frame, 1 to 60 (default 5)
  --programs <p>  in html and in export with the json format, which programs it names: relevant (default), game or all
  -f <function>   in code, its name or part of it: game.exe!update, update...
  --all           in code, show also the stretches without samples
  --source <dirs> in code, where to look for source files, separated by semicolons
  --format <f>    in export: folded (default) or speedscope, the call stacks;
                  json, what stands out, the figures and each slow frame with its causes, without your name
                  or your folders; presentmon, one row per frame of the game, with the columns of PresentMon 1.x
  --share         in diff, compare shares of the CPU time and not the time per frame of the game
  --waiting       in export, time spent waiting instead of CPU time
  -t <TID>        in code and export, only that thread
  --range <ms>-<ms>        in code, export, network and memory, only that part of the trace
  --paths         in files, show where each one is: paths can hold the name of the Windows user
  --local         in network, what programs of this PC send each other instead of what uses the network
  --captures <folder>      in session, where its captures are (default: next to it, or those of the window)
  --offline       do not download symbols
  --packed-names  use only the names that a copy made with pack brings, as on a PC without those programs
  --symbols <dir> where downloaded symbols go (default %LOCALAPPDATA%\Kernel-Profiler\symbols)
  --symbols-path <dirs>    more folders with PDBs, separated by semicolons

Exit code: 0 success, 1 error, 2 invalid option, 3 the trace was saved but recording ended early
because of its size (64 GB at most, always leaving free space on the disk) or because something
else stopped it.
)";
}

namespace
{
constexpr std::pair<std::wstring_view, Command> kCommands[] = {
    { L"-h", Command::Help }, { L"--help", Command::Help }, { L"help", Command::Help }, { L"--version", Command::Version },
    { L"run", Command::Run }, { L"record", Command::Record }, { L"watch", Command::Watch }, { L"report", Command::Report },
    { L"summary", Command::Summary }, { L"html", Command::Html }, { L"frames", Command::Frames }, { L"files", Command::Files }, { L"events", Command::Events }, { L"network", Command::Network }, { L"memory", Command::Memory }, { L"code", Command::Code }, { L"export", Command::Export }, { L"diff", Command::Diff }, { L"pack", Command::Pack }, { L"session", Command::Session },
    { L"counters", Command::Counters }, { L"stop", Command::Stop },
    { L"leftovers", Command::Leftovers }, { L"serve", Command::Serve } };           // started by the window, so not in the help

constexpr std::pair<std::wstring_view, ExportFormat> kFormats[] = {
    { L"folded", ExportFormat::Folded }, { L"speedscope", ExportFormat::Speedscope }, { L"json", ExportFormat::Json }, { L"presentmon", ExportFormat::PresentMon } };

const CaptureExtra* extraOf(std::wstring_view option)
{
    const auto extra = std::ranges::find(kCaptureExtras, option, &CaptureExtra::option);
    return extra == std::end(kCaptureExtras) ? nullptr : &*extra;
}

bool accepts(Command command, std::wstring_view option)
{
    using enum Command;
    auto any = [&](std::initializer_list<Command> commands) { return std::ranges::contains(commands, command); };
    if (option == L"-d" || option == L"-r" || option == L"--profile" || option == L"--stop-event" || option == L"--mark-event" || option == L"--counters") return any({ Run, Record, Watch });
    if (extraOf(option)) return any({ Run, Record, Watch });
    if (option == L"--replace") return any({ Run, Record });
    if (option == L"--memory" || option == L"--snapshot-event" || option == L"--auto" || option == L"--max") return any({ Watch });
    if (option == L"--pipe" || option == L"--folder" || option == L"--proof") return any({ Serve });
    if (option == L"-o") return any({ Run, Record, Watch, Export, Diff, Html, Pack });
    if (option == L"-p") return any({ Run, Report, Summary, Frames, Files, Events, Network, Memory, Code, Export, Diff, Html, Pack });
    if (option == L"--moment" || option == L"--around") return any({ Pack });
    if (option == L"--paths") return any({ Files });
    if (option == L"--local") return any({ Network });
    if (option == L"-n") return any({ Run, Report, Frames, Files, Events, Network, Memory, Code, Diff, Html });
    if (option == L"--symbols" || option == L"--symbols-path" || option == L"--offline") return any({ Run, Report, Summary, Frames, Memory, Code, Export, Diff, Html, Pack, Session });
    if (option == L"--captures") return any({ Session });
    if (option == L"--packed-names") return any({ Report, Summary, Frames, Memory, Code, Export, Diff, Html });
    if (option == L"-t") return any({ Code, Export });
    if (option == L"--range") return any({ Code, Export, Network, Memory });
    if (option == L"-f" || option == L"--all" || option == L"--source") return any({ Code });
    if (option == L"--format" || option == L"--waiting") return any({ Export });
    if (option == L"--share") return any({ Diff });
    if (option == L"--csv") return any({ Frames, Summary, Network, Memory, Diff });
    if (option == L"--programs") return any({ Html, Export });
    return false;
}
}

Result<Options> parseOptions(std::span<const wchar_t* const> args)
{
    if (args.empty()) return fail("Missing command.");
    Options o;
    const std::wstring_view name = args[0];
    auto known = std::ranges::find(kCommands, name, &std::pair<std::wstring_view, Command>::first);
    if (known == std::end(kCommands)) return fail("Unknown command: " + narrow(name));
    o.command = known->second;
    if (o.command == Command::Help) return o;
    if (o.command == Command::Watch) o.duration.reset();

    size_t i = 1;
    bool namesPrograms = false, saysAround = false;
    const bool hasValue = args.size() > 1 && args[1][0] != L'-';
    if (std::ranges::contains(std::array{ Command::Report, Command::Summary, Command::Html, Command::Frames, Command::Files, Command::Events, Command::Network, Command::Memory, Command::Code, Command::Export, Command::Pack }, o.command))
    {
        if (!hasValue) return fail("Missing the trace to analyze.");
        o.trace = args[i++];
    }
    if (o.command == Command::Session)
    {
        o.trace.clear();            // the latest one
        if (hasValue) o.trace = args[i++];
    }
    if (o.command == Command::Diff)
    {
        if (args.size() < 3 || args[1][0] == L'-' || args[2][0] == L'-') return fail("Missing the two traces to compare: first the one before, and then the one after.");
        o.before = args[i++];
        o.trace = args[i++];
    }

    for (; i < args.size(); ++i)
    {
        const std::wstring_view option = args[i];
        if (!accepts(o.command, option)) return fail("Invalid option for " + narrow(name) + ": " + narrow(option));
        if (option == L"--offline") { o.offline = true; continue; }
        if (option == L"--packed-names") { o.onlyPacked = true; continue; }
        if (option == L"--paths") { o.paths = true; continue; }
        if (option == L"--replace") { o.replace = true; continue; }
        if (const CaptureExtra* extra = extraOf(option)) { o.extras.*extra->on = !(CaptureExtras().*extra->on); continue; }
        if (option == L"--local") { o.localTraffic = true; continue; }
        if (option == L"--all") { o.wholeFunction = true; continue; }
        if (option == L"--waiting") { o.waiting = true; continue; }
        if (option == L"--share") { o.share = true; continue; }
        if (option == L"--counters")
        {
            o.counters.wanted = true;
            if (i + 1 < args.size() && args[i + 1][0] != L'-') o.counters.names = commaSeparated(args[++i]);
            continue;
        }
        if (i + 1 >= args.size()) return fail("Missing value for " + narrow(option) + ".");

        const wchar_t* value = args[++i];
        if (!*value) return fail("Empty value for " + narrow(option) + ".");
        if (option == L"--profile")
        {
            auto profile = profileFromName(narrow(value));
            if (!profile) return fail("Unknown profile: " + narrow(value));
            o.profile = *profile;
            continue;
        }
        if (option == L"--stop-event" || option == L"--snapshot-event" || option == L"--mark-event")
        {
            auto event = eventName(value);
            if (!event) return fail("Invalid event name: " + narrow(value));
            (option == L"--stop-event" ? o.stopEvent : option == L"--mark-event" ? o.markEvent : o.snapshotEvent) = std::move(*event);
            continue;
        }
        if (option == L"--pipe" || option == L"--proof")
        {
            auto object = eventName(value);
            if (!object) return fail("Invalid name: " + narrow(value));
            (option == L"--pipe" ? o.pipe : o.proof) = objectName(*object);
            continue;
        }
        if (option == L"--folder") { o.folder = value; continue; }
        if (option == L"--csv") { o.output = value; continue; }
        if (option == L"-o" && o.command == Command::Diff) { o.stacks = value; continue; }
        if (option == L"-o") o.namesTrace = o.command == Command::Run || o.command == Command::Record;
        if (option == L"-o") { (o.command == Command::Export || o.command == Command::Html || o.command == Command::Pack ? o.output : o.trace) = value; continue; }
        if (option == L"-f") { o.function = narrow(value); continue; }
        if (option == L"--symbols-path" || option == L"--source")
        {
            FolderList list = splitFolders(value);
            if (!list.rejected.empty()) return fail("Not a folder of this PC: " + narrow(list.rejected[0]));
            (option == L"--source" ? o.sourceFolders : o.symbolFolders) = std::move(list.folders);
            continue;
        }
        if (option == L"--programs")
        {
            const std::wstring_view which = value;
            namesPrograms = true;
            if (which != L"relevant" && which != L"game" && which != L"all") return fail("Unknown value for --programs: " + narrow(value));
            o.programs = which == L"game" ? NamedPrograms::OnlyGame : which == L"all" ? NamedPrograms::All : NamedPrograms::Relevant;
            continue;
        }
        if (option == L"--format")
        {
            const auto format = std::ranges::find(kFormats, std::wstring_view(value), &std::pair<std::wstring_view, ExportFormat>::first);
            if (format == std::end(kFormats)) return fail("Unknown format: " + narrow(value));
            o.format = format->second;
            continue;
        }
        if (option == L"--range")
        {
            const std::wstring text = value;
            const size_t dash = text.find(L'-', 1);
            auto from = number(text.substr(0, dash).c_str(), 0, 1e9);
            auto to = dash == std::wstring::npos ? std::nullopt : number(text.c_str() + dash + 1, 0, 1e9);
            if (!from || !to || *from >= *to) return fail("Invalid value for --range: " + narrow(value));
            o.rangeMs = { *from, *to };
            continue;
        }
        if (option == L"--moment")
        {
            o.moment = true;
            o.momentAt.reset();
            if (std::wstring_view(value) != L"worst" && !(o.momentAt = number(value, 0, 1e6))) return fail("Invalid value for --moment: " + narrow(value));
            continue;
        }
        if (option == L"-p") { o.process = narrow(value); continue; }
        if (option == L"--symbols") { o.symbolCache = value; continue; }
        if (option == L"--captures") { o.captures = value; continue; }

        std::optional<double> n;
        if (option == L"-d") n = number(value, 0, 86400);
        else if (option == L"-r") n = number(value, 100, 8000);
        else if (option == L"-n" || option == L"--max") n = number(value, 1, 1000);
        else if (option == L"--auto") n = number(value, 5, 2000);
        else if (option == L"-t") n = number(value, 1, UINT32_MAX - 1.0);
        else if (option == L"--around") n = number(value, 1, 60);
        else n = number(value, 32, 4096);
        if (!n) return fail("Invalid value for " + narrow(option) + ": " + narrow(value));

        if (option == L"-r") o.sampleHz = (uint32_t)*n;
        else if (option == L"-n") o.rows = (size_t)*n;
        else if (option == L"-t") o.thread = (uint32_t)*n;
        else if (option == L"--around") o.around = *n, saysAround = true;
        else if (option == L"--memory") o.memoryMb = (uint32_t)*n;
        else if (option == L"--auto") o.automaticMs = *n;
        else if (option == L"--max") o.snapshots = (uint32_t)*n;
        else if (*n == 0) o.duration.reset();
        else o.duration = std::chrono::milliseconds((long long)(*n * 1000));
    }
    // Without --moment the copy holds everything. Accepting these would suggest that it was cut.
    if (o.command == Command::Pack && !o.moment && (saysAround || !o.process.empty())) return fail("-p and --around are only for --moment.");
    if (o.command == Command::Code && o.function.empty()) return fail("Missing the function to show (-f).");
    if (o.command == Command::Export)
    {
        // Ignoring them silently would give something other than what was asked for.
        if (!holdsStacks(o.format) && (o.waiting || o.thread || o.rangeMs)) return fail("--waiting, -t and --range are only for the call stacks.");
        if (namesPrograms && o.format != ExportFormat::Json) return fail("--programs is only for the json format.");
    }
    if (o.command == Command::Serve && (o.pipe.empty() || o.folder.empty() || o.proof.empty())) return fail("serve is started by the window.");
    if (o.symbolCache.empty()) o.symbolCache = defaultSymbolCache();
    return o;
}
}
