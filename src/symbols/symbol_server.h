#pragma once
#include <cstddef>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// Downloads PDBs from the public symbol server of Microsoft and says where they go in the cache.
namespace kprof
{
struct PdbRequest
{
    std::string name, id;
    std::filesystem::path target;
};

struct DownloadReport
{
    size_t downloaded = 0;
    size_t notPublished = 0;    // the server answered that it does not have it
    size_t failed = 0;
    std::string firstError;     // cause of the first failure
};

// Location of a PDB in the cache: <cache>/<name>/<id>/<name>. The name and the id come from an
// untrusted executable, so they are never used in a path or a URL without this check. Empty if they are not valid.
std::optional<std::filesystem::path> cachedPdbPath(const std::filesystem::path& cacheDir, const std::string& name, const std::string& id);

// Whether a PDB of the cache can have that name and that id.
bool isCachedPdbName(const std::string& name, const std::string& id);
// Added to the name of a PDB while it is being downloaded.
constexpr wchar_t kPartExtension[] = L".part";

// False if the file does not exist, is not a PDB or is incomplete.
bool isCompletePdb(const std::filesystem::path& file);

// Downloads in parallel and over HTTPS only. Each PDB appears complete at its destination or not at
// all. Returns right away when a stop is requested.
DownloadReport downloadPdbs(const std::vector<PdbRequest>& requests, std::stop_token stop = {});
}
