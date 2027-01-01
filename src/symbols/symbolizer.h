#pragma once
#include "model/code.h"
#include "model/frame_namer.h"
#include "symbols/name_pack.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace kprof
{
struct SymbolOptions
{
    std::filesystem::path cacheDir;
    bool allowDownload = true;
    std::function<void(const std::string&)> onProgress;  // messages for the interface; optional
    std::vector<std::filesystem::path> folders;          // more folders with PDBs, loose or as a symbol server stores them
    bool onlyPacked = false;                             // use no file of this PC, as if the capture came from another one
};

// The folder that the whole program uses, in the user's local data folder.
std::filesystem::path defaultSymbolCache();

// Gives the names of the functions. The PDBs of Microsoft binaries are downloaded from its public server.
// Those of other binaries are only looked for on this PC and, if they are not there, the names come from
// the capture (Trace::packedNames). There can be several instances on different threads, but each one must
// be used from a single thread at a time. The Trace must outlive it.
class Symbolizer final : public FrameNamer, public CodeProvider
{
public:
    Symbolizer(const Trace& trace, SymbolOptions options);
    ~Symbolizer() override;

    void load(const std::unordered_set<uint32_t>& modules);  // indices into Trace::modules
    // Same, but calls onReady as soon as the names of each module are final. The modules that need no
    // download go first, in the given order. After a stop, unfinished modules are not retried.
    void load(std::span<const uint32_t> modules, const std::function<void(uint32_t)>& onReady, std::stop_token stop);
    const std::string& name(Frame frame) override;
    std::span<const std::string> inlined(Frame frame, bool returnAddress) override;
    NameSource sourceOf(uint32_t module) override;
    bool hasInlined(uint32_t module) const;                 // whether the inlined functions of the module are known
    // The names to send with the capture. Empty if the module is not loaded or its file is not on this PC.
    std::optional<PackedNames> pack(uint32_t module, const AddressesToName& addresses, std::stop_token stop) const;

    // These load the module they need.
    Frame functionStart(Frame inside) override;
    std::optional<Frame> findFunction(std::string_view name) override;
    std::shared_ptr<const FunctionCode> code(Frame inside, std::string& error, std::stop_token stop) override;

private:
    struct State;
    std::unique_ptr<State> state_;
};
}
