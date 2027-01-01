#pragma once
#include "graphics/scheduling_log.h"
#include "model/graphics.h"
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>

namespace kprof
{
// Works out what each GPU engine ran and when. Its input is already decoded, in order of time.
//
// With software scheduling, the kernel submits packets to each engine one at a time and gets an interrupt when each one ends.
// With hardware scheduling, it submits them to a queue that the GPU manages. The CPU only sees the submission and a notice some
// time after the end, so what ran is read from SchedulingLog. Where that log has nothing, times are deduced and marked as
// estimated.
class GpuTimeline
{
public:
    struct Span { int64_t t0, t1; };
    static constexpr uint32_t kUnknownPid = 0;       // the PID of the idle process, which never uses the GPU

    explicit GpuTimeline(int64_t qpcFrequency) : log_(qpcFrequency), tolerance_(qpcFrequency / 200'000) {}

    // Kernel objects, identified by their address.
    void onDevice(uint64_t device, uint64_t adapter) { devices_[device] = adapter; }
    void onDeviceEnd(uint64_t device) { devices_.erase(device); }
    void onContext(uint64_t context, uint64_t device, uint32_t node, uint32_t pid);
    void onContextEnd(uint64_t context) { handles_.erase(context); }
    void onHwQueue(uint64_t context, uint64_t gpuHandle, uint64_t queue);
    void onHwQueueEnd(uint64_t queue) { handles_.erase(queue); }
    void onNodeName(uint64_t adapter, uint32_t node, std::string name) { nodeNames_[{ adapter, node }] = std::move(name); }

    // Packets. They are identified by fence in a hardware queue, and by sequence in a context.
    void onQueued(uint64_t queue, uint32_t sequence, uint64_t fence, uint32_t pid, int64_t time);
    void onDmaStart(uint64_t context, uint32_t sequence, int64_t time);
    void onDmaEnd(uint64_t context, uint32_t sequence, int64_t time);
    void onHwSubmit(uint64_t queue, uint64_t fence, int64_t time);
    void onHwDone(uint64_t queue, uint64_t fence, int64_t time);

    // When the last packet of the queue ended. INT64_MAX if one is still running.
    int64_t idleSince(uint64_t queue) const;
    // The packets in the queue could not start until `time`. wait: index into Graphics::memoryWaits.
    void onMemoryReady(uint64_t queue, uint32_t wait, int64_t time);

    SchedulingLog& log() { return log_; }

    // Fills engines and packets.
    void build(Graphics& graphics);

private:
    using EngineId = SchedulingLog::EngineId;
    struct Packet
    {
        uint64_t fence = 0;
        uint32_t sequence = 0;
        bool measured = false;                      // the log of the GPU covers its execution
        uint32_t memoryWait = MemoryWait::kNone;
        int64_t queued = 0, submitted = 0, done = 0;
    };

    // A context with software scheduling, or a hardware queue.
    struct Queue
    {
        std::optional<EngineId> engine;
        uint32_t pid = kUnknownPid;
        bool hardware = false;
        bool apart = false;                         // it runs in parallel with its engine, and the log does not show it
        uint64_t gpuContext = 0, gpuHandle = 0;     // identifiers that the log of the GPU may use for it
        uint32_t memoryWait = MemoryWait::kNone;    // the last wait that it had
        int64_t memoryReady = 0;                    // when that wait ended
        std::deque<Packet> waiting;                 // queued, not submitted
        std::deque<Packet> running;                 // submitted, not finished
        std::vector<Packet> done;                   // in the order in which they ended
    };

    Queue& queueOf(uint64_t handle);
    template <class Key> void submit(uint64_t handle, Packet packet, Key Packet::* key);
    template <class Key> void finish(uint64_t handle, Key id, Key Packet::* key, int64_t time);

    // The queues of one context. The log only has contexts, and Direct3D 12 gives each one several queues.
    struct Group
    {
        std::vector<uint32_t> queues;
        uint32_t main = 0;                          // the queue with the most packets, or the one that matched
    };
    std::vector<Group> hardwareGroups() const;

    // The group of queues that each context of the log stands for.
    using Owners = std::map<std::pair<EngineId, uint64_t>, Group>;
    Owners matchLog(const std::map<EngineId, SchedulingLog::EngineRuns>& log);
    // When the group had something submitted, leaving out the queues that run apart. ends: when each packet ended, in order; optional.
    std::vector<Span> spansOf(const Group& group, std::vector<int64_t>* ends) const;
    // Whether the packet ended while the context of those runs had the engine.
    bool endsWith(const Packet& packet, const std::vector<SchedulingLog::Run>& runs) const;
    // Marks as `apart` the queues of the group whose work does not match the log. main: packets of the queue that does; optional.
    void findApart(const Group& group, const SchedulingLog::EngineRuns& engine, const std::vector<SchedulingLog::Run>& runs, const std::vector<Packet>* main);

    uint32_t engineIndex(Graphics& graphics, const std::optional<EngineId>& engine);
    uint32_t apartIndex(Graphics& graphics, EngineId engine);
    void addMeasured(Graphics& graphics, EngineId id, const SchedulingLog::EngineRuns& log, const Owners& owners);
    void addDeduced(Graphics& graphics, const std::map<EngineId, SchedulingLog::EngineRuns>& log);

    SchedulingLog log_;
    int64_t tolerance_;                                     // 5 us: error of the conversion between the two clocks
    int64_t notice_ = 60 * tolerance_;                      // 300 us: longest delay from the end of a packet to its event
    int64_t near_ = 4 * tolerance_;                         // 20 us: a packet may start this long before the event of its submission
    int64_t firstTime_ = 0;                                 // first packet seen
    size_t packetCount_ = 0;
    std::vector<Queue> queues_;
    std::unordered_map<uint64_t, uint32_t> handles_;        // index into queues_ of those that are open. Windows reuses the addresses
    std::unordered_map<uint64_t, uint64_t> devices_;        // adapter of each device
    std::map<EngineId, std::string> nodeNames_;
    std::map<EngineId, uint32_t> engineIndices_, apartIndices_;
};
}
