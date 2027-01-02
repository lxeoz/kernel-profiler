#include "trace/directory.h"
#include "trace/image_map.h"

#include <algorithm>

namespace kprof
{
namespace
{
// Records a life event and returns the process or thread it refers to.
template <class Item, class History>
uint32_t recordLife(std::vector<Item>& items, History& history, uint32_t id, Phase phase, int64_t time)
{
    auto& owners = history[id];
    Item* last = owners.empty() ? nullptr : &items[owners.back()];
    bool alive = last && last->t1 == INT64_MAX;
    if (alive && phase == Phase::Start)
    {
        last->t1 = time;                        // the end of the previous one was lost
        alive = false;
    }
    if (!alive)
    {
        // With no start event it already existed, but not before the previous owner of the id died.
        Item item;
        item.t0 = phase == Phase::Start ? time : last ? last->t1 : 0;
        owners.push_back((uint32_t)items.size());
        items.push_back(std::move(item));
    }
    if (phase == Phase::End) items[owners.back()].t1 = time;
    return owners.back();
}

// Owner of the id at a given time. Its end is not checked: the last context switch of a thread
// comes after the event of its death.
template <class Item, class History>
uint32_t ownerAt(const std::vector<Item>& items, const History& history, uint32_t id, int64_t time)
{
    auto it = history.find(id);
    if (it == history.end()) return kNoIndex;
    const auto& owners = it->second;
    auto next = std::ranges::upper_bound(owners, time, {}, [&](uint32_t owner) { return items[owner].t0; });
    return next == owners.begin() ? owners.front() : *std::prev(next);
}
}

Directory::Directory()
{
    Thread idle;
    idle.name = "Idle";
    threads.push_back(std::move(idle));
    origins_.push_back({ 0, 0, 0 });
    threadsByTid_[0].push_back(kIdleThread);
}

void Directory::onProcess(const ProcessEvent& event, Phase phase, int64_t time)
{
    const uint32_t index = recordLife(processes, processesByPid_, event.pid, phase, time);
    Process& process = processes[index];
    process.pid = event.pid;
    if (event.parent) process.parent = event.parent;
    if (phase == Phase::Start) process.started = true;
    if (phase == Phase::End) process.ended = true, process.exitCode = event.exitCode;
    if (event.pid == 0) process.name = "Idle";
    else if (!event.name.empty()) process.name = event.name;
    else if (process.name.empty()) process.name = "pid " + std::to_string(event.pid);
    if (!event.service.empty()) shortServices_[index] = event.service;
}

void Directory::onService(uint32_t pid, const std::string& name, int64_t time)
{
    const uint32_t index = ownerAt(processes, processesByPid_, pid, time);
    if (index == kNoIndex) return;
    std::vector<std::string>& services = processes[index].services;
    if (!std::ranges::contains(services, name)) services.push_back(name);
}

void Directory::onThread(const ThreadEvent& event, Phase phase, int64_t time)
{
    if (event.tid == 0) return;                 // the constructor already added the idle threads, as one
    uint32_t index = recordLife(threads, threadsByTid_, event.tid, phase, time);
    if (index == origins_.size()) origins_.push_back({ event.pid, time, event.start });
    Thread& thread = threads[index];
    thread.tid = event.tid;
    // The name is usually set after the thread is created: the last one known wins.
    if (!event.name.empty()) thread.name = event.name;
    // A thread may get its service once it is already running.
    if (event.serviceTag) thread.serviceTag = event.serviceTag;
    if (event.basePriority)
    {
        if (!thread.basePriority) thread.basePriority = event.basePriority;
        thread.lastBasePriority = event.basePriority;
    }
    if (event.affinity)
    {
        if (!thread.affinity) thread.affinity = event.affinity;
        thread.lastAffinity = event.affinity;
    }
}

void Directory::hint(uint32_t tid, uint32_t pid) { hints_.try_emplace(tid, pid); }

void Directory::finish(const ImageMap* images)
{
    for (size_t i = 0; i < threads.size(); ++i)
    {
        const Origin& origin = origins_[i];
        threads[i].process = processAt(origin.pid, origin.seen);
        if (images && origin.start) threads[i].startModule = frameModule(images->resolve(origin.pid, origin.start, origin.seen));
    }
    origins_ = {};
    for (const auto& [index, service] : shortServices_)
        if (processes[index].services.empty()) processes[index].services.push_back(service);
    shortServices_ = {};
}

uint32_t Directory::processAt(uint32_t pid, int64_t time)
{
    if (uint32_t index = ownerAt(processes, processesByPid_, pid, time); index != kNoIndex) return index;
    uint32_t index = (uint32_t)processes.size();
    std::string name = pid == 0 ? "Idle" : pid == kUnknownId ? "(unknown)" : "pid " + std::to_string(pid);
    processes.push_back({ pid, std::move(name) });
    processesByPid_[pid].push_back(index);
    return index;
}

uint32_t Directory::threadAt(uint32_t tid, int64_t time)
{
    if (tid == 0) return kIdleThread;
    if (uint32_t index = ownerAt(threads, threadsByTid_, tid, time); index != kNoIndex) return index;
    uint32_t index = (uint32_t)threads.size();
    auto hinted = hints_.find(tid);
    Thread thread;
    thread.tid = tid;
    thread.process = processAt(hinted == hints_.end() ? kUnknownId : hinted->second, time);
    threads.push_back(std::move(thread));
    threadsByTid_[tid].push_back(index);
    return index;
}
}
