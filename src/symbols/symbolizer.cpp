#include "symbols/symbolizer.h"
#include "base/data_folder.h"
#include "base/text.h"
#include "symbols/device_paths.h"
#include "symbols/file_version.h"
#include "symbols/local_path.h"
#include "symbols/module_symbols.h"
#include "symbols/signature.h"
#include "symbols/symbol_cache.h"
#include "symbols/symbol_server.h"

#include <windows.h>
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace fs = std::filesystem;

namespace kprof
{
namespace
{
// Only one Symbolizer downloads at a time. Two traces from the same PC need the same PDBs: the second one
// waits and then finds them in the cache.
class DownloadTurn
{
public:
    explicit DownloadTurn(std::stop_token stop)
    {
        std::unique_lock lock(mutex_);
        owned_ = free_.wait(lock, stop, [] { return !busy_; });
        if (owned_) busy_ = true;
    }
    ~DownloadTurn()
    {
        if (!owned_) return;
        std::scoped_lock lock(mutex_);
        busy_ = false;
        free_.notify_one();
    }
    DownloadTurn(const DownloadTurn&) = delete;
    DownloadTurn& operator=(const DownloadTurn&) = delete;
    explicit operator bool() const { return owned_; }
private:
    static inline std::mutex mutex_;
    static inline std::condition_variable_any free_;
    static inline bool busy_ = false;
    bool owned_ = false;
};

// Microsoft's server is only asked about Microsoft binaries, so the names of other programs never leave
// the PC. The signature is not enough, because Microsoft also signs the drivers of other companies. It is
// checked last because it is slow for large files.
bool isMicrosoftBinary(const fs::path& path) { return claimsToBeMicrosofts(path) && signedByMicrosoft(path); }

// The folder where the linker left the PDB, which usually still exists for the user's own programs. Only
// on a local disk, because whoever built the binary chose the path.
std::optional<std::wstring> linkerPdbFolder(const std::string& pdbPath)
{
    std::wstring folder = fs::path(widen(pdbPath)).parent_path().wstring();
    return isLocalDiskPath(folder) ? std::optional(folder) : std::nullopt;
}

// The search path of DbgHelp. Folders with ';' or '*' are left out, because they could add a symbol server
// ("srv*https://...").
class SearchPath
{
public:
    void add(const std::wstring& folder)
    {
        if (folder.empty() || folder.find_first_of(L";*") != std::wstring::npos) return;
        if (!text_.empty()) text_ += L';';
        text_ += folder;
    }
    const std::wstring& text() const { return text_; }
private:
    std::wstring text_;
};
}

struct Symbolizer::State
{
    const Trace& trace;
    SymbolOptions options;
    DevicePaths paths = DevicePaths::fromSystem();
    std::string startError;
    DbgHelpSession session;
    std::unordered_map<uint32_t, std::unique_ptr<ModuleSymbols>> entries;       // nullptr if the recorded binary is not on this PC
    std::unordered_map<Frame, std::string> names;
    std::unordered_map<Frame, std::vector<std::string>> inlined[2];             // [0] of samples, [1] of return addresses
    std::unordered_map<uint64_t, std::vector<std::string>> packedLists;         // by module and index into PackedNames::lists
    std::unordered_map<uint32_t, std::vector<Frame>> early;     // names that were asked for before their module was loaded

    State(const Trace& t, SymbolOptions o) : trace(t), options(std::move(o)), session(options.cacheDir, startError)
    {
        if (!startError.empty()) report(startError);
    }

    void report(const std::string& message) const { if (options.onProgress) options.onProgress(message); }

    std::string fileName(uint32_t module) const { return narrow(fileNameOf(trace.modules[module].path)); }
    std::unique_ptr<ModuleSymbols> openBinary(uint32_t index) const;
    // The PDB to download; empty if it is not needed or its name is not valid.
    std::optional<PdbRequest> missingPdb(const ModuleSymbols& module) const;
    void download(const std::vector<uint32_t>& modules, std::stop_token stop) const;
    void loadPdb(ModuleSymbols& module);
    std::string describe(Frame frame) const;
    std::span<const std::string> packedInlined(Frame frame, bool returnAddress);
    const PackedNames* packedOf(uint32_t module) const
    {
        auto found = trace.packedNames.find(module);
        return found == trace.packedNames.end() ? nullptr : &found->second;
    }
    ModuleSymbols* moduleOf(Frame frame) const
    {
        auto found = entries.find(frameModule(frame));
        return found == entries.end() ? nullptr : found->second.get();
    }
};

// The file may have been updated after the recording: only exactly the same binary is accepted.
std::unique_ptr<ModuleSymbols> Symbolizer::State::openBinary(uint32_t index) const
{
    if (options.onlyPacked) return nullptr;
    const Module& module = trace.modules[index];
    auto path = paths.toDos(module.path);
    if (!path) return nullptr;
    auto image = PeImage::read(*path);
    if (!image || image->sizeOfImage != module.size) return nullptr;
    // With date 0, the event did not have it: only the size can be compared.
    if (module.timeDateStamp && image->timeDateStamp != module.timeDateStamp) return nullptr;
    return std::make_unique<ModuleSymbols>(index, fileName(index), std::move(*path), std::move(*image), packedOf(index));
}

std::optional<PdbRequest> Symbolizer::State::missingPdb(const ModuleSymbols& module) const
{
    const std::string name = module.image().pdbName(), &id = module.image().pdbId;
    auto target = cachedPdbPath(options.cacheDir, name, id);
    if (!target || isCompletePdb(*target)) return {};
    for (const fs::path& folder : options.folders)
        if (isCompletePdb(*cachedPdbPath(folder, name, id))) return {};
    return PdbRequest{ name, id, *target };
}

void Symbolizer::State::download(const std::vector<uint32_t>& modules, std::stop_token stop) const
{
    if (modules.empty()) return;
    DownloadTurn turn(stop);
    if (!turn) return;

    std::vector<PdbRequest> missing;
    std::unordered_set<std::wstring> queued;
    for (uint32_t index : modules)
    {
        // Check again: it may have been downloaded while waiting for the turn.
        auto pdb = missingPdb(*entries.at(index));
        if (pdb && queued.insert(pdb->target.wstring()).second) missing.push_back(std::move(*pdb));
    }
    if (missing.empty()) return;

    report("Downloading " + std::to_string(missing.size()) + (missing.size() == 1 ? " PDB" : " PDBs") + " from Microsoft...");
    DownloadReport result = downloadPdbs(missing, stop);
    if (stop.stop_requested()) return;
    if (size_t absent = result.failed + result.notPublished)
        report("PDBs that could not be downloaded: " + std::to_string(absent) + ". Their functions will appear as sub_XXXX."
            + (result.firstError.empty() ? "" : " Reason: " + result.firstError));
}

void Symbolizer::State::loadPdb(ModuleSymbols& module)
{
    const std::string name = module.image().pdbName(), &id = module.image().pdbId;
    SearchPath search;
    if (auto cached = cachedPdbPath(options.cacheDir, name, id)) search.add(cached->parent_path().wstring());
    for (const fs::path& folder : options.folders)
    {
        if (auto stored = cachedPdbPath(folder, name, id)) search.add(stored->parent_path().wstring());
        search.add(folder.wstring());
    }
    search.add(module.file().parent_path().wstring());
    if (auto folder = linkerPdbFolder(module.image().pdbPath)) search.add(*folder);
    module.loadPdb(session, search.text());
}

std::string Symbolizer::State::describe(Frame frame) const
{
    uint32_t module = frameModule(frame), rva = frameRva(frame);
    if (isManaged(frame) && rva - kFirstManaged < trace.managedFunctions.size()) return trace.managedFunctions[rva - kFirstManaged];
    if (module == kNoModule) return rva == 1 ? "?!kernel, no module" : "?!dynamic code (JIT)";
    if (module >= trace.modules.size()) return "?!unknown module";

    const std::string out = fileName(module) + "!";
    if (!entries.contains(module)) return out + "(symbols not loaded)";
    // Without a name, the address is not shown: each address would be a row of its own, and none of them
    // would look important.
    const ModuleSymbols* symbols = moduleOf(frame);
    std::string name;
    if (symbols) name = symbols->functionAt(rva).name;
    else
    {
        const PackedNames* packed = packedOf(module);
        const PackedNames::Function* function = packed ? packed->functionAt(rva) : nullptr;
        if (!function) return out + "(binary changed or missing)";
        name = packed->nameOf(*function);
    }
    return out + (name.empty() ? "(no symbols)" : name);
}

std::span<const std::string> Symbolizer::State::packedInlined(Frame frame, bool returnAddress)
{
    const PackedNames* packed = packedOf(frameModule(frame));
    const auto list = packed ? packed->inlinedAt(frameRva(frame), returnAddress) : std::nullopt;
    if (!list) return {};
    // Many addresses share the same list.
    auto [it, added] = packedLists.try_emplace((uint64_t)frameModule(frame) << 32 | *list);
    if (added)
    {
        const std::string module = fileName(frameModule(frame)) + "!";
        for (uint32_t text : packed->lists[*list]) it->second.push_back(module + packed->texts[text]);
    }
    return it->second;
}

Symbolizer::Symbolizer(const Trace& trace, SymbolOptions options)
    : state_(std::make_unique<State>(trace, std::move(options)))
{
}

Symbolizer::~Symbolizer() = default;

void Symbolizer::load(const std::unordered_set<uint32_t>& modules)
{
    load(std::vector<uint32_t>(modules.begin(), modules.end()), {}, {});
}

void Symbolizer::load(std::span<const uint32_t> modules, const std::function<void(uint32_t)>& onReady, std::stop_token stop)
{
    State& s = *state_;
    // The cache must not be emptied between the download of a PDB and its opening.
    const SymbolCacheInUse keeping;
    auto finish = [&](uint32_t index) {
        // Whoever asked for a name before its module was loaded has a reference to it: update the text in
        // place.
        if (auto early = s.early.extract(index))
            for (Frame frame : early.mapped()) s.names.at(frame) = s.describe(frame);
        if (onReady) onReady(index);
    };
    bool fromCapture = false;
    auto loadPdb = [&](uint32_t index) {
        s.loadPdb(*s.entries.at(index));
        fromCapture |= !s.entries.at(index)->hasPdb() && s.packedOf(index);
        finish(index);
    };

    std::vector<uint32_t> waiting;
    std::vector<std::string> rejected;
    for (uint32_t index : modules)
    {
        if (stop.stop_requested()) return;
        if (index >= s.trace.modules.size() || s.entries.contains(index)) continue;
        const auto& module = s.entries[index] = s.openBinary(index);
        if (!module)
        {
            if (s.packedOf(index)) fromCapture = true;
            else rejected.push_back(s.fileName(index));
            finish(index);
        }
        else if (s.options.allowDownload && s.missingPdb(*module) && isMicrosoftBinary(module->file())) waiting.push_back(index);
        else loadPdb(index);
    }
    if (!rejected.empty())
    {
        std::ranges::sort(rejected);
        std::string list;
        for (const auto& name : rejected) list += (list.empty() ? "" : ", ") + name;
        s.report("No function names, because the file changed since the recording or is gone: " + list);
    }

    s.download(waiting, stop);
    for (uint32_t index : waiting)
    {
        if (stop.stop_requested()) return;
        loadPdb(index);
    }
    if (fromCapture) s.report("This capture brings the names of its functions. They are used for the files whose symbols are not on this PC.");
}

const std::string& Symbolizer::name(Frame frame)
{
    auto [it, added] = state_->names.try_emplace(frame);
    if (added)
    {
        it->second = state_->describe(frame);
        uint32_t module = frameModule(frame);
        if (module < state_->trace.modules.size() && !state_->entries.contains(module)) state_->early[module].push_back(frame);
    }
    return it->second;
}

std::span<const std::string> Symbolizer::inlined(Frame frame, bool returnAddress)
{
    if (!hasInlined(frameModule(frame))) return {};
    const ModuleSymbols* symbols = state_->moduleOf(frame);
    if (!symbols || !symbols->hasPdb()) return state_->packedInlined(frame, returnAddress);
    auto [it, added] = state_->inlined[returnAddress].try_emplace(frame);
    if (added)
    {
        const std::string module = state_->fileName(frameModule(frame)) + "!";
        for (std::string& function : symbols->inlinedAt(frameRva(frame), returnAddress)) it->second.push_back(module + function);
    }
    return it->second;
}

NameSource Symbolizer::sourceOf(uint32_t module)
{
    const auto entry = state_->entries.find(module);
    if (entry == state_->entries.end()) return NameSource::Pending;
    const PackedNames* packed = state_->packedOf(module);
    if ((entry->second && entry->second->hasPdb()) || (packed && packed->fromSymbols())) return NameSource::Symbols;
    return entry->second ? NameSource::Exports : NameSource::NoFile;
}

bool Symbolizer::hasInlined(uint32_t module) const
{
    const ModuleSymbols* symbols = state_->moduleOf((Frame)module << 32);
    if (symbols && symbols->hasPdb()) return symbols->hasLines();
    const PackedNames* packed = state_->packedOf(module);
    return packed && state_->entries.contains(module) && packed->hasInlined();
}

std::optional<PackedNames> Symbolizer::pack(uint32_t module, const AddressesToName& addresses, std::stop_token stop) const
{
    const ModuleSymbols* symbols = state_->moduleOf((Frame)module << 32);
    return symbols ? std::optional(packNames(*symbols, addresses, stop)) : std::nullopt;
}

Frame Symbolizer::functionStart(Frame inside)
{
    load({ frameModule(inside) });
    const ModuleSymbols* module = state_->moduleOf(inside);
    const Frame base = (Frame)frameModule(inside) << 32;
    if (module) return base | module->functionAt(frameRva(inside)).start;
    const PackedNames* packed = state_->packedOf(frameModule(inside));
    const PackedNames::Function* function = packed ? packed->functionAt(frameRva(inside)) : nullptr;
    return function ? base | function->start : inside;
}

std::optional<Frame> Symbolizer::findFunction(std::string_view name)
{
    const size_t at = name.find('!');
    if (at == std::string_view::npos) return {};
    const std::string module(name.substr(0, at)), function(name.substr(at + 1));
    for (uint32_t i = 0; i < state_->trace.modules.size(); ++i)
    {
        if (!equalsNoCase(state_->fileName(i), module)) continue;
        load({ i });
        const ModuleSymbols* symbols = state_->moduleOf((Frame)i << 32);
        const PackedNames* packed = state_->packedOf(i);
        if (auto rva = symbols ? symbols->find(function) : packed ? packed->startOf(function) : std::nullopt) return (Frame)i << 32 | *rva;
    }
    return {};
}

std::shared_ptr<const FunctionCode> Symbolizer::code(Frame inside, std::string& error, std::stop_token stop)
{
    const uint32_t module = frameModule(inside);
    if (module >= state_->trace.modules.size())
    {
        error = "This code belongs to no file: it was generated while running, or its module was not recorded.";
        return nullptr;
    }
    load({ module });
    const ModuleSymbols* symbols = state_->moduleOf(inside);
    if (!symbols)
    {
        error = state_->packedOf(module) ? "This capture brings the names of the functions of " + state_->fileName(module) + ", but not its instructions: they can only be shown on a PC with the very same file."
            : state_->fileName(module) + " changed since the recording or is gone, so its code cannot be shown.";
        return nullptr;
    }
    // An import can write the name of the module with other upper and lower case letters.
    auto proper = [&](const std::string& name) {
        for (uint32_t i = 0; i < state_->trace.modules.size(); ++i)
            if (std::string file = state_->fileName(i); equalsNoCase(file, name)) return file;
        return name;
    };
    return symbols->code(frameRva(inside), proper, error, stop);
}

std::filesystem::path defaultSymbolCache() { return dataFolder() / L"symbols"; }
}
