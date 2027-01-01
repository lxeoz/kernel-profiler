#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace kprof
{
// Paths of files. Disk operations name their file by the address of a kernel structure, which Windows
// reuses. The path of an address arrives when the file is opened (valid from then on), and when it is
// deleted or the recording ends (valid until then).
//
// The list at the end has every open file of the PC, some fifty thousand: only the wanted ones are kept.
class FileNames
{
public:
    void want(uint64_t key) { if (key) wanted_.insert(key); }
    void onName(uint64_t key, std::wstring path, int64_t time, bool leaving);
    uint32_t add(std::wstring path);            // index in paths, or kNoIndex if it is empty
    // Index in paths, or kNoIndex if no name covers that moment. Call it after every onName; those can
    // come in any order.
    uint32_t find(uint64_t key, int64_t time);
    bool any() const { return any_; }           // names were recorded, even if none was wanted

    std::vector<std::wstring> paths;

    // Uses the environment entries like "drive_C" = "\\Device\\HarddiskVolume3" to give paths their
    // drive letter, and removes them from the list: nothing else needs them.
    void useDrives(std::vector<std::pair<std::string, std::string>>& environment);

private:
    struct Name { int64_t time; bool leaving; uint32_t path; };

    std::unordered_set<uint64_t> wanted_;
    std::unordered_map<uint64_t, std::vector<Name>> names_;     // each list is sorted by time in find()
    std::unordered_map<std::wstring, uint32_t> pathIds_;
    std::vector<std::pair<std::wstring, std::wstring>> drives_;     // device and letter
    bool any_ = false, sorted_ = true;
};
}
