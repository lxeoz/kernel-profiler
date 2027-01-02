#include "analysis/cpu_layout.h"
#include "analysis/frame_path.h"
#include "analysis/system_notes.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <set>

namespace kprof
{
namespace
{
std::set<uint8_t> kindsOf(const Trace& trace) { return { trace.pc.processor.kinds.begin(), trace.pc.processor.kinds.end() }; }

std::string kindText(const std::set<uint8_t>& kinds, uint8_t kind)
{
    if (kinds.size() > 3) return std::format("core of class {}", kind);
    if (kind == *kinds.rbegin()) return "performance core";
    return kinds.size() == 3 && kind == *kinds.begin() ? "low-power efficiency core" : "efficiency core";
}

std::string kindsText(const std::set<uint8_t>& kinds, uint8_t kind)
{
    if (kinds.size() > 3) return std::format("cores of class {}", kind);
    if (kind == *kinds.rbegin()) return "performance cores";
    return kinds.size() == 3 && kind == *kinds.begin() ? "low-power efficiency cores" : "efficiency cores";
}

// "CPUs 0-5, 12-17"
std::string cpusText(const std::vector<uint32_t>& cpus) { return (cpus.size() == 1 ? "CPU " : "CPUs ") + cpuListText(cpus); }

bool sizesDiffer(const Processor& processor)
{
    return std::ranges::any_of(processor.caches, [&](const Processor::Cache& cache) { return cache.bytes != processor.caches[0].bytes; });
}

uint32_t recordedMhz(const Trace& trace)
{
    constexpr uint32_t kMost = 100'000;     // more is not a clock speed
    uint32_t mhz = 0;
    if (const std::string* value = trace.setting("cpu_mhz")) std::from_chars(value->data(), value->data() + value->size(), mhz);
    return mhz < kMost ? mhz : 0;
}

// Whether it is the same kind of core as CPU 0. If the kinds were not recorded, having two logical CPUs or one per core tells them apart.
bool likeTheFirst(const Trace& trace, uint32_t cpu)
{
    const std::vector<uint8_t>& kinds = trace.pc.processor.kinds;
    if (cpu < kinds.size()) return kinds[cpu] == kinds[0];
    const auto siblings = coreSiblings(trace);
    return cpu >= siblings.size() || siblings[cpu].empty() == siblings[0].empty();
}
}

std::string cpuListText(const std::vector<uint32_t>& cpus)
{
    std::string text;
    for (size_t i = 0; i < cpus.size();)
    {
        size_t last = i;
        while (last + 1 < cpus.size() && cpus[last + 1] == cpus[last] + 1) ++last;
        text += (text.empty() ? "" : ", ") + (last > i ? std::format("{}-{}", cpus[i], cpus[last]) : std::to_string(cpus[i]));
        i = last + 1;
    }
    return text;
}

bool severalCoreKinds(const Trace& trace) { return kindsOf(trace).size() > 1; }
bool severalCaches(const Trace& trace) { return trace.pc.processor.caches.size() > 1; }

std::string coreKindText(const Trace& trace, uint32_t cpu)
{
    const std::set<uint8_t> kinds = kindsOf(trace);
    return kinds.size() > 1 && cpu < trace.pc.processor.kinds.size() ? kindText(kinds, trace.pc.processor.kinds[cpu]) : "";
}

std::string cacheName(const Trace& trace, uint32_t cpu)
{
    const Processor& processor = trace.pc.processor;
    if (!severalCaches(trace) || cpu >= processor.cacheOf.size() || processor.cacheOf[cpu] >= processor.caches.size()) return "";
    const uint32_t cache = processor.cacheOf[cpu];
    return sizesDiffer(processor) ? std::format("L3 cache {} ({})", cache + 1, sizeText(processor.caches[cache].bytes)) : std::format("L3 cache {}", cache + 1);
}

std::string cpuText(const Trace& trace, uint32_t cpu)
{
    const std::string kind = coreKindText(trace, cpu), cache = cacheName(trace, cpu);
    return kind.empty() || cache.empty() ? kind + cache : kind + ", " + cache;
}

CpuLabel cpuLabel(const Trace& trace, uint32_t cpu)
{
    std::string name = std::format("CPU {}", cpu), kind = coreKindText(trace, cpu);
    if (kind == "low-power efficiency core") kind = "low-power";
    else if (kind.ends_with(" core")) kind.resize(kind.size() - 5);
    else if (kind.starts_with("core of ")) kind.erase(0, 8);
    if (cacheName(trace, cpu).empty()) return { name, kind };
    const uint32_t cache = trace.pc.processor.cacheOf[cpu] + 1;
    return kind.empty() ? CpuLabel{ name, std::format("L3 cache {}", cache) } : CpuLabel{ name + ", " + kind, std::format("L3 {}", cache) };
}

std::string coreKindsText(const Trace& trace)
{
    const std::set<uint8_t> kinds = kindsOf(trace);
    if (kinds.size() < 2) return "";
    std::map<uint8_t, std::vector<uint32_t>, std::greater<>> cpus;
    for (uint32_t cpu = 0; cpu < trace.pc.processor.kinds.size(); ++cpu) cpus[trace.pc.processor.kinds[cpu]].push_back(cpu);
    std::string text;
    for (const auto& [kind, list] : cpus) text += (text.empty() ? "" : "; ") + std::format("{}: {}", cpusText(list), kindsText(kinds, kind));
    return text;
}

std::string cachesText(const Trace& trace)
{
    if (!severalCaches(trace)) return "";
    const Processor& processor = trace.pc.processor;
    std::vector<std::vector<uint32_t>> cpus(processor.caches.size());
    for (uint32_t cpu = 0; cpu < processor.cacheOf.size(); ++cpu)
        if (processor.cacheOf[cpu] < cpus.size()) cpus[processor.cacheOf[cpu]].push_back(cpu);
    std::string text;
    for (size_t i = 0; i < cpus.size(); ++i) text += (text.empty() ? "" : "; ") + std::format("{}: {}", cpusText(cpus[i]), sizeText(processor.caches[i].bytes));
    return text;
}

std::optional<uint32_t> normalMhz(const Trace& trace, uint32_t cpu)
{
    const std::vector<uint32_t>& own = trace.pc.processor.mhz;
    const uint32_t mhz = cpu < own.size() ? own[cpu] : likeTheFirst(trace, cpu) ? recordedMhz(trace) : 0;
    return mhz ? std::optional(mhz) : std::nullopt;
}

std::optional<uint32_t> normalMhz(const Trace& trace)
{
    const auto first = normalMhz(trace, 0);
    for (uint32_t cpu = 1; cpu < trace.cpus; ++cpu)
        if (normalMhz(trace, cpu) != first) return std::nullopt;
    return first;
}
}
