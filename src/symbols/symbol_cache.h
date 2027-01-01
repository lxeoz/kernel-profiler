#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>

// Measures and empties the folder with the PDBs downloaded from Microsoft. It only counts or deletes what this program put
// there, which is <name>/<identifier>/<name>, and never follows a link.
namespace kprof
{
struct SymbolCacheUse
{
    uint64_t bytes = 0;
    uint32_t files = 0;
};
SymbolCacheUse measureSymbolCache(const std::filesystem::path& cacheDir, std::stop_token stop = {});

struct EmptiedSymbolCache
{
    SymbolCacheUse freed, kept;         // kept: those that some program has open
};
// Does nothing and returns an empty value while this process is loading symbols, because it may be about to open a PDB that
// it has just downloaded.
std::optional<EmptiedSymbolCache> emptySymbolCache(const std::filesystem::path& cacheDir);

// Exists while symbols are being loaded. There can be several at once.
class SymbolCacheInUse
{
public:
    SymbolCacheInUse();
    ~SymbolCacheInUse();
    SymbolCacheInUse(const SymbolCacheInUse&) = delete;
    SymbolCacheInUse& operator=(const SymbolCacheInUse&) = delete;
};
}
