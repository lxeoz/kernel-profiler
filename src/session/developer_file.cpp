#include "session/developer_file.h"
#include "analysis/formatters.h"
#include "analysis/findings.h"
#include "analysis/html_report.h"
#include "analysis/module_choice.h"
#include "analysis/report_names.h"
#include "base/event_sources.h"
#include "base/identity.h"
#include "base/text.h"
#include "base/zip.h"
#include "session/capture_copy.h"
#include "trace/etl_copy.h"
#include "trace/etl_piece.h"
#include "trace/packed_names_event.h"
#include "trace/trace_loader.h"

#include <windows.h>
#include <format>
#include <fstream>
#include <map>
#include <tuple>

namespace kprof
{
const char* const kDeveloperFileHolds = "One slow frame with some seconds around it: what each thread was doing, which functions ran, the disks and the graphics card. "
    "The whole capture stays on this PC, and nothing is sent: you attach the file yourself.";
const char* const kDeveloperFileLeavesOut = "Taken out: the command lines and the accounts of all programs, the name of this PC, your name in the paths, "
    "and the names of what is in your Documents, Desktop, Downloads, Pictures, Music, Videos and OneDrive, unless it is in the folder of the game or in My Games.";
const char* const kDeveloperFileStillSays = "Still there: the names of all the programs that were open while recording, their threads and services, the names and folders of other files that were read or written, names of "
    "functions, the parts and the settings of this PC, and when it was recorded. Only give it to somebody you trust.";

namespace
{
// Progress at the end of each step.
constexpr double kStudied = 0.2, kCut = 0.5, kRead = 0.6, kNamed = 0.8, kChecked = 0.9;
constexpr wchar_t kTraceName[] = L"slow-frame.etl", kPageName[] = L"results.html", kZipName[] = L"ready.zip";

std::unexpected<Error> canceled() { return fail("Canceled."); }

// A temporary folder that is deleted with everything in it.
class WorkFolder
{
public:
    WorkFolder() = default;
    WorkFolder(const WorkFolder&) = delete;
    WorkFolder& operator=(const WorkFolder&) = delete;
    ~WorkFolder()
    {
        std::error_code ignored;
        if (!path_.empty()) std::filesystem::remove_all(path_, ignored);
    }

    Result<void> create()
    {
        std::error_code error;
        const std::filesystem::path path = std::filesystem::temp_directory_path(error) / std::format(L"kprof-piece-{}-{}", GetCurrentProcessId(), GetTickCount64());
        if (error || !std::filesystem::create_directory(path, error)) return fail("Could not create a folder for temporary files.");
        path_ = path;
        return {};
    }
    std::filesystem::path operator/(const wchar_t* name) const { return path_ / name; }
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

struct Studied
{
    Symbolizer symbols;
    GameStudy study;

    Studied(const Trace& trace, const SymbolOptions& options, uint32_t process, std::optional<uint64_t> swapChain, std::stop_token stop) : symbols(trace, options)
    {
        const std::unordered_set<uint32_t> drivers = diagnosisModules(trace);
        symbols.load(std::vector<uint32_t>(drivers.begin(), drivers.end()), {}, stop);
        study = studyGame(trace, symbols, process, stop, swapChain);
    }
};

std::wstring folderOf(const Trace& trace, uint32_t process)
{
    // Two programs can have the same name in different folders. Then there is no telling which is the game.
    std::wstring found;
    for (const Module& module : trace.modules)
    {
        if (!equalsNoCase(narrow(fileNameOf(module.path)), trace.processes[process].name)) continue;
        std::wstring folder = module.path.substr(0, module.path.size() - fileNameOf(module.path).size());
        while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) folder.pop_back();
        if (!found.empty() && found != folder) return {};
        found = std::move(folder);
    }
    return found;
}

// The modules of the piece with their real paths, to look for them on this PC.
std::vector<Module> onThisPc(const Trace& whole, const Trace& piece, const PieceOptions& options)
{
    const auto key = [](const Module& module, std::wstring path) { return std::tuple(std::move(path), module.timeDateStamp, module.size); };
    std::map<std::tuple<std::wstring, uint32_t, uint32_t>, const Module*> real;
    for (const Module& module : whole.modules) real.emplace(key(module, coveredPath(module.path, options, true)), &module);
    std::vector<Module> modules = piece.modules;
    for (Module& module : modules)
        if (const auto found = real.find(key(module, module.path)); found != real.end()) module.path = found->second->path;
    return modules;
}

Result<void> writePage(const std::filesystem::path& file, const Trace& piece, const GameStudy& study, FrameNamer& namer, const std::vector<std::string>& words, std::stop_token stop)
{
    const CpuUsage usage = analyzeCpuUsage(piece);
    const Findings findings = findWhatStandsOut(piece, usage, study, namer);
    const std::string page = htmlReport(piece, usage, study, findings, namer, { .privateWords = words }, stop);
    if (stop.stop_requested()) return canceled();
    std::ofstream out(file, std::ios::binary);
    out.write(page.data(), (std::streamsize)page.size());
    out.close();
    if (!out) return fail("Could not write the page with the results.");
    return {};
}

Result<Moment> chooseMoment(const Trace& trace, const GameStudy& study, const DeveloperFileOptions& options)
{
    if (study.process == kNoIndex) return fail(study.noGame.empty() ? "There is no game in this capture." : study.noGame);
    std::optional<uint32_t> frame = options.frame;
    if (!frame && options.at)
    {
        frame = slowFrameNear(study, trace.start + (int64_t)(*options.at * (double)trace.frequency));
        if (!frame) return fail("This capture has no slow frames.");
    }
    const auto moment = momentOf(trace, study, frame, options.around);
    if (!moment) return fail(frame ? "That frame cannot be sent: it is not known how long it took." : "This capture has no frames of that program.");
    return *moment;
}
}

std::wstring developerFileName(const std::filesystem::path& capture) { return capture.stem().wstring() + L"-developer" + (canZip() ? L".zip" : L".etl"); }

std::string developerFileText(const DeveloperFile& made)
{
    constexpr double kMB = 1 << 20;
    std::string text = std::format("Saved: {} ({:.1f} MB). It holds {:.1f} s of the {:.1f} s of the capture, which takes {:.1f} MB.\n", narrow(made.file.wstring()), (double)made.bytes / kMB, made.seconds,
        made.wholeSeconds, (double)made.before / kMB);
    text += std::format("It is about the {} of {} at {:.2f} s, which took {:.1f} ms", made.slow ? "slow frame" : "frame", made.program, made.frameAt, made.frameMs);
    text += made.explanation.empty() ? "." : std::format(". Main cause: {}.", made.explanation);
    if (made.otherSlow) text += std::format(" {} more inside.", countText(made.otherSlow, "slow frame", "slow frames"));
    if (!made.pieceExplanation.empty())
        text += std::format("\nThe file does not say quite the same of that frame, because it has less to compare it with: {}. Try with more seconds around it.", made.pieceExplanation);
    text += made.functions ? std::format("\nIt brings the names of {}.", countText(made.functions, "function", "functions")) : "\nIt brings no names of functions: none of the files of the capture is on this PC in the same version.";
    if (made.functions && made.unnamed) text += std::format(" {} without names: changed since the recording, or not on this PC.", countText(made.unnamed, "file", "files"));
    if (made.unreadable) text += std::format("\n{} left out because of being damaged.", countText(made.unreadable, "event was", "events were"));
    return text;
}

Result<DeveloperFile> saveForDeveloper(const std::filesystem::path& source, const Trace& trace, const std::filesystem::path& target,
    const DeveloperFileOptions& options, std::stop_token stop)
{
    const auto step = [&](double from, double to) { return [&options, from, to](double done) { if (options.progress) options.progress(from + (to - from) * done); }; };
    if (trace.piece) return fail("This capture is already a part of another one, made to be sent: send this very file.");
    std::error_code ignored;
    if (!options.replace && std::filesystem::exists(target, ignored)) return fail("There is already a file with that name.");
    if (std::filesystem::equivalent(source, target, ignored)) return fail("The capture itself cannot be replaced.");
    const std::wstring extension = widen(lowerCase(narrow(target.extension().wstring())));
    const bool zip = extension != L".etl";
    if (zip && extension != L".zip") return fail("The file has to be a .zip or an .etl.");
    if (zip && !canZip()) return fail("This Windows cannot make a .zip. Save it as .etl.");

    DeveloperFile made{ .file = target, .before = std::filesystem::file_size(source, ignored) };
    uint32_t about = options.process;
    std::optional<uint64_t> swapChain = options.swapChain;
    if (options.frame && *options.frame < trace.graphics.frames.size()) about = trace.graphics.frames[*options.frame].process, swapChain = trace.graphics.frames[*options.frame].swapChain;
    Studied whole(trace, options.symbols, about, swapChain, stop);
    if (stop.stop_requested()) return canceled();
    const auto moment = chooseMoment(trace, whole.study, options);
    if (!moment) return std::unexpected(moment.error());
    const Piece& piece = moment->piece;
    const auto seconds = [&](int64_t ticks) { return (double)ticks / (double)trace.frequency; };
    const Explanation before = explanationOf(trace, whole.study, piece.frame, whole.symbols);
    made.explanation = before.text;
    made.slow = moment->slow;
    made.program = trace.processes[whole.study.process].name;
    made.seconds = seconds(piece.t1 - piece.t0), made.wholeSeconds = seconds(piece.whole);
    made.frameAt = seconds(moment->start - trace.start);
    made.otherSlow = otherSlowFrames(whole.study, *moment);
    made.frameMs = trace.ms(moment->length);
    step(0, kStudied)(1);

    std::vector<std::string> words = usersInPaths(trace);
    words.append_range(privateNames());
    PieceOptions cut{ .piece = piece, .programs = programsBehind(trace, whole.study, piece, whole.symbols), .programFolder = folderOf(trace, whole.study.process), .personalFolders = personalFolders(), .progress = step(kStudied, kCut), .stop = stop };
    for (const std::string& word : words) cut.privateWords.push_back(widen(word));

    WorkFolder folder;
    if (auto created = folder.create(); !created) return std::unexpected(created.error());
    const std::filesystem::path inside = folder / kTraceName, named = folder / L"named.etl";
    const auto written = writePiece(source, inside, cut);
    if (!written) return std::unexpected(written.error());
    made.unreadable = written->unreadable;

    // Read back because its list of modules is its own: only the ones that appear in it.
    auto small = loadTrace(inside, { .stop = stop, .progress = step(kCut, kRead) });
    if (!small) return std::unexpected(small.error());
    // It keeps the file open, so it has to be destroyed before the file is moved.
    std::optional etl = EtlCopy::open(inside);
    if (!*etl) return std::unexpected(etl->error());
    const std::vector<Module> called = small->modules;
    small->modules = onThisPc(trace, *small, cut);
    const CaptureNames names = gatherNames(*small, called, options.symbols, (*etl)->largestEvent(), step(kRead, kNamed), stop);
    if (stop.stop_requested()) return canceled();
    made.functions = names.functions, made.unnamed = names.unnamed;
    if (!names.events.empty())
        if (const auto added = (*etl)->write(named, source::OwnNames, kPackedNamesEvent, names.events, { .stop = stop }); !added) return std::unexpected(added.error());
    etl.reset();
    std::error_code error;
    if (!names.events.empty()) std::filesystem::rename(named, inside, error);
    if (error) return fail("Could not put the names in the file: " + error.message());
    cut.progress = {};
    if (auto clean = checkNothingPrivate(inside, cut); !clean) return std::unexpected(clean.error());

    // Studied as on the PC of whoever receives it: only with the names that the file brings.
    auto last = loadTrace(inside, { .stop = stop });
    if (!last) return std::unexpected(last.error());
    SymbolOptions theirs = options.symbols;
    theirs.onlyPacked = true, theirs.allowDownload = false, theirs.onProgress = {};
    uint32_t process = 0;
    while (process < last->processes.size() && !(last->processes[process].pid == piece.pid && last->processes[process].name == made.program)) ++process;
    if (process == last->processes.size()) return fail("The part that was cut does not hold the program, so nothing was saved.");
    Studied theirView(*last, theirs, process, whole.study.frames().sequence.swapChain, stop);
    if (stop.stop_requested()) return canceled();
    const Explanation after = explanationOf(*last, theirView.study, piece.frame, theirView.symbols);
    if (!sameExplanation(before, after)) made.pieceExplanation = after.slow ? after.text : "it is not a slow frame";
    step(kNamed, kChecked)(1);

    std::filesystem::path ready = inside;
    made.trace = std::filesystem::file_size(inside, ignored);
    if (zip)
    {
        if (auto page = writePage(folder / kPageName, *last, theirView.study, theirView.symbols, words, stop); !page) return std::unexpected(page.error());
        ready = folder / kZipName;
        if (auto zipped = writeZip(folder.path(), kZipName, { kTraceName, kPageName }, stop); !zipped) return std::unexpected(zipped.error());
    }
    made.bytes = std::filesystem::file_size(ready, ignored);
    if (stop.stop_requested()) return canceled();
    const DWORD how = MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH | (options.replace ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!MoveFileExW(ready.c_str(), target.c_str(), how)) return fail("Could not save " + narrow(target.wstring()) + ": " + describeWin32(GetLastError()));
    step(kChecked, 1)(1);
    return made;
}
}
