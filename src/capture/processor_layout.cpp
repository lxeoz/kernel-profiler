#include "capture/processor_layout.h"

#include <windows.h>
#include <winternl.h>
#include <powrprof.h>
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <map>
#include <thread>

namespace kprof
{
namespace
{
constexpr size_t kLongestValue = 1000;      // readers cut longer values, and half a list would be wrong

// Adds the CPUs of a mask, by their number in the whole PC. False if one of them does not exist.
bool addCpus(const std::vector<uint32_t>& groups, const GROUP_AFFINITY& mask, std::vector<uint32_t>& cpus)
{
    if (mask.Group >= groups.size()) return false;
    uint32_t first = 0;
    for (WORD group = 0; group < mask.Group; ++group) first += groups[group];
    for (uint32_t bit = 0; bit < 64; ++bit)
    {
        if (!(mask.Mask >> bit & 1)) continue;
        if (bit >= groups[mask.Group]) return false;
        cpus.push_back(first + bit);
    }
    return true;
}

// The same for the masks at the end of a record. Windows 10 always has a single one, with a count of 0.
bool addCpus(const std::vector<uint32_t>& groups, std::span<const std::byte> record, size_t masks, WORD count, std::vector<uint32_t>& cpus)
{
    for (size_t i = 0; i < std::max<size_t>(count, 1); ++i)
    {
        GROUP_AFFINITY mask{};
        const size_t at = masks + i * sizeof(mask);
        if (at + sizeof(mask) > record.size()) return false;
        memcpy(&mask, record.data() + at, sizeof(mask));
        if (!addCpus(groups, mask, cpus)) return false;
    }
    return true;
}

// Copies the fixed part of a record, `length` bytes after the common header.
template <class Relation> bool readStart(std::span<const std::byte> record, size_t length, Relation& relation)
{
    constexpr size_t kStart = offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Processor);
    if (record.size() < kStart + length) return false;
    memcpy(&relation, record.data() + kStart, length);
    return true;
}

bool readGroups(std::span<const std::byte> record, std::vector<uint32_t>& groups)
{
    constexpr size_t kInfo = offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Group) + offsetof(GROUP_RELATIONSHIP, GroupInfo);
    GROUP_RELATIONSHIP relation{};
    if (!readStart(record, offsetof(GROUP_RELATIONSHIP, GroupInfo), relation)) return false;
    for (size_t i = 0; i < relation.ActiveGroupCount; ++i)
    {
        PROCESSOR_GROUP_INFO info{};
        if (kInfo + (i + 1) * sizeof(info) > record.size()) return false;
        memcpy(&info, record.data() + kInfo + i * sizeof(info), sizeof(info));
        // If the mask had gaps, the CPUs of the group could not be numbered in a row.
        const uint32_t count = info.ActiveProcessorCount;
        if (!count || count > 64 || (uint32_t)std::popcount(info.ActiveProcessorMask) != count || (uint32_t)std::bit_width(info.ActiveProcessorMask) != count) return false;
        groups.push_back(count);
    }
    return !groups.empty();
}

// "0-5,12"
std::string listText(const std::vector<uint32_t>& cpus)
{
    std::string text;
    for (size_t i = 0; i < cpus.size();)
    {
        size_t last = i;
        while (last + 1 < cpus.size() && cpus[last + 1] == cpus[last] + 1) ++last;
        text += (text.empty() ? "" : ",") + std::to_string(cpus[i]) + (last > i ? "-" + std::to_string(cpus[last]) : "");
        i = last + 1;
    }
    return text;
}

// "0-15:1 16-23:0"
std::string byValue(const std::vector<uint32_t>& values)
{
    std::map<uint32_t, std::vector<uint32_t>, std::greater<>> cpus;
    for (uint32_t cpu = 0; cpu < values.size(); ++cpu) cpus[values[cpu]].push_back(cpu);
    std::string text;
    for (const auto& [value, list] : cpus) text += (text.empty() ? "" : " ") + listText(list) + ":" + std::to_string(value);
    return text;
}

// The nominal speed of each CPU, which is the 100 % of the speeds in a capture. The registry has a single value for all of them, which
// is wrong for the slower cores of a hybrid processor.
std::vector<uint32_t> normalSpeeds(const std::vector<uint32_t>& groups)
{
    struct PowerInformation { ULONG number, maxMhz, currentMhz, mhzLimit, maxIdleState, currentIdleState; };
    size_t cpus = 0;
    for (uint32_t count : groups) cpus += count;
    std::vector<uint32_t> speeds;
    // Windows only answers for the group of the calling thread. A new thread does the rounds, so that this one stays in its group.
    std::jthread([&] {
        for (WORD group = 0; group < groups.size(); ++group)
        {
            GROUP_AFFINITY there{};
            there.Group = group;
            there.Mask = groups[group] == 64 ? ~0ull : (1ull << groups[group]) - 1;
            if (groups.size() > 1 && !SetThreadGroupAffinity(GetCurrentThread(), &there, nullptr)) return;
            std::vector<PowerInformation> answer(cpus);
            if (CallNtPowerInformation(ProcessorInformation, nullptr, 0, answer.data(), (ULONG)(answer.size() * sizeof(answer[0]))) < 0) return;
            const size_t told = (size_t)std::ranges::count_if(answer, [](const PowerInformation& cpu) { return cpu.maxMhz != 0; });
            if (told != groups[group]) return;                  // not the answer for this group
            for (size_t i = 0; i < told; ++i) speeds.push_back(answer[i].maxMhz);
        }
    }).join();
    return speeds.size() == cpus && !std::ranges::contains(speeds, 0u) ? speeds : std::vector<uint32_t>{};
}
}

std::optional<ProcessorLayout> readProcessorLayout(std::span<const std::byte> records)
{
    constexpr size_t kHeader = offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Processor);
    ProcessorLayout layout;
    std::vector<std::span<const std::byte>> cores, caches;
    while (!records.empty())
    {
        struct { LOGICAL_PROCESSOR_RELATIONSHIP kind; DWORD size; } header{};
        if (records.size() < kHeader) return std::nullopt;
        memcpy(&header, records.data(), sizeof(header));
        if (header.size < kHeader || header.size > records.size()) return std::nullopt;
        const auto record = records.first(header.size);
        records = records.subspan(header.size);
        if (header.kind == RelationProcessorCore) cores.push_back(record);
        else if (header.kind == RelationCache) caches.push_back(record);
        else if (header.kind == RelationGroup && (!layout.groups.empty() || !readGroups(record, layout.groups))) return std::nullopt;
    }
    size_t cpus = 0;
    for (uint32_t count : layout.groups) cpus += count;

    std::vector<bool> known(cpus);
    layout.kinds.resize(cpus);
    for (const auto& record : cores)
    {
        PROCESSOR_RELATIONSHIP relation{};
        std::vector<uint32_t> core;
        if (!readStart(record, offsetof(PROCESSOR_RELATIONSHIP, GroupMask), relation)
            || !addCpus(layout.groups, record, kHeader + offsetof(PROCESSOR_RELATIONSHIP, GroupMask), relation.GroupCount, core)) return std::nullopt;
        for (uint32_t cpu : core)
        {
            if (known[cpu]) return std::nullopt;
            known[cpu] = true;
            layout.kinds[cpu] = relation.EfficiencyClass;
        }
        layout.cores.push_back(std::move(core));
    }
    if (!cpus || std::ranges::contains(known, false)) return std::nullopt;

    std::ranges::fill(known, false);
    for (const auto& record : caches)
    {
        CACHE_RELATIONSHIP relation{};
        constexpr size_t kMasks = offsetof(CACHE_RELATIONSHIP, GroupMask);
        if (!readStart(record, kMasks, relation)) return std::nullopt;
        if (relation.Level != 3) continue;
        ProcessorLayout::Cache cache{ .bytes = relation.CacheSize };
        if (!addCpus(layout.groups, record, kHeader + kMasks, relation.GroupCount, cache.cpus)) return std::nullopt;
        for (uint32_t cpu : cache.cpus)
        {
            if (known[cpu]) return std::nullopt;
            known[cpu] = true;
        }
        if (!cache.cpus.empty()) layout.caches.push_back(std::move(cache));
    }
    return layout;
}

std::optional<ProcessorLayout> queryProcessorLayout()
{
    DWORD size = 0;
    GetLogicalProcessorInformationEx(RelationAll, nullptr, &size);
    std::vector<std::byte> buffer(size);
    if (!size || !GetLogicalProcessorInformationEx(RelationAll, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data()), &size)) return std::nullopt;
    auto layout = readProcessorLayout(std::span(buffer).first(size));
    if (layout) layout->mhz = normalSpeeds(layout->groups);
    return layout;
}

void describe(const ProcessorLayout& layout, Environment& environment)
{
    auto add = [&](const char* key, std::string value) { if (!value.empty() && value.size() <= kLongestValue) environment.emplace_back(key, std::move(value)); };
    // "0+1 2+3": the CPUs that share a core. "none" if each one has its own.
    std::string shared, groups, caches;
    for (const std::vector<uint32_t>& core : layout.cores)
    {
        if (core.size() < 2) continue;
        for (size_t i = 0; i < core.size(); ++i) shared += (i ? "+" : shared.empty() ? "" : " ") + std::to_string(core[i]);
    }
    for (uint32_t count : layout.groups) groups += (groups.empty() ? "" : " ") + std::to_string(count);
    for (const ProcessorLayout::Cache& cache : layout.caches) caches += (caches.empty() ? "" : " ") + listText(cache.cpus) + ":" + std::to_string(cache.bytes >> 10);
    add("shared_cores", shared.empty() ? "none" : shared);
    add("cpu_groups", groups);
    add("cpu_kinds", byValue(layout.kinds));
    add("cpu_caches", caches);
    add("cpu_speeds", byValue(layout.mhz));
}
}
