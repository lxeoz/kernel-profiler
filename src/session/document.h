#pragma once
#include "analysis/cpu_usage.h"
#include "analysis/program_choice.h"
#include "base/error.h"
#include "session/background.h"
#include "session/code_loader.h"
#include "session/name_table.h"
#include "trace/trace_loader.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace kprof
{
using TraceLoader = std::function<Result<Trace>(const std::filesystem::path&, const LoadOptions&)>;

// Where the names of functions come from.
struct NamingOptions
{
    std::filesystem::path symbolCache;          // empty = the one shared by the whole program
    bool allowDownload = true;
    std::wstring symbolPath;                    // more folders with PDBs, separated by semicolons
};

struct DocumentOptions
{
    std::filesystem::path symbolCache;          // empty = the one shared by the whole program
    bool allowDownload = true;
    std::wstring symbolPath;                    // more folders with PDBs, separated by semicolons
    unsigned workers = 2;
    // Called when there is something new to collect with poll(). It can be called from any thread, so it
    // must do no more than notify the interface thread.
    std::function<void()> onChange;
    TraceLoader loader;                         // empty = loadTrace; tests use their own
};

enum class LoadStage : uint8_t { Loading, Ready, Failed };

struct SymbolStatus
{
    bool busy = false;
    uint32_t resolved = 0, total = 0;           // modules
    std::string activity;                       // what it is doing, for the status bar
    std::vector<std::string> notes;             // what could not be resolved and why
};

// What an analysis receives. It owns the trace and the names, so it stays valid even if the document
// is closed meanwhile.
struct AnalysisContext
{
    std::shared_ptr<const Trace> traceOwner;
    std::shared_ptr<const CpuUsage> usageOwner;
    std::shared_ptr<PublishedNamer> namerOwner;
    std::shared_ptr<CodeLoader> codeOwner;
    std::shared_ptr<const ProgramChoice> programsOwner;

    const Trace& trace() const { return *traceOwner; }
    const CpuUsage& usage() const { return *usageOwner; }
    const ProgramChoice& programs() const { return *programsOwner; }
    FrameNamer& names() const { return *namerOwner; }
    CodeLoader& code() const { return *codeOwner; }     // slow: it reads files
};

// An open capture. It loads, symbolizes and analyzes on its own threads, and no method waits for them,
// not even the destructor. All methods belong to the interface thread, and what they return does not
// change between two calls to poll().
class Document
{
public:
    explicit Document(std::filesystem::path file, DocumentOptions options = {});
    ~Document();
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    bool poll();                                // collects what was published; returns whether there was anything

    uint64_t id() const { return id_; }         // unique in the process
    const std::filesystem::path& file() const { return file_; }
    LoadStage stage() const { return seen_.stage; }
    double progress() const;                    // 0 to 1; negative if unknown
    const std::string& error() const { return seen_.error; }

    // Only with stage() == Ready.
    const Trace& trace() const { return *seen_.trace; }
    const CpuUsage& usage() const { return *seen_.usage; }
    const ProgramChoice& programs() const { return *seen_.programs; }
    FrameNamer& names() const { return *namer_; }       // valid until the next poll()
    uint64_t namesRevision() const { return seen_.namesRevision; }
    AnalysisContext context() const { return { seen_.trace, seen_.usage, namer_, seen_.code, seen_.programs }; }

    const SymbolStatus& symbols() const { return seen_.symbols; }
    bool downloadsSymbols() const { return downloads_; }        // DocumentOptions::allowDownload
    std::chrono::steady_clock::time_point readyAt() const { return readyAt_; }
    // Puts a process (index in Trace::processes) first in the queue for names. Repeating it costs nothing.
    void requestSymbols(uint32_t process);

    // The program that the views and the report are about, if the user chose one instead of the game that was found.
    // It is kept here so that all of them use the same one, including the views that are closed.
    struct ProgramPick
    {
        uint32_t process = 0;                   // index in Trace::processes
        uint64_t swapChain = 0;
        bool operator==(const ProgramPick&) const = default;
    };
    const std::optional<ProgramPick>& pickedProgram() const { return picked_; }
    void pickProgram(std::optional<ProgramPick> program) { picked_ = program; }

    // For Query. The notifier may be called even when the document no longer exists.
    void submit(std::stop_source cancel, WorkerPool::Work work);
    std::function<void()> notifier() const;
    bool settled() const;                       // nothing left in progress
    bool calculating() const;                   // something that the views asked for is in progress; names do not count

    // Waits for the threads of documents already closed.
    static void waitForClosed() { background::waitForDisposals(); }

private:
    struct Published
    {
        LoadStage stage = LoadStage::Loading;
        std::string error;
        std::shared_ptr<const Trace> trace;
        std::shared_ptr<const CpuUsage> usage;
        std::shared_ptr<const ProgramChoice> programs;
        std::shared_ptr<const NameTable> names;
        std::shared_ptr<CodeLoader> code;
        uint64_t namesRevision = 0;
        SymbolStatus symbols;
    };
    struct State;

    std::filesystem::path file_;
    uint64_t id_;
    bool downloads_;
    std::chrono::steady_clock::time_point readyAt_;     // when poll() collected the trace
    std::shared_ptr<State> state_;              // shared so that it can be destroyed in the background
    Published seen_;
    uint64_t seenVersion_ = 0;
    std::shared_ptr<PublishedNamer> namer_;
    std::optional<ProgramPick> picked_;
    std::unordered_set<uint32_t> requested_;    // processes already asked for with requestSymbols
};
}
