#include "analysis/wake_chain.h"
#include "analysis/cpu_usage.h"
#include "analysis/formatters.h"
#include "analysis/thread_use.h"
#include "base/text.h"

#include <algorithm>
#include <string_view>
#include <tuple>
#include <unordered_map>

namespace kprof
{
namespace
{
constexpr int64_t kClockSlackMicroseconds = 50;     // disorder allowed between nearly simultaneous events

// The KWAIT_REASON values that say by themselves what a wait is for. Each one has a second value with the prefix Wr.
bool isSleep(uint8_t reason) { return reason == 4 || reason == 11; }        // DelayExecution
bool isPageIn(uint8_t reason) { return reason == 2 || reason == 9; }        // PageIn

enum class ModuleRole : uint8_t { Other, Kernel, Graphics };
// Nameless: it could be any of the others. The kernel does not export its timer and dispatcher functions, so an exported
// name rules them out.
enum class KernelRole : uint8_t { Other, Timer, Dispatcher, Nameless };

ModuleRole roleOf(const Module& module)
{
    static constexpr std::wstring_view kGraphics[] = { L"dxgkrnl", L"dxgmms", L"nvlddmkm", L"amdkmdag", L"atikmdag", L"igdkmd" };
    std::wstring name = fileNameOf(module.path);
    for (auto prefix : kGraphics) if (startsWithNoCase(name, prefix)) return ModuleRole::Graphics;
    return isKernel(module) ? ModuleRole::Kernel : ModuleRole::Other;
}

KernelRole kernelRoleOf(std::string_view name)
{
    static constexpr std::string_view kTimer[] = { "KiTimer", "KiExpireTimer", "KiProcessExpiredTimer", "ExpTimer" };
    static constexpr std::string_view kDispatcher[] = { "KiRetireDpc", "KxRetireDpc", "KyRetireDpc", "KiExecuteAllDpcs", "KiDpcInterrupt" };
    if (size_t bang = name.rfind('!'); bang != name.npos) name.remove_prefix(bang + 1);
    for (auto prefix : kTimer) if (name.starts_with(prefix)) return KernelRole::Timer;
    for (auto prefix : kDispatcher) if (name.starts_with(prefix)) return KernelRole::Dispatcher;
    return KernelRole::Other;
}

// Files and folders, but not pipes: a read of a pipe can stay pending for hours while its thread does something else.
bool isFile(const std::wstring& path)
{
    return (path.size() > 2 && path[1] == L':') || startsWithNoCase(path, L"\\Device\\HarddiskVolume") || startsWithNoCase(path, L"\\Device\\Mup");
}

// A stretch of a CPU inside an interrupt, without nesting.
struct Slice
{
    int64_t t0, t1;
    uint32_t interrupt;
};

// Something that ended, to find it by its owner (a thread or a process) and its end.
struct Ending
{
    uint32_t owner;
    int64_t time;
    uint32_t index;
};
using Endings = std::vector<Ending>;

void sortEndings(Endings& endings)
{
    std::ranges::sort(endings, [](const Ending& a, const Ending& b)
    {
        return std::tie(a.owner, a.time, a.index) < std::tie(b.owner, b.time, b.index);
    });
}

// The last one that ended within [from, to].
const Ending* latestEnding(const Endings& endings, uint32_t owner, int64_t from, int64_t to)
{
    auto next = std::ranges::partition_point(endings, [&](const Ending& e) { return std::tie(e.owner, e.time) <= std::tie(owner, to); });
    if (next == endings.begin()) return nullptr;
    const Ending& last = *std::prev(next);
    return last.owner == owner && last.time >= from ? &last : nullptr;
}

const Ending* firstEnding(const Endings& endings, uint32_t owner, int64_t from)
{
    auto it = std::ranges::partition_point(endings, [&](const Ending& e) { return std::tie(e.owner, e.time) < std::tie(owner, from); });
    return it != endings.end() && it->owner == owner ? &*it : nullptr;
}

// Turns nested interrupts into consecutive slices. At every instant, the innermost one wins.
std::vector<Slice> flatten(const std::vector<Interrupt>& interrupts, std::vector<uint32_t>& order)
{
    std::ranges::sort(order, [&](uint32_t a, uint32_t b)
    {
        const Interrupt& x = interrupts[a];
        const Interrupt& y = interrupts[b];
        return std::tie(x.t0, y.t1, a) < std::tie(y.t0, x.t1, b);
    });

    std::vector<Slice> slices;
    std::vector<uint32_t> open;
    int64_t cursor = INT64_MIN;
    auto fill = [&](int64_t until)
    {
        if (until <= cursor) return;
        slices.push_back({ cursor, until, open.back() });
        cursor = until;
    };
    auto closeUntil = [&](int64_t time)
    {
        while (!open.empty() && interrupts[open.back()].t1 <= time)
        {
            fill(interrupts[open.back()].t1);
            open.pop_back();
        }
    };
    for (uint32_t index : order)
    {
        closeUntil(interrupts[index].t0);
        if (!open.empty()) fill(interrupts[index].t0);
        cursor = std::max(cursor, interrupts[index].t0);
        open.push_back(index);
    }
    closeUntil(INT64_MAX);
    return slices;
}
}

bool isKernel(const Module& module)
{
    const std::wstring name = fileNameOf(module.path);
    return startsWithNoCase(name, L"ntoskrnl") || startsWithNoCase(name, L"ntkrnl");
}

struct WakeChainWalker::State
{
    const Trace& trace;
    const Schedule& schedule;
    FrameNamer* namer;
    WakeChainOptions options;
    int64_t match, slack;

    std::vector<std::vector<Slice>> interrupted;        // by CPU
    std::vector<std::vector<uint32_t>> enginePackets;   // by engine, sorted by t0
    Endings faults, threadIo, processIo, packets, flips, memoryWaits;
    std::vector<std::vector<uint32_t>> fileCalls;       // by thread, sorted by t0
    std::vector<ModuleRole> moduleRoles;
    std::unordered_map<Frame, KernelRole> kernelRoles;

    // The walk goes backwards, and each segment ends where the last one added starts. So there are no gaps or overlaps,
    // whatever the quality of the data.
    WakeChain chain;
    int64_t cursor = 0;
    NameSource names = NameSource::Symbols;     // where the kernel names come from, for the functions seen so far

    State(const Trace& t, FrameNamer* n, WakeChainOptions o)
        : trace(t), schedule(t.schedule), namer(n), options(o),
          match(o.matchMicroseconds * t.frequency / 1'000'000), slack(kClockSlackMicroseconds * t.frequency / 1'000'000)
    {
        for (const Module& module : trace.modules) moduleRoles.push_back(roleOf(module));
        indexInterrupts();
        indexIo();
        indexFileCalls();
        indexGraphics();
    }

    // ---- Indices

    void indexInterrupts()
    {
        std::vector<std::vector<uint32_t>> byCpu;
        for (uint32_t i = 0; i < trace.interrupts.size(); ++i)
        {
            uint32_t cpu = trace.interrupts[i].cpu;
            if (byCpu.size() <= cpu) byCpu.resize(cpu + 1);
            byCpu[cpu].push_back(i);
        }
        for (auto& order : byCpu) interrupted.push_back(flatten(trace.interrupts, order));
    }

    void indexIo()
    {
        for (uint32_t i = 0; i < schedule.io.size(); ++i)
        {
            const IoOperation& io = schedule.io[i];
            if (io.thread >= trace.threads.size()) continue;
            if (io.kind == IoKind::HardFault)
            {
                faults.push_back({ io.thread, io.t1, i });
                continue;
            }
            threadIo.push_back({ io.thread, io.t1, i });
            processIo.push_back({ trace.processOf(io.thread), io.t1, i });
        }
        for (Endings* endings : { &faults, &threadIo, &processIo }) sortEndings(*endings);
    }

    void indexFileCalls()
    {
        std::vector<bool> files(trace.files.size());
        for (size_t i = 0; i < files.size(); ++i) files[i] = isFile(trace.files[i]);
        for (uint32_t i = 0; i < trace.fileCalls.size(); ++i)
        {
            const FileCall& call = trace.fileCalls[i];
            if (call.thread >= trace.threads.size() || call.file >= files.size() || !files[call.file]) continue;
            if (call.thread >= fileCalls.size()) fileCalls.resize((size_t)call.thread + 1);
            fileCalls[call.thread].push_back(i);
        }
    }

    void indexGraphics()
    {
        const Graphics& graphics = trace.graphics;
        enginePackets.resize(graphics.engines.size());
        for (uint32_t i = 0; i < graphics.packets.size(); ++i)
        {
            const GpuPacket& packet = graphics.packets[i];
            if (packet.engine >= enginePackets.size() || !packet.t0 || packet.t1 < packet.t0) continue;
            enginePackets[packet.engine].push_back(i);
            packets.push_back({ packet.process, packet.t1, i });
        }
        for (uint32_t i = 0; i < graphics.frames.size(); ++i)
            if (graphics.frames[i].shown) flips.push_back({ graphics.frames[i].process, graphics.frames[i].shown, i });
        for (uint32_t i = 0; i < graphics.memoryWaits.size(); ++i)
            if (graphics.memoryWaits[i].thread != kNoIndex) memoryWaits.push_back({ graphics.memoryWaits[i].thread, graphics.memoryWaits[i].t1, i });
        sortEndings(memoryWaits);
        sortEndings(packets);
        sortEndings(flips);
    }

    // ---- Queries

    bool isIdle(uint32_t thread) const { return thread < trace.threads.size() && trace.threads[thread].tid == 0; }
    // Runs with lost context switches belong to a fictitious thread.
    bool isKnown(uint32_t thread) const { return thread < trace.threads.size() && trace.threads[thread].tid != UINT32_MAX; }
    bool isSystem(uint32_t thread) const
    {
        uint32_t process = trace.processOf(thread);
        return process < trace.processes.size() && trace.processes[process].pid == kSystemProcess;
    }

    ModuleRole moduleRole(Frame frame) const
    {
        uint32_t module = frameModule(frame);
        return module < moduleRoles.size() ? moduleRoles[module] : ModuleRole::Other;
    }

    KernelRole kernelRole(Frame frame)
    {
        if (!namer || moduleRole(frame) != ModuleRole::Kernel) return KernelRole::Other;
        auto [it, added] = kernelRoles.try_emplace(frame, KernelRole::Other);
        if (added)
        {
            const std::string& name = namer->name(frame);
            it->second = kernelRoleOf(name);
            // With symbols, the few functions without a name are never the timers or the dispatcher.
            const NameSource source = it->second != KernelRole::Other || isNamed(name) ? NameSource::Symbols : namer->sourceOf(frameModule(frame));
            if (source != NameSource::Symbols) it->second = KernelRole::Nameless;
            names = std::min(names, source);
        }
        return it->second;
    }

    bool stackHas(int32_t stack, KernelRole role)
    {
        if (stack < 0 || (size_t)stack >= trace.stacks.size()) return false;
        return std::ranges::any_of(trace.stacks[stack], [&](Frame frame) { return kernelRole(frame) == role; });
    }

    // The last run of the CPU that started before `time`, or kNoIndex.
    uint32_t runBefore(uint32_t cpu, int64_t time) const
    {
        auto runs = schedule.ofCpu(cpu);
        auto next = std::ranges::partition_point(runs, [&](const Run& run) { return run.t0 < time; });
        if (next == runs.begin()) return kNoIndex;
        return schedule.cpuOffsets[cpu] + (uint32_t)(next - runs.begin()) - 1;
    }

    // The file system call that the thread was in at `time`, or that ended just before.
    uint32_t fileCallAt(uint32_t thread, int64_t time) const
    {
        constexpr int kNested = 8;          // a call can contain others: opening a file also queries its folder
        if (thread >= fileCalls.size()) return kNoIndex;
        const auto& calls = fileCalls[thread];
        auto next = std::ranges::partition_point(calls, [&](uint32_t i) { return trace.fileCalls[i].t0 < time; });
        for (int i = 0; i < kNested && next != calls.begin(); ++i)
            if (trace.fileCalls[*--next].t1 >= time - match) return *next;
        return kNoIndex;
    }

    void measureIdle(ChainSegment& segment) const
    {
        const uint32_t cpu = schedule.runs[segment.run].cpu;
        const int64_t t0 = segment.t0, t1 = segment.t1;
        const auto allowed = allowedCpus(trace, segment.thread);
        segment.affinityKnown = allowed.has_value();
        for (uint32_t other = 0; other + 1 < schedule.cpuOffsets.size(); ++other)
        {
            if (other == cpu) continue;
            int64_t idle = 0;
            auto runs = schedule.ofCpu(other);
            auto it = std::ranges::partition_point(runs, [&](const Run& run) { return run.t0 < t1; });
            while (it != runs.begin() && (--it)->t1 > t0)
                if (isIdle(it->thread)) idle += std::min(it->t1, t1) - std::max(it->t0, t0);
            int64_t& most = allowed && !(*allowed >> other & 1) ? segment.idleForbidden : segment.idleElsewhere;
            most = std::max(most, idle);
        }
    }

    // ---- Segments. Each function covers from `cursor` back to `lo`

    void emit(ChainSegment segment, int64_t lo)
    {
        if (lo >= cursor) return;
        segment.t0 = lo;
        segment.t1 = cursor;
        segment.thread = chain.hops[segment.hop].thread;
        if (segment.kind == SegmentKind::Ready) measureIdle(segment);
        cursor = lo;
        chain.segments.push_back(segment);
    }

    void emitUnknown(ChainSegment base, UnknownReason reason, int64_t lo)
    {
        base.kind = SegmentKind::Unknown;
        base.reason = reason;
        // If the thread was in a file system call, that explains the wait, even if not who was slow.
        const uint32_t call = reason == UnknownReason::NoRuns ? kNoIndex : fileCallAt(chain.hops[base.hop].thread, cursor);
        if (call != kNoIndex)
        {
            ChainSegment waiting = base;
            waiting.kind = SegmentKind::FileCall;
            waiting.reason = UnknownReason::None;
            waiting.call = call;
            const int64_t asked = trace.fileCalls[call].t0;
            emit(waiting, asked <= lo + match ? lo : asked);
        }
        emit(base, lo);
    }

    // The time of the interrupts of that CPU goes to them, and the rest to `base`.
    void emitOnCpu(const ChainSegment& base, uint32_t cpu, int64_t lo)
    {
        while (cpu < interrupted.size() && cursor > lo)
        {
            const auto& slices = interrupted[cpu];
            auto next = std::ranges::partition_point(slices, [&](const Slice& s) { return s.t0 < cursor; });
            if (next == slices.begin() || std::prev(next)->t1 <= lo) break;
            const Slice& slice = *std::prev(next);
            emit(base, slice.t1);
            ChainSegment stolen = base;
            stolen.kind = SegmentKind::Interrupt;
            stolen.reason = UnknownReason::None;
            stolen.interrupt = slice.interrupt;
            emit(stolen, std::max(lo, slice.t0));
        }
        emit(base, lo);
    }

    // The thread was ready until `next` started. Who kept it waiting:
    // - If another thread took its CPU, that one, for as long as it stayed there. It does not matter that the thread went on
    //   later in another CPU, or that this one was idle before: it was looking for a place because it had lost its own.
    // - For the rest, whoever had the CPU where it went on, which is the one that it ended up waiting for. If that CPU was idle,
    //   nobody kept it waiting: it is what Windows took to start it. A thread that was woken had no CPU to lose, so this is all
    //   there is to it; the same if its CPU was left idle, because then nobody took it.
    // `lost`: the run that it was taken out of; kNoIndex if it was waiting before.
    void emitReady(const Run& next, uint32_t lost, const ChainSegment& base, int64_t lo)
    {
        if (const uint32_t taker = takerOf(trace, lost); taker != kNoIndex)
        {
            const Run& taken = schedule.runs[taker];
            emitOccupied(next.cpu, next.thread, base, std::max(lo, taken.t1));
            ChainSegment segment = base;
            segment.kind = SegmentKind::Ready;
            segment.run = taker;
            segment.occupant = taken.thread;
            emitOnCpu(segment, taken.cpu, std::max(lo, taken.t0));
        }
        emitOccupied(next.cpu, next.thread, base, lo);
    }

    // The ready time goes to whoever had that CPU.
    void emitOccupied(uint32_t cpu, uint32_t thread, const ChainSegment& base, int64_t lo)
    {
        while (cursor > lo)
        {
            ChainSegment segment = base;
            segment.run = runBefore(cpu, cursor);
            const Run* run = segment.run == kNoIndex ? nullptr : &schedule.runs[segment.run];
            if (!run || run->t1 < cursor)
            {
                segment.run = base.run;
                segment.reason = UnknownReason::NoOccupant;
                emitOnCpu(segment, cpu, run ? std::max(lo, run->t1) : lo);
                continue;
            }
            segment.occupant = run->thread;
            if (run->thread == thread) segment.reason = UnknownReason::Contradictory;
            else if (!isKnown(run->thread)) segment.reason = UnknownReason::NoOccupant;
            else segment.kind = SegmentKind::Ready;
            emitOnCpu(segment, cpu, std::max(lo, run->t0));
        }
    }

    // ---- Walk

    void cover(uint32_t hop, int64_t lo)
    {
        uint32_t thread = chain.hops[hop].thread;
        if (!isKnown(thread)) return emitUnknown({ .hop = hop }, UnknownReason::NoRuns, lo);
        auto runs = schedule.ofThread(thread);
        while (cursor > lo)
        {
            auto next = std::ranges::partition_point(runs, [&](uint32_t i) { return schedule.runs[i].t0 < cursor; });
            const Run* last = next == runs.begin() ? nullptr : &schedule.runs[*std::prev(next)];
            if (last && last->t1 >= cursor)
            {
                ChainSegment running{ .kind = SegmentKind::Running, .hop = hop, .run = *std::prev(next) };
                emitOnCpu(running, last->cpu, std::max(lo, last->t0));
                continue;
            }
            int64_t from = last ? std::max({ lo, last->t0, last->t1 }) : lo;
            explainGap(hop, last, next == runs.end() ? kNoIndex : *next, from);
        }
    }

    // The thread was not running between `lo` and `cursor`: first it waited and then it was ready.
    void explainGap(uint32_t hop, const Run* last, uint32_t nextIndex, int64_t lo)
    {
        ChainSegment base{ .hop = hop, .run = nextIndex };
        if (nextIndex == kNoIndex) return emitUnknown(base, UnknownReason::NoRuns, lo);
        const Run& next = schedule.runs[nextIndex];
        if (last && leftReady(last->end))
        {
            base.yielded = last->end == RunEnd::Yielded;
            return emitReady(next, (uint32_t)(last - schedule.runs.data()), base, lo);
        }
        if (last && last->end == RunEnd::Terminated) return emitUnknown(base, UnknownReason::Contradictory, lo);
        if (next.wake >= schedule.wakes.size()) return emitUnknown(base, UnknownReason::MissingWake, lo);

        const Wake& wake = schedule.wakes[next.wake];
        base.wake = next.wake;
        if (wake.thread != next.thread || wake.time > next.t0 || (last && wake.time < last->t0))
            return emitUnknown(base, UnknownReason::Contradictory, lo);

        emitReady(next, kNoIndex, base, std::max(lo, wake.time));
        base.interrupt = wake.interrupt;
        // If how the run ended is not known, the thread may not have been waiting after it.
        if (last && last->end == RunEnd::Unknown) return emitUnknown(base, UnknownReason::LostSwitch, lo);
        if (cursor > lo) explainWait(base, last && last->end == RunEnd::Waiting ? last->waitReason : (uint8_t)0, wake, lo);
    }

    // Goes from the most direct evidence to the least. What the thread itself was doing (its wait reason, a page fault in
    // progress) is worth more than a coincidence in time.
    void explainWait(ChainSegment base, uint8_t reason, const Wake& wake, int64_t lo)
    {
        const Interrupt* interrupt = wake.interrupt < trace.interrupts.size() ? &trace.interrupts[wake.interrupt] : nullptr;
        if (wake.interrupt != kNoIndex && !interrupt) return emitUnknown(base, UnknownReason::Contradictory, lo);

        if (explainMemoryWait(base, wake, lo)) return;

        // A driver routine can also run from a timer, but that timer belongs to the driver and is not a pause that this
        // thread asked for.
        bool byDriver = interrupt && moduleRole(interrupt->routine) != ModuleRole::Kernel;
        bool byTimer = !byDriver && ((interrupt && kernelRole(interrupt->routine) == KernelRole::Timer) || stackHas(wake.stack, KernelRole::Timer));
        if (isSleep(reason) || byTimer)
        {
            emitHeldBack(base, wake.cpu, interrupt ? interrupt->t0 : wake.time, lo);
            base.kind = SegmentKind::Timer;
            return emit(base, lo);
        }

        // Without the names of the kernel, what follows is only the best guess. Wakes made by a thread are not included:
        // Windows says that they did not come from a DPC, and among a million of them none was due to a timer.
        const bool onItsOwn = interrupt ? !byDriver : wake.waker == kNoIndex || isIdle(wake.waker);
        if (onItsOwn && !isPageIn(reason) && ((interrupt && kernelRole(interrupt->routine) == KernelRole::Nameless) || stackHas(wake.stack, KernelRole::Nameless)))
        {
            chain.undecided += cursor - lo;
            chain.kernelNames = names;
        }

        // Without a recorded interrupt or waker, the kernel woke the thread on its own. Even with a waker, it may only be
        // the thread that the DPC dispatcher interrupted, so it is not followed.
        bool fromInterrupt = interrupt || wake.waker == kNoIndex || isIdle(wake.waker) || stackHas(wake.stack, KernelRole::Dispatcher);
        if (explainIo(base, reason, wake, interrupt, fromInterrupt, lo)) return;
        if (!fromInterrupt) return followWaker(base, wake, lo);
        if (interrupt && moduleRole(interrupt->routine) == ModuleRole::Graphics && explainGraphics(base, wake, *interrupt, lo)) return;
        emitUnknown(base, UnknownReason::UnknownSignal, lo);
    }

    // A CPU does not serve its timers while it is inside other interrupts. If a long stretch of them ends right where the
    // timer was served, the timer expired during it. When exactly is not recorded, so this is the longest possible delay.
    void emitHeldBack(ChainSegment base, uint32_t cpu, int64_t served, int64_t lo)
    {
        if (cpu >= interrupted.size()) return;
        const auto& slices = interrupted[cpu];
        const int64_t gap = slack / 5;          // 10 us, the most between two interrupts of the same stretch
        const auto end = std::ranges::partition_point(slices, [&](const Slice& s) { return s.t0 < served; });
        auto first = end;
        int64_t from = served;
        while (first != slices.begin() && std::prev(first)->t1 >= from - gap && from > lo) from = std::max(lo, (--first)->t0);
        if (served - from < slack) return;      // only the clock interrupt itself and little else
        emit({ .kind = SegmentKind::Timer, .hop = base.hop, .run = base.run, .wake = base.wake, .interrupt = base.interrupt }, std::min(cursor, served));
        base.kind = SegmentKind::Interrupt;
        for (auto it = end; it != first;)
        {
            base.interrupt = (--it)->interrupt;
            emit(base, std::max(lo, it->t0));
        }
    }

    void followWaker(const ChainSegment& base, const Wake& wake, int64_t lo)
    {
        if (!isKnown(wake.waker)) return emitUnknown(base, UnknownReason::MissingWake, lo);
        // A thread that is still waiting cannot have woken anyone: if it appears again, some data is missing.
        for (uint32_t hop = base.hop; hop != kNoIndex; hop = chain.hops[hop].parent)
            if (chain.hops[hop].thread == wake.waker) return emitUnknown(base, UnknownReason::Cycle, lo);
        uint32_t depth = chain.hops[base.hop].depth + 1;
        if (depth > options.maxDepth) return emitUnknown(base, UnknownReason::TooDeep, lo);

        auto runs = schedule.ofThread(wake.waker);
        auto next = std::ranges::partition_point(runs, [&](uint32_t i) { return schedule.runs[i].t0 <= wake.time; });
        if (next == runs.begin() || schedule.runs[*std::prev(next)].t1 < wake.time)
            return emitUnknown(base, UnknownReason::Contradictory, lo);

        chain.hops.push_back({ base.hop, wake.waker, base.wake, depth, fileCallAt(chain.hops[base.hop].thread, wake.time) });
        cover((uint32_t)chain.hops.size() - 1, lo);
    }

    // ---- Disk

    // The wait counts as disk from the moment of the request.
    void emitIo(ChainSegment base, SegmentKind kind, uint32_t io, int64_t lo)
    {
        base.kind = kind;
        base.io = io;
        int64_t requested = schedule.io[io].t0;
        emit(base, requested <= lo + match ? lo : requested);
        base.io = kNoIndex;
        emitUnknown(base, UnknownReason::NotSubmitted, lo);
    }

    // An operation requested after the wake did not cause it. A thread that writes in a loop starts the next operation
    // right after waking, and a short one can even end within the allowed disorder.
    const Ending* latestIo(const Endings& endings, uint32_t owner, int64_t from, int64_t woken) const
    {
        const Ending* last = latestEnding(endings, owner, from, woken + slack);
        while (last && schedule.io[last->index].t0 >= woken)
        {
            if (last == endings.data()) return nullptr;
            --last;
            if (last->owner != owner || last->time < from) return nullptr;
        }
        return last;
    }

    bool explainIo(ChainSegment base, uint8_t reason, const Wake& wake, const Interrupt* interrupt, bool fromInterrupt, int64_t lo)
    {
        uint32_t thread = chain.hops[base.hop].thread;
        // A page fault is recorded as finished once the thread has run again, and every wait until then is due to it,
        // whoever woke the thread.
        const Ending* fault = firstEnding(faults, thread, wake.time - slack);
        if (fault && schedule.io[fault->index].t0 < cursor)
        {
            emitIo(base, SegmentKind::HardFault, fault->index, lo);
            return true;
        }
        if (isPageIn(reason))
        {
            base.kind = SegmentKind::HardFault;
            emit(base, lo);
            return true;
        }

        // The graphics driver does not complete reads: if one ends at the same time, it is a coincidence.
        if (interrupt && moduleRole(interrupt->routine) == ModuleRole::Graphics) return false;
        // System threads complete the I/O of others. For an ordinary one, a read that ends at the same time is a
        // coincidence.
        if (!fromInterrupt && !isSystem(wake.waker)) return false;
        int64_t fired = interrupt ? interrupt->t0 : wake.time;
        const Ending* done = latestIo(threadIo, thread, std::max(lo, fired - match), wake.time);
        // An operation of another thread of the process only counts if it ended inside the interrupt.
        if (!done && interrupt) done = latestIo(processIo, trace.processOf(thread), std::max(lo, fired), wake.time);
        if (!done || schedule.io[done->index].t0 >= cursor) return false;
        emitIo(base, SegmentKind::Disk, done->index, lo);
        return true;
    }

    // ---- GPU and display

    // The thread asked to be woken when the memory was ready, and it woke at that moment.
    bool explainMemoryWait(ChainSegment base, const Wake& wake, int64_t lo)
    {
        const Ending* wait = latestEnding(memoryWaits, chain.hops[base.hop].thread, std::max(lo, wake.time - slack), wake.time + slack);
        if (!wait || trace.graphics.memoryWaits[wait->index].t0 > lo) return false;
        base.kind = SegmentKind::VideoMemory;
        base.memoryWait = wait->index;
        emit(base, lo);
        return true;
    }

    // The last end before the wake, for the process of the thread or for the one being analyzed: a system thread that
    // works for the game can be the one that waits for the GPU.
    const Ending* graphicsEnding(const Endings& endings, uint32_t thread, int64_t from, int64_t to) const
    {
        const Ending* own = latestEnding(endings, trace.processOf(thread), from, to);
        const Ending* root = latestEnding(endings, trace.processOf(chain.hops[0].thread), from, to);
        return !own || (root && root->time > own->time) ? root : own;
    }

    bool explainGraphics(ChainSegment base, const Wake& wake, const Interrupt& interrupt, int64_t lo)
    {
        uint32_t thread = chain.hops[base.hop].thread;
        int64_t from = std::max(lo, interrupt.t0 - match), to = wake.time + slack;
        const Ending* packet = graphicsEnding(packets, thread, from, to);
        const Ending* flip = graphicsEnding(flips, thread, from, to);
        if (flip && (!packet || flip->time > packet->time))
        {
            // Until the GPU finished the frame, the wait was for the GPU; from then on, for the screen.
            const GameFrame& frame = trace.graphics.frames[flip->index];
            base.frame = flip->index;
            if (!frame.gpuEnd || frame.gpuEnd > flip->time)
            {
                emitUnknown(base, UnknownReason::NoGpuData, lo);
                return true;
            }
            ChainSegment vsync = base;
            vsync.kind = SegmentKind::Vsync;
            emit(vsync, std::max(lo, frame.gpuEnd));
            if (cursor <= lo) return true;
            packet = latestEnding(packets, frame.process, frame.gpuEnd - match, frame.gpuEnd + slack);
            if (!packet)
            {
                base.kind = SegmentKind::Gpu;
                emit(base, std::max(lo, frame.gpuStart ? frame.gpuStart : frame.gpuEnd));
                emitUnknown(base, UnknownReason::NoGpuData, lo);
                return true;
            }
        }
        if (!packet) return false;
        emitGpu(base, packet->index, lo);
        return true;
    }

    // The awaited packet and, while it was queued, the ones ahead of it, which can belong to another process. If its
    // queue was held until some memory was ready, the wait was for that memory.
    void emitGpu(ChainSegment base, uint32_t awaited, int64_t lo)
    {
        const auto& all = trace.graphics.packets;
        const GpuPacket& target = all[awaited];
        const auto& queue = enginePackets[target.engine];
        base.kind = SegmentKind::Gpu;
        base.packet = awaited;
        emit(base, std::max(lo, target.t0));

        const int64_t queued = target.queued ? target.queued : target.t0;
        const MemoryWait* held = target.memoryWait < trace.graphics.memoryWaits.size() ? &trace.graphics.memoryWaits[target.memoryWait] : nullptr;
        const int64_t heldFrom = held ? std::max(held->t0, queued) : 0;
        while (cursor > lo)
        {
            if (held && cursor > heldFrom && cursor <= held->t1)
            {
                ChainSegment memory = base;
                memory.kind = SegmentKind::VideoMemory;
                memory.memoryWait = target.memoryWait;
                emit(memory, std::max(lo, heldFrom));
                continue;
            }
            auto next = std::ranges::partition_point(queue, [&](uint32_t i) { return all[i].t0 < cursor; });
            const GpuPacket* ahead = next == queue.begin() ? nullptr : &all[*std::prev(next)];
            const bool busy = ahead && ahead->t1 >= cursor;
            int64_t from = !ahead ? lo : std::max(lo, busy ? ahead->t0 : ahead->t1);
            if (held && cursor > held->t1) from = std::max(from, held->t1);
            ChainSegment segment = base;
            if (busy) segment.packet = *std::prev(next);
            if (cursor > queued) emit(segment, std::max(from, queued));
            // Before it was queued, only the work of its own process that was already running counts.
            else if (busy && ahead->process == target.process) emit(segment, from);
            else emitUnknown(segment, UnknownReason::NotSubmitted, from);
        }
    }
};

WakeChainWalker::WakeChainWalker(const Trace& trace, FrameNamer* namer, WakeChainOptions options)
    : state_(std::make_unique<State>(trace, namer, options)) {}
WakeChainWalker::~WakeChainWalker() = default;

WakeChain WakeChainWalker::walk(uint32_t thread, int64_t t0, int64_t t1)
{
    state_->chain = {};
    state_->chain.hops.push_back({ .thread = thread });
    state_->cursor = t1;
    state_->cover(0, t0);
    std::ranges::reverse(state_->chain.segments);
    return std::move(state_->chain);
}
}
