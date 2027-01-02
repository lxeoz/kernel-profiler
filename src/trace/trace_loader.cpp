#include "trace/trace_loader.h"
#include "base/event_sources.h"
#include "base/text.h"
#include "graphics/graphics_collector.h"
#include "trace/audio_events.h"
#include "trace/counter_reader.h"
#include "trace/directory.h"
#include "trace/environment_event.h"
#include "trace/etl_reader.h"
#include "trace/event_relay.h"
#include "trace/file_calls.h"
#include "trace/file_names.h"
#include "trace/gpu_readings.h"
#include "trace/graphics_state.h"
#include "trace/image_map.h"
#include "trace/interrupt_timeline.h"
#include "trace/io_tracker.h"
#include "trace/kernel_events.h"
#include "trace/network_events.h"
#include "trace/packed_names_event.h"
#include "trace/piece_event.h"
#include "trace/pipeline_events.h"
#include "trace/focus_events.h"
#include "trace/priority_events.h"
#include "trace/schedule_builder.h"
#include "trace/stack_matcher.h"
#include "trace/stack_table.h"
#include "trace/system_events.h"
#include "trace/user_events.h"

#include <algorithm>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>

namespace kprof
{
namespace
{
constexpr uint32_t kDefaultInterval = 10000;    // 1 ms, the Windows default

EventType typeOf(const EVENT_RECORD& record)
{
    return classifyEvent(record.EventHeader.ProviderId, record.EventHeader.EventDescriptor.Opcode);
}

Payload payloadOf(const EVENT_RECORD& record)
{
    return { static_cast<const uint8_t*>(record.UserData), record.UserDataLength };
}

// FILETIME to milliseconds since 1970; 0 if the date is not valid.
int64_t unixMs(int64_t fileTime)
{
    constexpr int64_t kEpoch = 116'444'736'000'000'000;     // 1970 in units of 100 ns since 1601
    return fileTime > kEpoch ? (fileTime - kEpoch) / 10'000 : 0;
}

int64_t timeOf(const EVENT_RECORD& record) { return record.EventHeader.TimeStamp.QuadPart; }

// ---- First pass ------------------------------------------------------------

// What has to be known before interpreting the activity: which processes, threads and images there
// were (the event that explains an address may come after it), and how each CPU starts.
struct Outline
{
    struct Cpu
    {
        int64_t firstEvent = 0;             // 0 = no activity
        int64_t firstSwitch = 0;            // 0 = no context switches
        uint32_t occupantTid = 0;           // the thread that occupied it at the start; idle by default
        int64_t occupantSeen = 0;
    };

    Directory directory;
    ImageMap images;
    FileNames files;                        // for now, only which ones are wanted
    std::vector<Cpu> cpus;
    EnvironmentList environment;
    std::vector<std::pair<int64_t, ServiceEntry>> services;     // with the time at which they were listed
    Pc pc;
    std::optional<Piece> piece;
    CounterOutline counters;
    int64_t sessionStart = 0;
    uint16_t session = 0;                   // the one that recorded the activity: a snapshot also has events of another
    uint32_t interval100ns = 0;
    bool mixedIntervals = false;

    void onEvent(const EVENT_RECORD& record)
    {
        int64_t time = timeOf(record);
        if (!sessionStart) sessionStart = time, session = record.BufferContext.LoggerId;
        EventType type = typeOf(record);
        // The other session is only there to list what already existed. While both were open, both
        // logged every start and end: the second copy would look like an id used again.
        if (record.BufferContext.LoggerId != session && (type.phase == Phase::Start || type.phase == Phase::End)) return;
        Payload data = payloadOf(record);
        switch (type.kind)
        {
        case EventKind::Process:
            if (auto event = decodeProcess(data, record.EventHeader.EventDescriptor.Version))
            {
                directory.onProcess(*event, type.phase, time);
                if (type.phase == Phase::End) images.unloadAll(event->pid, time);
            }
            break;
        case EventKind::Thread:
            if (auto event = decodeThread(data, record.EventHeader.EventDescriptor.Version)) directory.onThread(*event, type.phase, time);
            break;
        case EventKind::Image:
            if (auto event = decodeImage(data)) images.record(*event, type.phase, time);
            break;
        case EventKind::SampleInterval:
            if (auto interval = decodeSampleInterval(data)) onInterval(*interval);
            else if (auto source = decodeCounterSource(data)) counters.onSource(std::move(*source));
            break;
        case EventKind::CounterNames:
            counters.onNames(decodeCounterNames(data));
            break;
        case EventKind::CounterStatus:
            if (auto status = decodeCounterStatus(data)) counters.onStatus(*status);
            break;
        case EventKind::Stack:
            if (auto owner = decodeStackOwner(data)) directory.hint(owner->tid, owner->pid);
            break;
        case EventKind::ContextSwitch:
        {
            Cpu& cpu = activeCpu(record, time);
            if (cpu.firstSwitch) break;
            if (auto event = decodeContextSwitch(data))
            {
                cpu.firstSwitch = cpu.occupantSeen = time;
                cpu.occupantTid = event->oldTid;    // the thread that leaves had been there since the start
            }
            break;
        }
        case EventKind::Sample:
        {
            // Without context switches, the CPU belonged to the thread sampled on it all the time.
            Cpu& cpu = activeCpu(record, time);
            if (cpu.occupantSeen) break;
            if (auto event = decodeSample(data)) cpu.occupantTid = event->tid, cpu.occupantSeen = time;
            break;
        }
        case EventKind::ReadyThread:
        case EventKind::Dpc:
        case EventKind::Isr:
            activeCpu(record, time);
            break;
        case EventKind::DiskRead:
        case EventKind::DiskWrite:
            if (auto event = decodeDisk(data)) files.want(event->file);
            break;
        case EventKind::HardFault:
            if (auto event = decodeHardFault(data)) files.want(event->file);
            break;
        case EventKind::FileCallStart:
            if (auto event = decodeFileCall(data, record.EventHeader.EventDescriptor.Opcode)) files.want(event->key);
            break;
        case EventKind::Other:
            if (isEnvironmentEvent(record.EventHeader.ProviderId, record.EventHeader.EventDescriptor.Id))
                if (auto list = decodeEnvironment(data); !list.empty()) environment = std::move(list);
            if (record.EventHeader.ProviderId == source::OwnPiece && record.EventHeader.EventDescriptor.Id == kPieceEvent.Id) piece = decodePiece(data);
            if (isServicesEvent(record.EventHeader.ProviderId, record.EventHeader.EventDescriptor.Id))
                for (ServiceEntry& service : decodeServices(data)) services.emplace_back(time, std::move(service));
            images.managed().onEvent(record);
            break;
        default:
            break;
        }
    }

    void finish(uint32_t cpuCount, int64_t frequency)
    {
        // In a snapshot they come from another session, whose events are all read after the rest: only now is every process known.
        for (const auto& [time, service] : services) directory.onService(service.pid, service.name, time);
        images.finish(frequency);
        directory.finish(&images);
        counters.finish(environment);
        cpus.resize(cpuCount);
        pc = takePc(environment, cpuCount);
    }

    std::optional<int64_t> firstSwitch() const
    {
        std::optional<int64_t> first;
        for (const Cpu& cpu : cpus)
            if (cpu.firstSwitch && (!first || cpu.firstSwitch < *first)) first = cpu.firstSwitch;
        return first;
    }

    // In a circular capture the oldest data is overwritten, and the events of each CPU start at a
    // different time. From this one on, those of all CPUs are there.
    int64_t allCpusSince() const
    {
        int64_t since = 0;
        for (const Cpu& cpu : cpus) since = std::max(since, cpu.firstEvent);
        return since;
    }

private:
    void onInterval(uint32_t interval)
    {
        // A recording moves the interval by 0.1 us and puts it back just to have it logged: that is not a change.
        constexpr double kSame = 1.01;
        const auto [low, high] = std::minmax(interval, interval100ns ? interval100ns : interval);
        mixedIntervals |= high > low + 1 && (double)high > (double)low * kSame;
        interval100ns = interval;
    }

    Cpu& activeCpu(const EVENT_RECORD& record, int64_t time)
    {
        uint32_t index = GetEventProcessorIndex(&record);
        if (index >= cpus.size()) cpus.resize((size_t)index + 1);
        if (!cpus[index].firstEvent) cpus[index].firstEvent = time;
        return cpus[index];
    }
};

// ---- Second pass -----------------------------------------------------------

class TraceBuilder
{
public:
    TraceBuilder(Outline outline, const TRACE_LOGFILE_HEADER& header, FileEnd end)
        : directory_(std::move(outline.directory)), images_(std::move(outline.images)), files_(std::move(outline.files)), stacks_(images_),
          graphics_(header.PerfFreq.QuadPart), audio_(header.PerfFreq.QuadPart),
          counters_(std::move(outline.counters), header.NumberOfProcessors, header.PerfFreq.QuadPart), sessionStart_(outline.sessionStart)
    {
        trace_.frequency = header.PerfFreq.QuadPart;
        trace_.cpus = header.NumberOfProcessors;
        trace_.eventsLost = header.EventsLost;
        trace_.buffersLost = header.BuffersLost;
        trace_.fileEnd = end;
        trace_.interval100ns = outline.interval100ns;
        trace_.mixedIntervals = outline.mixedIntervals;
        trace_.environment = std::move(outline.environment);
        files_.useDrives(trace_.environment);
        trace_.pc = std::move(outline.pc);
        // In a capture that does not say how large the groups are, they are only known for sure if all of them are full.
        constexpr uint32_t kLargest = 64;
        if (!trace_.pc.processor.groups.empty()) system_.useGroups(trace_.pc.processor.groups);
        else if (trace_.cpus > kLargest && trace_.cpus % kLargest == 0) system_.useGroups(std::vector<uint32_t>(trace_.cpus / kLargest, kLargest));

        constexpr ULONG kCircular = EVENT_TRACE_BUFFERING_MODE | EVENT_TRACE_FILE_MODE_CIRCULAR;
        trace_.startedAt = unixMs(header.StartTime.QuadPart);
        trace_.piece = outline.piece;
        if (trace_.piece || (header.LogFileMode & kCircular))
        {
            trace_.start = begin_ = trace_.piece ? trace_.piece->t0 : outline.allCpusSince();
            // The date is that of the start of the session, which may have been recording for hours. Its
            // first event, the one that describes the file, has that same time and is never overwritten.
            if (trace_.startedAt && begin_ > sessionStart_)
                trace_.startedAt += (int64_t)((double)(begin_ - sessionStart_) / (double)trace_.frequency * 1000);
        }

        // Without a single context switch, scheduling was not recorded.
        if (auto firstSwitch = outline.firstSwitch())
        {
            std::vector<uint32_t> occupants;
            for (const Outline::Cpu& cpu : outline.cpus)
                occupants.push_back(directory_.threadAt(cpu.occupantTid, cpu.occupantSeen));
            schedule_.emplace(begin_ ? begin_ : *firstSwitch, occupants);
        }
    }

    void onEvent(EVENT_RECORD& record)
    {
        int64_t time = timeOf(record);
        uint32_t cpu = GetEventProcessorIndex(&record);
        if (cpu >= trace_.cpus) return;
        EventType type = typeOf(record);
        Payload data = payloadOf(record);
        switch (type.kind)
        {
        case EventKind::Sample:
            if (auto event = decodeSample(data)) onSample(*event, time, cpu);
            if (time >= begin_) counters_.onEvent(record, cpu, time);
            break;
        case EventKind::CounterSample:
            if (auto event = decodeCounterSample(data); event && time >= begin_ && counters_.wants(*event)) onCounterSample(*event, time, cpu);
            break;
        case EventKind::Stack:
            if (auto event = decodeStack(data, addresses_)) onStack(*event, cpu);
            break;
        case EventKind::ContextSwitch:
            if (auto event = decodeContextSwitch(data)) onSwitch(*event, time, cpu);
            if (time >= begin_) counters_.onEvent(record, cpu, time);
            break;
        case EventKind::ReadyThread:
            if (auto event = decodeReadyThread(data)) onReady(*event, time, cpu);
            break;
        case EventKind::Dpc:
        case EventKind::Isr:
            if (auto event = decodeInterrupt(data)) onInterrupt(*event, time, cpu, type.kind == EventKind::Isr);
            break;
        case EventKind::DiskReadStart:
        case EventKind::DiskWriteStart:
        case EventKind::DiskFlushStart:
            if (auto event = decodeDiskStart(data))
            {
                IoKind kind = type.kind == EventKind::DiskReadStart ? IoKind::Read : type.kind == EventKind::DiskWriteStart ? IoKind::Write : IoKind::Flush;
                io_.onDiskStart(event->irp, time, requester(event->tid, time), kind);
            }
            break;
        case EventKind::DiskRead:
        case EventKind::DiskWrite:
            if (auto event = decodeDisk(data); event && time >= begin_)
            {
                IoKind kind = type.kind == EventKind::DiskRead ? IoKind::Read : IoKind::Write;
                io_.onDiskEnd(event->irp, time, event->duration, requester(event->tid, time), event->bytes, kind, { event->file, event->disk });
            }
            break;
        case EventKind::DiskFlush:
            if (auto event = decodeDiskFlush(data); event && time >= begin_)
                io_.onDiskEnd(event->irp, time, event->duration, requester(event->tid, time), 0, IoKind::Flush, { 0, event->disk });
            break;
        case EventKind::FileName:
            if (auto event = decodeFileName(data)) files_.onName(event->key, std::move(event->path), time, type.phase == Phase::End);
            break;
        case EventKind::HardFault:
            if (auto event = decodeHardFault(data); event && time >= begin_)
                io_.onHardFault(std::max(event->begin, sessionStart_), time, requester(event->tid, time), event->bytes, event->file);
            break;
        case EventKind::FileCallStart:
            if (auto event = decodeFileCall(data, record.EventHeader.EventDescriptor.Opcode); event && time >= begin_)
            {
                const uint32_t thread = requester(event->tid, time);
                fileCalls_.onStart(std::move(*event), time, thread, files_);
            }
            break;
        case EventKind::FileCallEnd:
            if (auto event = decodeFileCallEnd(data)) fileCalls_.onEnd(*event, time);
            break;
        case EventKind::MemoryRequest:
            if (auto event = decodeMemoryRequest(data); event && time >= begin_) onMemoryRequest(*event, time, cpu);
            break;
        case EventKind::ProcessMemory: system_.onProcessMemory(data, time); break;
        case EventKind::Other:
            if (GraphicsCollector::wants(record.EventHeader.ProviderId)) graphics_.onEvent(record);
            else if (auto inside = decodeGraphicsState(record))
            {
                graphics_.onEvent(*inside);
                gpus_.onEvent(*inside);
                break;
            }
            if (isWindowsEvent(record.EventHeader.ProviderId, record.EventHeader.EventDescriptor.Id))
            {
                for (WindowPlace& window : decodeWindows(data)) window.time = time, trace_.pc.windows.push_back(window);
                break;
            }
            if (record.EventHeader.ProviderId == source::Win32k && record.EventHeader.EventDescriptor.Id == kFocusChangeId)
            {
                if (const auto change = decodeFocusChange(data, time)) focus_.push_back(*change);
                break;
            }
            system_.onEvent(record);
            network_.onEvent(record);
            user_.onEvent(record);
            names_.onEvent(record);
            audio_.onEvent(record);
            pipelines_.onEvent(record);
            priorities_.onEvent(record);
            gpus_.onEvent(record);
            break;
        default:
            break;
        }
    }

    Result<Trace> finish(const std::stop_token& stop)
    {
        // Each step is short, but all of them together are not in a long capture: check between them.
        void (TraceBuilder::*const steps[])() =
            { &TraceBuilder::finishInterrupts, &TraceBuilder::finishGraphics, &TraceBuilder::finishSystem, &TraceBuilder::finishAudio, &TraceBuilder::finishPipelines, &TraceBuilder::finishPriorities, &TraceBuilder::finishFocus, &TraceBuilder::finishSchedule };
        for (auto step : steps)
        {
            if (stop.stop_requested()) return loadCancelled();
            (this->*step)();
        }
        if (!trace_.interval100ns || trace_.mixedIntervals) trace_.interval100ns = estimateInterval();
        trace_.counters = counters_.finish();
        trace_.modules = images_.takeModules();
        trace_.managedFunctions = images_.managed().takeNames();
        for (std::string& name : trace_.managedFunctions) name.insert(0, std::string(kManagedModule) + "!");
        trace_.packedNames = names_.take(trace_.modules);
        trace_.stacks = stacks_.take();
        trace_.processes = std::move(directory_.processes);
        trace_.threads = std::move(directory_.threads);
        return std::move(trace_);
    }

private:
    void extendRange(int64_t time)
    {
        if (!trace_.start) trace_.start = time;
        trace_.start = std::min(trace_.start, time);
        trace_.end = std::max(trace_.end, time);
    }

    void onSample(const SampleEvent& event, int64_t time, uint32_t cpu)
    {
        if (time < begin_) return;
        extendRange(time);
        uint32_t thread = directory_.threadAt(event.tid, time);
        uint32_t pid = directory_.processes[directory_.threads[thread].process].pid;
        matcher_.expect(event.tid, cpu, { time, (uint32_t)trace_.samples.size(), StackOwner::Sample });
        trace_.samples.push_back({ time, thread, cpu, images_.resolve(pid, event.ip, time) });
    }

    void onCounterSample(const CounterSampleEvent& event, int64_t time, uint32_t cpu)
    {
        const uint32_t thread = directory_.threadAt(event.tid, time);
        const uint32_t pid = directory_.processes[directory_.threads[thread].process].pid;
        counters_.addSample({ time, thread, cpu, images_.resolve(pid, event.ip, time) });
    }

    void onSwitch(const SwitchEvent& event, int64_t time, uint32_t cpu)
    {
        // A damaged trace can have switches that the first pass did not count, such as those at time 0.
        if (!schedule_) return;
        uint32_t oldThread = directory_.threadAt(event.oldTid, time), newThread = directory_.threadAt(event.newTid, time);
        uint32_t run = schedule_->onSwitch({ cpu, time, oldThread, newThread, event.oldPriority, event.newPriority,
            event.oldEnd, event.waitReason, event.oldTid == 0 ? event.idleState : (uint8_t)0 });
        if (run == kNoIndex) return;
        extendRange(time);
        ++directory_.threads[newThread].switchesIn;
        // Idle threads do not wait anywhere: no stack comes for them.
        if (event.newTid != 0) matcher_.expect(event.newTid, cpu, { time, run, StackOwner::Run });
    }

    void onReady(const ReadyEvent& event, int64_t time, uint32_t cpu)
    {
        if (event.tid == 0 || time < begin_ || !schedule_) return;
        uint32_t wake = schedule_->onReady(cpu, time, directory_.threadAt(event.tid, time), event.inDpc);
        // The stack event has the thread that was running, also when a DPC did the waking.
        uint32_t running = directory_.threads[schedule_->runningOn(cpu)].tid;
        matcher_.expect(running, cpu, { time, wake, StackOwner::Wake, event.inDpc });
    }

    void onMemoryRequest(const MemoryRequestEvent& event, int64_t time, uint32_t cpu)
    {
        if (!event.commits && !event.frees) return;     // it only reserves addresses, which use no memory
        MemoryRequest request{ .time = time, .address = event.address, .bytes = event.bytes, .process = directory_.processAt(event.pid, time), .freed = event.frees };
        // The event does not say the thread, only the process that gets the memory.
        if (schedule_ && !event.frees)
        {
            request.thread = schedule_->runningOn(cpu);
            matcher_.expect(directory_.threads[request.thread].tid, cpu, { time, (uint32_t)trace_.memoryRequests.size(), StackOwner::MemoryRequest });
        }
        trace_.memoryRequests.push_back(request);
    }

    // The kernel part arrives immediately, and the user part on the return to user mode. The latter may
    // have kernel frames in the middle (a window calling back into the program) that must keep their
    // place, so the stack is split at the first user frame.
    void onStack(const StackEvent& event, uint32_t cpu)
    {
        if (event.time < begin_) return;        // its event was not counted either
        bool matched = false;
        auto split = std::ranges::find_if_not(event.addresses, isKernelAddress);
        const std::span kernel(event.addresses.begin(), split), user(split, event.addresses.end());
        if (!kernel.empty())
        {
            if (StackMatcher::Entry* entry = matcher_.kernelPart(event.tid, cpu, event.time))
            {
                matched = true;
                if (entry->kernelStack < 0)
                {
                    entry->kernelStack = stacks_.intern(event.pid, event.time, kernel);
                    if (entry->owner == StackOwner::Sample) trace_.samples[entry->index].kernelStack = entry->kernelStack;
                    else setStack(*entry, entry->kernelStack);
                }
                if (user.empty() && (event.tid == 0 || event.pid == kSystemProcess)) matcher_.settle(event.tid, cpu, entry);
            }
        }
        if (!user.empty())
        {
            auto entries = matcher_.userPart(event.tid, cpu, event.time);
            matched |= !entries.empty();
            int32_t stack = entries.empty() ? -1 : stacks_.intern(event.pid, event.time, user);
            for (const StackMatcher::Entry& entry : entries)
            {
                if (entry.kernelOnly) continue;
                if (entry.owner == StackOwner::Sample) trace_.samples[entry.index].userStack = stack;
                else setStack(entry, entry.kernelStack < 0 ? stack : stacks_.join(entry.kernelStack, stack));
            }
        }
        trace_.orphanStacks += !matched;
    }

    void setStack(const StackMatcher::Entry& entry, int32_t stack)
    {
        if (entry.owner == StackOwner::Run) schedule_->setRunStack(entry.index, stack);
        else if (entry.owner == StackOwner::Wake) schedule_->setWakeStack(entry.index, stack);
        else trace_.memoryRequests[entry.index].stack = stack;
    }

    void onInterrupt(const InterruptEvent& event, int64_t time, uint32_t cpu, bool isr)
    {
        // The event carries the start, which may be 0 or from before the session: count only from there.
        const int64_t begin = std::max({ event.begin, sessionStart_, begin_ });
        if (begin > time) return;
        trace_.interrupts.push_back({ begin, time, 0, images_.resolve(0, event.routine, time), cpu, isr });
    }

    uint32_t requester(uint32_t tid, int64_t time)
    {
        return tid == Directory::kUnknownId ? kNoIndex : directory_.threadAt(tid, time);
    }

    void finishInterrupts()
    {
        // An event with a wrong time delays those that follow it in its buffer. The samples can be moved because their stacks are already set.
        if (!std::ranges::is_sorted(trace_.samples, {}, &Sample::time)) std::ranges::stable_sort(trace_.samples, {}, &Sample::time);
        computeNesting(trace_.interrupts);
        flagSamplesInInterrupts(trace_.samples, trace_.interrupts);
    }

    void finishSchedule()
    {
        if (schedule_)
        {
            uint32_t unknown = schedule_->missedSwitches() ? directory_.threadAt(Directory::kUnknownId, trace_.end) : kNoIndex;
            trace_.schedule = schedule_->finish(trace_.end, (uint32_t)directory_.threads.size(), unknown, trace_.interrupts);
            schedule_.reset();
            summarizeThreads(trace_.schedule, directory_.threads);
        }
        trace_.schedule.io = io_.finish(trace_.end, !trace_.complete(), files_);
        trace_.fileCalls = fileCalls_.finish(trace_.end, !trace_.complete(), files_);
        trace_.files = std::move(files_.paths);
        trace_.fileNames = files_.any();
    }

    void finishGraphics()
    {
        Graphics& graphics = trace_.graphics = graphics_.finish(begin_);
        // The GPU never works for the idle process: PID 0 means that the owner is unknown.
        auto processAt = [&](uint32_t pid, int64_t time) { return directory_.processAt(pid ? pid : Directory::kUnknownId, time); };
        for (GameFrame& frame : graphics.frames)
        {
            uint32_t pid = frame.process;
            if (pid) directory_.hint(frame.thread, pid);
            frame.process = processAt(pid, frame.presentStart);
            frame.thread = directory_.threadAt(frame.thread ? frame.thread : Directory::kUnknownId, frame.presentStart);
        }
        for (GpuPacket& packet : graphics.packets)
            packet.process = processAt(packet.process, packet.queued ? packet.queued : packet.t0);
        for (MemoryWait& wait : graphics.memoryWaits)
        {
            const bool thread = wait.thread != MemoryWait::kNone;
            if (thread && wait.process) directory_.hint(wait.thread, wait.process);
            wait.process = processAt(wait.process, wait.t0);
            if (thread) wait.thread = directory_.threadAt(wait.thread, wait.t0);
        }
        for (GameMarker& marker : graphics.markers) marker.process = processAt(marker.process, marker.time);
    }

    void finishSystem()
    {
        // Nothing before begin_ is left out: a state from before, such as a parked core, still holds.
        trace_.system = system_.take(trace_.frequency, trace_.cpus);
        for (VideoMemoryReading& reading : trace_.system.videoMemory) reading.process = directory_.processAt(reading.process, reading.time);
        for (ProcessMemoryReading& reading : trace_.system.processMemory) reading.process = directory_.processAt(reading.process, reading.time);
        trace_.system.gpus = gpus_.take(trace_.graphics, trace_.end);
        finishPc();
        trace_.network = network_.take(begin_);
        // PID 0: the connection no longer belonged to any program.
        for (NetworkTraffic& t : trace_.network.traffic) t.process = directory_.processAt(t.process ? t.process : Directory::kUnknownId, t.time);
        trace_.input = user_.takeInput(begin_);
        for (InputReading& reading : trace_.input.readings) reading.process = directory_.processAt(reading.process, reading.seen);
        trace_.marks = user_.takeMarks(std::max(begin_, trace_.start));
        std::ranges::stable_sort(trace_.memoryRequests, {}, &MemoryRequest::time);
    }

    // The settings identify each graphics card by its LUID, and the events by an address of the kernel.
    void finishPc()
    {
        std::map<uint64_t, uint64_t> byLuid = gpus_.adapters();
        const std::set<uint64_t> working = workingAdapters(trace_.graphics);
        // If no event named them but there is only one card, there is no doubt.
        if (byLuid.empty() && trace_.pc.cards.size() == 1 && working.size() == 1) byLuid[trace_.pc.cards[0].luid] = *working.begin();
        for (GraphicsAdapter& card : trace_.pc.cards)
            if (const auto known = byLuid.find(card.luid); known != byLuid.end()) card.adapter = known->second;
        for (ScreenOutput& output : trace_.graphics.outputs)
            for (const auto& [luid, adapter] : byLuid)
                if (adapter == output.adapter) output.luid = luid;
        for (WindowPlace& window : trace_.pc.windows) window.process = directory_.processAt(window.process, window.time);
        std::ranges::stable_sort(trace_.pc.windows, {}, &WindowPlace::time);
    }

    bool isOn(std::string_view setting) const
    {
        const std::string* value = trace_.setting(setting);
        return value && *value == "on";
    }

    void finishAudio()
    {
        trace_.audio = audio_.take(begin_);
        // With nothing playing there are no events, and only the setting tells that it was being recorded.
        trace_.audio.recorded = !trace_.audio.streams.empty() || isOn("capture_audio");
        auto name = [&](uint32_t& process, int64_t time) { process = process ? directory_.processAt(process, time) : kNoIndex; };
        for (AudioStream& stream : trace_.audio.streams) name(stream.process, stream.t0);
        for (AudioGap& gap : trace_.audio.gaps) name(gap.process, gap.t0);
    }

    void finishPipelines()
    {
        trace_.pipelines = pipelines_.take(begin_, trace_.end, !trace_.complete());
        Pipelines& pipelines = trace_.pipelines;
        // Most programs create none for minutes, and only the setting tells that it was being recorded.
        pipelines.recorded = !pipelines.builds.empty() || isOn("capture_pipelines");
        for (PipelineBuild& build : pipelines.builds)
        {
            directory_.hint(build.thread, build.process);
            build.process = directory_.processAt(build.process, build.t0);
            build.thread = directory_.threadAt(build.thread, build.t0);
            // If the program is closed halfway through, there is no end.
            build.t1 = std::max(build.t0, std::min(build.t1, directory_.threads[build.thread].t1));
        }
    }

    // The threads of the kernel and of the virtual machines are those of drivers, which also set their priority from timers that interrupt
    // whatever is running, and Windows records no interrupt for those.
    static bool belongsToDrivers(const Process& process) { return process.pid == kSystemProcess || startsWithNoCase(widen(process.name), L"vmmem"); }

    void finishPriorities()
    {
        Priorities& priorities = trace_.priorities;
        priorities.recorded = !priorities_.changes.empty() || isOn("capture_priorities");
        priorities.multimediaRecorded = !priorities_.multimedia.empty() || isOn("capture_mmcss");
        std::erase_if(priorities_.changes, [&](const PriorityEvents::Change& change) { return change.time < begin_; });
        // Drivers also set priorities while they interrupt whatever is running, which then has nothing to do with it. With events
        // missing there is no telling whether that is what happened.
        std::optional<InterruptTimes> interrupts;
        if (trace_.complete() && !priorities_.changes.empty()) interrupts.emplace(trace_.interrupts);
        for (const auto& [time, event, cpu, runningPid, runningTid] : priorities_.changes)
        {
            directory_.hint(event.tid, event.pid);
            PriorityChange change{ .time = time, .thread = directory_.threadAt(event.tid, time), .before = event.before, .now = event.now };
            const bool byDrivers = belongsToDrivers(directory_.processes[directory_.threads[change.thread].process]);
            if (interrupts && runningTid && !byDrivers && !interrupts->inside(cpu, time))
            {
                directory_.hint(runningTid, runningPid);
                change.by = directory_.threadAt(runningTid, time);
            }
            priorities.changes.push_back(change);
        }
        // Nothing before begin_ is left out: a thread that had joined is still in.
        for (auto& [time, event, joined] : priorities_.multimedia)
            priorities.multimedia.push_back({ .time = time, .thread = directory_.threadAt(event.tid, time), .joined = joined, .task = std::move(event.task) });
        std::ranges::stable_sort(priorities.changes, {}, &PriorityChange::time);
        std::ranges::stable_sort(priorities.multimedia, {}, &MultimediaChange::time);
        priorities_ = {};
    }

    void finishFocus()
    {
        const auto program = [&](uint32_t pid, int64_t time) { return pid ? directory_.processAt(pid, time) : kNoIndex; };
        for (const FocusEvent& event : focus_) trace_.focus.push_back({ event.time, program(event.before, event.time), program(event.now, event.time) });
        std::ranges::stable_sort(trace_.focus, {}, &FocusChange::time);
        focus_ = {};
    }

    // The interval event may have been overwritten, or there may be several: deduce it from the gap
    // between samples of the same CPU. It takes the most common gap and not the median, because a
    // sleeping CPU skips many samples.
    uint32_t estimateInterval() const
    {
        constexpr size_t kEnough = 100;
        constexpr double kJitter = 1.05;
        std::vector<int64_t> last(trace_.cpus), gaps;
        for (const Sample& sample : trace_.samples)
        {
            int64_t previous = std::exchange(last[sample.cpu], sample.time);
            if (previous && sample.time > previous) gaps.push_back(sample.time - previous);
        }
        if (gaps.size() < kEnough) return kDefaultInterval;

        // Center of the most populated window, with a width proportional to the gap itself.
        std::ranges::sort(gaps);
        size_t middle = 0, most = 0;
        for (size_t first = 0, end = 0; first < gaps.size(); ++first)
        {
            while (end < gaps.size() && (double)gaps[end] <= (double)gaps[first] * kJitter) ++end;
            if (end - first > most) most = end - first, middle = first + most / 2;
        }
        return (uint32_t)std::clamp((double)gaps[middle] * 1e7 / (double)trace_.frequency, 1.0, 1e9);
    }

    Trace trace_;
    Directory directory_;
    ImageMap images_;
    FileNames files_;
    StackTable stacks_;                         // uses images_
    StackMatcher matcher_;
    std::vector<uint64_t> addresses_;           // of the last stack
    std::optional<ScheduleBuilder> schedule_;   // empty if there are no context switches
    IoTracker io_;
    FileCallTracker fileCalls_;
    GraphicsCollector graphics_;
    SystemEvents system_;
    NetworkEvents network_;
    UserEvents user_;
    PackedNamesReader names_;
    AudioEvents audio_;
    PipelineEvents pipelines_;
    PriorityEvents priorities_;
    std::vector<FocusEvent> focus_;
    GpuReadings gpus_;
    CounterReader counters_;
    int64_t sessionStart_;
    int64_t begin_ = 0;                         // anything before it is incomplete; 0 if the capture is complete
};
}

Result<Trace> loadTrace(const std::filesystem::path& file, const LoadOptions& options)
{
    // The second pass does almost all the work.
    constexpr double kFirstPass = 0.25, kBothPasses = 0.95;
    auto report = [&](double done) { if (options.progress) options.progress(done); };

    std::error_code unknown;
    const uint64_t size = std::filesystem::file_size(file, unknown);
    auto outline = std::make_unique<Outline>();
    auto header = readEtl(file, [&](EVENT_RECORD& record) { outline->onEvent(record); },
        [&](double done) { report(done * kFirstPass); }, options.stop);
    if (!header) return std::unexpected(header.error());
    outline->finish(header->NumberOfProcessors, header->PerfFreq.QuadPart);

    TraceBuilder builder(std::move(*outline), *header, unknown ? FileEnd::Complete : fileEnd(*header, size));
    EventRelay relay([&](EVENT_RECORD& record) { builder.onEvent(record); });
    header = readEtl(file, [&](EVENT_RECORD& record) { relay.post(record); },
        [&](double done) { report(kFirstPass + done * (kBothPasses - kFirstPass)); }, options.stop);
    if (!header) return std::unexpected(header.error());

    Result<Trace> trace = fail("");
    try
    {
        relay.finish();
        trace = builder.finish(options.stop);
    }
    catch (const std::exception& e) { return fail("Could not process the trace: " + std::string(e.what())); }
    if (trace && trace->samples.empty()) return fail("The trace has no CPU samples.");
    report(1);
    return trace;
}
}
