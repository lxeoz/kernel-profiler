#include "trace/file_names.h"
#include "base/text.h"
#include "model/schedule.h"

#include <algorithm>

namespace kprof
{
uint32_t FileNames::add(std::wstring path)
{
    if (path.empty()) return kNoIndex;
    for (const auto& [device, letter] : drives_)
        if (path.size() > device.size() && path[device.size()] == L'\\' && startsWithNoCase(path, device))
        {
            path.replace(0, device.size(), letter);
            break;
        }
    auto [id, added] = pathIds_.try_emplace(std::move(path), (uint32_t)paths.size());
    if (added) paths.push_back(id->first);
    return id->second;
}

void FileNames::onName(uint64_t key, std::wstring path, int64_t time, bool leaving)
{
    any_ = true;
    if (path.empty() || !wanted_.contains(key)) return;
    names_[key].push_back({ time, leaving, add(std::move(path)) });
    sorted_ = false;
}

void FileNames::useDrives(std::vector<std::pair<std::string, std::string>>& environment)
{
    constexpr std::string_view kDrive = "drive_";
    std::erase_if(environment, [&](const auto& entry)
    {
        const auto& [key, device] = entry;
        if (key.size() != kDrive.size() + 1 || !key.starts_with(kDrive) || device.empty()) return false;
        drives_.push_back({ widen(device), widen(key.substr(kDrive.size()) + ":") });
        return true;
    });
}

uint32_t FileNames::find(uint64_t key, int64_t time)
{
    if (!std::exchange(sorted_, true))
        for (auto& [address, names] : names_) std::ranges::stable_sort(names, {}, &Name::time);
    auto known = names_.find(key);
    if (known == names_.end()) return kNoIndex;
    const std::vector<Name>& names = known->second;

    // A name from an opening holds until the next event of that address; one from a closing, back to the previous event.
    auto next = std::ranges::upper_bound(names, time, {}, &Name::time);
    if (next != names.begin() && !std::prev(next)->leaving) return std::prev(next)->path;
    if (next != names.end() && next->leaving) return next->path;
    // The operation may have the same timestamp as the closing of its file.
    if (next != names.begin() && std::prev(next)->time == time) return std::prev(next)->path;
    return kNoIndex;
}
}
