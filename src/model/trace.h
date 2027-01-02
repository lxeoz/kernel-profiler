#pragma once
#include "model/activity.h"
#include "model/audio.h"
#include "model/counters.h"
#include "model/graphics.h"
#include "model/network.h"
#include "model/packed_names.h"
#include "model/pc.h"
#include "model/pipelines.h"
#include "model/priorities.h"
#include "model/window_focus.h"
#include "model/schedule.h"
#include "model/system.h"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A capture after it is loaded. It is the contract between the code that loads captures and the code that analyzes or shows
// them, so it has no logic and does not depend on Windows.
namespace kprof
{
// A resolved address: index into Trace::modules in the high 32 bits, RVA in the low 32.
using Frame = uint64_t;
// Without a known module, the low bits only say where the code was: 1 = kernel, 0 = user (such as JIT code). From kFirstManaged
// on, they are an index into Trace::managedFunctions: code that .NET compiled while running.
constexpr uint32_t kNoModule = 0xFFFFFFFF;
constexpr uint32_t kFirstManaged = 2;
inline constexpr char kManagedModule[] = ".NET";        // takes the place of the module in those names
inline uint32_t frameModule(Frame f) { return (uint32_t)(f >> 32); }
inline uint32_t frameRva(Frame f) { return (uint32_t)f; }

inline bool isManaged(Frame f) { return frameModule(f) == kNoModule && frameRva(f) >= kFirstManaged; }
inline Frame managedFrame(uint32_t function) { return ((Frame)kNoModule << 32) | (kFirstManaged + function); }

struct Module
{
    std::wstring path;          // exactly as the kernel gives it
    uint32_t timeDateStamp = 0;
    uint32_t size = 0;
};

struct Process
{
    uint32_t pid = 0;
    std::string name;
    int64_t t0 = 0, t1 = INT64_MAX;
    uint32_t parent = 0;        // PID of the process that started it; 0 = unknown. If that one ended, its PID may belong to another
    bool started = false, ended = false;    // during the recording
    uint32_t exitCode = 0;      // only if it ended
    std::vector<std::string> services;      // the Windows services in it, by the name that Windows shows; empty also if unknown
};

struct Thread
{
    uint32_t tid = 0;           // UINT32_MAX = stands for time whose owner is unknown because of lost events
    uint32_t process = 0;       // index into Trace::processes
    int64_t t0 = 0, t1 = INT64_MAX;
    std::string name;
    // What Windows says of the thread when it lists it: the first time, when it is created or the recording starts, and the
    // last one, when it ends or the recording does. If they differ, it changed meanwhile, without saying when.
    std::optional<int8_t> basePriority, lastBasePriority;   // nullopt = unknown
    uint64_t affinity = 0, lastAffinity = 0;    // the CPUs it may run on, as bits within its processor group; 0 = unknown
    bool ranOutsideAffinity = false;    // it ran on a CPU that it does not include, so it was another one in between
    uint32_t startModule = kNoIndex;    // index into Trace::modules: the one with the function it starts in; kNoIndex = unknown
    uint32_t serviceTag = 0;    // number of the service it works for, within its process; 0 = none or unknown
    // Scheduling, in QPC ticks
    int64_t running = 0;
    uint32_t switchesIn = 0;
    uint32_t readyCount = 0;
    int64_t readyTotal = 0, readyMax = 0;
};

struct Sample
{
    int64_t time;
    uint32_t thread;            // index into Trace::threads
    uint32_t cpu;
    Frame ip;
    // Indices into Trace::stacks, leaf to root. Read kernelStack, then userStack; userStack
    // may contain kernel frames if there were callbacks (win32k).
    int32_t kernelStack = -1;
    int32_t userStack = -1;
    bool inInterrupt = false;   // the CPU was inside a DPC or ISR
};

struct Interrupt
{
    int64_t t0, t1;
    int64_t nested;             // time taken by other interrupts nested in this one
    Frame routine;
    uint32_t cpu;
    bool isr;
};

// How the file ends. If it is incomplete, each CPU stops at a different moment and what was still in memory is missing.
enum class FileEnd : uint8_t
{
    Complete,
    NeverClosed,    // still being recorded, or the recording was interrupted
    CutShort        // shorter than its header says, as in a copy that did not finish
};

// For a capture that was cut out of a longer one to share a single moment.
struct Piece
{
    int64_t t0 = 0, t1 = 0;     // of the piece
    int64_t whole = 0;          // length of the original capture, in ticks
    int64_t frame = 0;          // presentStart of the frame that it is about; 0 = none
    uint32_t pid = 0;           // of the program of that frame
};

constexpr uint32_t kSystemProcess = 4;      // PID of the process that owns the threads of the kernel and of the drivers

struct Trace
{
    std::vector<Module> modules;
    std::vector<std::string> managedFunctions;  // ".NET!Namespace.Type.Method", each name once
    std::vector<Process> processes;
    std::vector<Thread> threads;
    std::vector<std::vector<Frame>> stacks;
    std::vector<Sample> samples;
    std::vector<Interrupt> interrupts;
    Schedule schedule;
    Graphics graphics;
    // Full paths, with a drive letter if it was recorded. They can contain the name of the Windows user, so show only the name
    // of the file, and the rest on request.
    std::vector<std::wstring> files;
    bool fileNames = false;     // file names were recorded. If false, every file is unknown
    std::vector<FileCall> fileCalls;            // by t0
    std::vector<MemoryRequest> memoryRequests;  // by time
    Input input;
    std::vector<int64_t> marks;                 // when the user pressed the key to mark something they noticed, by time
    SystemState system;
    Network network;
    Audio audio;
    Pipelines pipelines;
    Priorities priorities;
    FocusChanges focus;
    Counters counters;
    // System configuration when it was recorded (key, value), in the order it was written.
    std::vector<std::pair<std::string, std::string>> environment;
    Pc pc;                                      // the parts of the configuration with a structure of their own. They are not in `environment`
    // By index into modules. Only in a copy that was saved with its names, and only for exactly the same files.
    std::map<uint32_t, PackedNames> packedNames;
    std::optional<Piece> piece;

    int64_t frequency = 0;      // ticks per second
    int64_t start = 0, end = 0;
    int64_t startedAt = 0;      // UTC time of the recording, in ms since 1970; 0 = unknown
    uint32_t cpus = 0;
    uint32_t interval100ns = 0; // sampling interval
    bool mixedIntervals = false;// the interval changed while recording, so samples cannot be converted to time
    uint32_t eventsLost = 0, buffersLost = 0;
    FileEnd fileEnd = FileEnd::Complete;
    uint64_t orphanStacks = 0;  // stacks whose event was not found

    // Index into processes of the process of a thread; kNoIndex if there is no such thread.
    uint32_t processOf(uint32_t thread) const { return thread < threads.size() ? threads[thread].process : kNoIndex; }
    // Value of an entry of `environment`; nullptr if it is not there.
    const std::string* setting(std::string_view key) const
    {
        for (const auto& [name, value] : environment)
            if (name == key) return &value;
        return nullptr;
    }

    bool complete() const { return !eventsLost && !buffersLost && fileEnd == FileEnd::Complete; }
    // So few lost events can spoil the explanation of one frame, but not of the whole capture.
    static constexpr uint32_t kFewLost = 3;
    bool nearlyComplete() const { return eventsLost <= kFewLost && !buffersLost && fileEnd == FileEnd::Complete; }
    double ms(int64_t ticks) const { return (double)ticks * 1000.0 / (double)frequency; }
    double seconds() const { return (double)(end - start) / (double)frequency; }
    double sampleMs() const { return interval100ns / 10000.0; }
};
}
