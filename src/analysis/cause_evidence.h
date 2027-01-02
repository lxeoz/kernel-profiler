#pragma once
#include "analysis/frame_blame.h"
#include "analysis/known_software.h"

#include <optional>
#include <set>
#include <unordered_map>

// What was behind a cause, beyond its category: which files the disk was busy with, and whether its
// code is of a recognizable kind (compiling shaders, an overlay...). Nothing is claimed without evidence.
namespace kprof
{
// Without its folders, which can contain the name of the user. "the disk itself" for what the file system
// keeps outside any file; empty for kNoIndex.
std::string fileName(const Trace& trace, uint32_t file);
std::string fileTitle(const Trace& trace, uint32_t file);       // with what it is, if known

// "Samsung SSD 980 (C:)" or "Disk 0"; empty for kNoIndex.
std::string diskTitle(const Trace& trace, uint32_t disk);

struct FileShare
{
    uint32_t file = kNoIndex;           // in Trace::files; kNoIndex stands for all the unknown ones
    uint32_t operations = 0;
    int64_t ticks = 0;                  // of the wait, not of the operations
};
// The files behind the disk, page fault and file system segments among those given. Longest first.
std::vector<FileShare> filesOf(const Trace& trace, const WakeChain& chain, std::span<const uint32_t> segments);
// "pakchunk12.pak", "mostly pakchunk12.pak", "pakchunk12.pak and 3 other files"; empty if unknown.
std::string filesText(const Trace& trace, std::span<const FileShare> files);

// How much video memory was requested in the waits for it among those given; 0 if it is not known.
uint64_t memoryAskedFor(const Trace& trace, const WakeChain& chain, std::span<const uint32_t> segments);

// The file system call during which the frame waited for something else, such as another thread. Index in
// Trace::fileCalls, or kNoIndex.
uint32_t callBehind(const SlowFrame& slow, const FrameCause& cause);
// "opening level.pak, which took 38.2 ms"
std::string callTitle(const Trace& trace, uint32_t call);

// What made a slow frame late, in one line: "Disk: pakchunk12.pak", "Waited for GameThread".
std::string mainCauseText(const Trace& trace, const SlowFrame& slow, FrameNamer& namer);

struct Recognition
{
    Activity activity = Activity::None;
    std::string text;                   // "Compiling shaders: 14 of 15 CPU samples were inside nvgpucomp64.dll (NVIDIA shader compiler)."
    bool direct = false;                // it comes from Direct3D and not from the names of functions
    bool cached = false;                // only for Shaders: they were already compiled and only had to be loaded
};

// Recognizes what a stack was doing. It remembers the stacks already read, so use one object for many causes.
class StackReader
{
public:
    StackReader(const Trace& trace, FrameNamer& namer);

    struct Hit
    {
        Activity activity = Activity::None;
        std::string what;               // the module or function that proves it
    };
    std::vector<Hit> read(const Sample& sample);
    std::vector<Hit> read(int32_t stack);

private:
    struct Stack
    {
        std::vector<Hit> hits;          // at most one per activity
        uint32_t working = kNoModule;   // the module at work, which is the first that is not basic Windows code; or kUnknownCode
    };
    const Stack& stack(int32_t index);
    Stack readFrames(std::span<const Frame> frames);
    void addHook(std::vector<Hit>& hits, uint32_t module) const;

    struct ModuleFacts
    {
        std::string name;
        const Known* known = nullptr;
        bool basic = false, functions = false;
    };
    const Trace& trace_;
    FrameNamer& namer_;
    std::vector<ModuleFacts> modules_;
    std::unordered_map<int32_t, Stack> stacks_;
};

// Adds up the evidence of one cause, in one frame or in all of those it appears in.
class CauseEvidence
{
public:
    CauseEvidence(const Trace& trace, StackReader& reader) : trace_(trace), reader_(reader) {}
    void add(const SlowFrame& slow, const FrameCause& cause);

    std::vector<FileShare> files() const;
    std::optional<Recognition> recognize() const;

private:
    std::optional<Recognition> creatingPipelines() const;

    struct Votes
    {
        int64_t total = 0;
        std::unordered_map<std::string, int64_t> byWhat;
    };
    using Ballot = std::unordered_map<Activity, Votes>;
    static std::optional<std::pair<Activity, std::string>> winner(const Ballot& ballot, int64_t total);
    static void vote(Ballot& ballot, const std::vector<StackReader::Hit>& hits, int64_t weight);

    const Trace& trace_;
    StackReader& reader_;
    const Known* owner_ = nullptr;      // the program, driver or special thread responsible
    std::unordered_map<uint32_t, FileShare> files_;
    Ballot samples_, waits_;
    int64_t sampled_ = 0, waited_ = 0;
    int64_t excess_ = 0, inPipelines_ = 0;
    std::set<uint32_t> pipelines_;
};
// Evidence of the cause from every slow frame that has it, except where it is only a consequence.
CauseEvidence evidenceOf(const Trace& trace, const SequenceBlame& blame, const CauseTotal& total, StackReader& reader);
}
