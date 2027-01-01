#include "session/document.h"
#include "analysis/module_choice.h"
#include "base/text.h"
#include "symbols/local_path.h"
#include "symbols/symbolizer.h"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>

namespace fs = std::filesystem;

namespace kprof
{
namespace
{
using Clock = std::chrono::steady_clock;

// Not more often: each new table repeats the analyses that show names.
constexpr auto kPublishInterval = std::chrono::milliseconds(250);
constexpr double kProgressStep = 0.01;
// Processes below this share of the CPU are only symbolized on request.
constexpr double kMinShare = 0.001;

uint64_t nextId()
{
    static std::atomic<uint64_t> next = 0;
    return ++next;
}

// The interface may drop the last reference, and freeing a large trace would stall it.
std::shared_ptr<const Trace> shareTrace(Trace&& trace)
{
    return { new Trace(std::move(trace)), [](const Trace* t) { background::dispose([t] { delete t; }); } };
}

// Closing its PDBs would stall the interface too.
std::shared_ptr<CodeLoader> shareCode(std::shared_ptr<const Trace> trace, fs::path cache, bool allowDownload, std::vector<fs::path> folders)
{
    return { new CodeLoader(std::move(trace), std::move(cache), allowDownload, std::move(folders)), [](CodeLoader* c) { background::dispose([c] { delete c; }); } };
}

class Notifier
{
public:
    explicit Notifier(std::function<void()> callback) : callback_(std::move(callback)) {}
    void operator()() const { if (enabled_ && callback_) callback_(); }
    void disable() { enabled_ = false; }
private:
    std::function<void()> callback_;
    std::atomic<bool> enabled_ = true;
};
}

struct Document::State
{
    fs::path file;
    DocumentOptions options;
    std::shared_ptr<Notifier> notify;

    std::mutex mutex;                               // protects published and wanted
    std::condition_variable_any changed;
    Published published;
    std::deque<uint32_t> wanted;                    // processes to symbolize
    std::atomic<uint64_t> version = 0;              // of published
    std::atomic<double> progress = -1;

    WorkerPool workers;
    std::jthread loader, symbols;                   // last, because they use everything above

    State(fs::path f, DocumentOptions o)
        : file(std::move(f)), options(std::move(o)), notify(std::make_shared<Notifier>(options.onChange)), workers(options.workers)
    {
    }

    void start()
    {
        loader = std::jthread([this](std::stop_token stop) { guarded([&] { load(stop); }); });
        symbols = std::jthread([this](std::stop_token stop) { guarded([&] { symbolize(stop); }); });
    }

    void requestStop()
    {
        notify->disable();
        loader.request_stop();
        symbols.request_stop();
        workers.cancelAll();
    }

    template <class Change> void publish(Change change)
    {
        {
            std::scoped_lock lock(mutex);
            change(published);
            ++version;
        }
        (*notify)();
    }

    // An exception escaping a thread would end the process (e.g. out of memory).
    template <class Body> void guarded(Body body)
    {
        std::string what;
        try { body(); return; }
        catch (const std::bad_alloc&) { what = "Not enough memory for this capture."; }
        catch (const std::exception& e) { what = std::string("Unexpected error: ") + e.what(); }
        publish([&](Published& p) {
            p.symbols.busy = false;
            if (p.stage == LoadStage::Ready) p.symbols.notes.push_back(what);
            else { p.stage = LoadStage::Failed; p.error = what; }
        });
        changed.notify_all();
    }

    void load(std::stop_token stop);
    void symbolize(std::stop_token stop);
    fs::path symbolCache() const { return options.symbolCache.empty() ? defaultSymbolCache() : options.symbolCache; }
    std::vector<uint32_t> initialProcesses(const Trace& trace, const CpuUsage& usage) const;
};

void Document::State::load(std::stop_token stop)
{
    const LoadOptions control{ stop, [&](double value) {
        value = std::clamp(value, 0.0, 1.0);
        if (value < 1 && value - progress < kProgressStep) return;
        progress = value;
        (*notify)();
    } };
    Result<Trace> result = options.loader ? options.loader(file, control) : loadTrace(file, control);
    if (stop.stop_requested()) return;
    if (!result)
    {
        publish([&](Published& p) { p.stage = LoadStage::Failed; p.error = result.error().message; });
        changed.notify_all();
        return;
    }

    auto trace = shareTrace(std::move(*result));
    auto usage = std::make_shared<const CpuUsage>(analyzeCpuUsage(*trace));
    auto programs = std::make_shared<const ProgramChoice>(choosePrograms(*trace));
    auto names = std::make_shared<const NameTable>(*trace);
    FolderList folders = splitFolders(options.symbolPath);
    auto code = shareCode(trace, symbolCache(), options.allowDownload, std::move(folders.folders));
    if (stop.stop_requested()) return;
    publish([&](Published& p) {
        p.stage = LoadStage::Ready;
        p.trace = std::move(trace);
        p.usage = std::move(usage);
        p.programs = std::move(programs);
        p.names = std::move(names);
        p.code = std::move(code);
        for (const std::wstring& rejected : folders.rejected) p.symbols.notes.push_back("Not a folder of this PC, so no symbols are looked for there: " + narrow(rejected));
        p.namesRevision = 1;
        p.symbols.busy = true;
        p.symbols.activity = "Looking for symbols";
    });
    changed.notify_all();
}

std::vector<uint32_t> Document::State::initialProcesses(const Trace& trace, const CpuUsage& usage) const
{
    std::vector<uint32_t> out;
    for (const ProcessUsage& process : usage.processes)
        if ((double)process.running >= kMinShare * (double)usage.capacity && process.process < trace.processes.size()) out.push_back(process.process);
    return out;
}

void Document::State::symbolize(std::stop_token stop)
{
    std::shared_ptr<const Trace> trace;
    std::shared_ptr<const CpuUsage> usage;
    std::shared_ptr<const NameTable> table;
    {
        std::unique_lock lock(mutex);
        changed.wait(lock, stop, [&] { return published.stage != LoadStage::Loading; });
        if (stop.stop_requested() || published.stage != LoadStage::Ready) return;
        trace = published.trace;
        usage = published.usage;
        table = published.names;
        // Behind what the interface has already asked for.
        for (uint32_t process : initialProcesses(*trace, *usage)) wanted.push_back(process);
    }

    const std::vector<Frame> frames = distinctFrames(*trace, stop);
    auto rvasOf = [&](uint32_t module) {
        auto range = std::ranges::equal_range(frames, module, {}, frameModule);
        std::vector<uint32_t> rvas;
        rvas.reserve(range.size());
        for (Frame frame : range) rvas.push_back(frameRva(frame));
        return rvas;
    };

    std::unordered_set<uint32_t> seen;
    uint32_t resolved = 0, total = 0;
    Clock::time_point lastPublished{};
    auto publishNames = [&] {
        lastPublished = Clock::now();
        publish([&](Published& p) {
            p.names = table;
            ++p.namesRevision;
            p.symbols.resolved = resolved;
            p.symbols.total = total;
        });
    };

    SymbolOptions symbolOptions{ symbolCache(), options.allowDownload,
        [&](const std::string& message) {
            publish([&](Published& p) {
                // What ends in an ellipsis is the current activity; the rest are notes.
                if (message.ends_with("...")) p.symbols.activity = message.substr(0, message.size() - 3);
                else if (!std::ranges::contains(p.symbols.notes, message)) p.symbols.notes.push_back(message);
            });
        }, splitFolders(options.symbolPath).folders };

    auto resolve = [&](const std::vector<uint32_t>& candidates) {
        std::vector<uint32_t> modules;
        for (uint32_t module : candidates)
            if (seen.insert(module).second) modules.push_back(module);
        if (modules.empty() || stop.stop_requested()) return;
        total += (uint32_t)modules.size();

        // One per batch, because there is no need to keep the PDBs open once the names are copied.
        Symbolizer symbolizer(*trace, symbolOptions);
        symbolizer.load(modules, [&](uint32_t module) {
            table = table->with(module, std::make_shared<ModuleNames>(rvasOf(module),
                [&](uint32_t rva) -> const std::string& { return symbolizer.name((Frame)module << 32 | rva); }, symbolizer.sourceOf(module)));
            ++resolved;
            if (Clock::now() - lastPublished >= kPublishInterval) publishNames();
        }, stop);
        if (stop.stop_requested()) return;
        publishNames();

        // Finding what was inlined at each address takes much longer, so the names are published first.
        for (uint32_t module : modules)
        {
            if (!symbolizer.hasInlined(module)) continue;
            auto names = ModuleNames::withInlined(*table->names(module), addressesIn(*trace, module, stop),
                [&](uint32_t rva, bool returnAddress) { return symbolizer.inlined((Frame)module << 32 | rva, returnAddress); }, stop);
            if (stop.stop_requested()) return;
            table = table->with(module, std::move(names));
            publishNames();
        }
    };

    resolve(modulesToSymbolize(*trace, {}));
    while (!stop.stop_requested())
    {
        uint32_t next = 0;
        {
            std::unique_lock lock(mutex);
            if (wanted.empty())
            {
                published.symbols.busy = false;
                published.symbols.activity.clear();
                ++version;
                lock.unlock();
                (*notify)();
                lock.lock();
            }
            changed.wait(lock, stop, [&] { return !wanted.empty(); });
            if (stop.stop_requested()) return;
            next = wanted.front();
            wanted.pop_front();
        }
        auto process = std::ranges::find(usage->processes, next, &ProcessUsage::process);
        if (process == usage->processes.end()) continue;
        const ProcessUsage* one[] = { &*process };
        std::vector<uint32_t> modules = modulesToSymbolize(*trace, one);
        modules.append_range(waitingModules(*trace, *process));
        resolve(modules);
    }
}

Document::Document(fs::path file, DocumentOptions options)
    : file_(std::move(file)), id_(nextId()), downloads_(options.allowDownload), state_(std::make_shared<State>(file_, std::move(options)))
{
    state_->start();
}

Document::~Document()
{
    state_->requestStop();
    // The background thread is the one that waits for the threads of the document.
    background::dispose([state = std::move(state_)] {});
}

bool Document::poll()
{
    if (state_->version == seenVersion_) return false;
    std::shared_ptr<const NameTable> previous = seen_.names;
    const bool wasReady = seen_.stage == LoadStage::Ready;
    {
        std::scoped_lock lock(state_->mutex);
        seen_ = state_->published;
        seenVersion_ = state_->version;
    }
    if (!wasReady && seen_.stage == LoadStage::Ready) readyAt_ = Clock::now();
    if (seen_.names != previous) namer_ = std::make_shared<PublishedNamer>(seen_.names);
    return true;
}

double Document::progress() const { return state_->progress; }

void Document::requestSymbols(uint32_t process)
{
    if (!requested_.insert(process).second) return;
    {
        std::scoped_lock lock(state_->mutex);
        auto& wanted = state_->wanted;
        std::erase(wanted, process);
        wanted.push_front(process);
        state_->published.symbols.busy = true;
        ++state_->version;
    }
    state_->changed.notify_all();
}

void Document::submit(std::stop_source cancel, WorkerPool::Work work)
{
    state_->workers.submit(std::move(cancel), std::move(work));
}

std::function<void()> Document::notifier() const
{
    return [notify = state_->notify] { (*notify)(); };
}

bool Document::settled() const
{
    if (state_->version != seenVersion_) return false;
    if (seen_.stage == LoadStage::Loading) return false;
    return !seen_.symbols.busy && state_->workers.idle();
}

bool Document::calculating() const { return !state_->workers.idle(); }
}
