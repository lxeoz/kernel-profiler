#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

// What well-known programs, libraries, drivers, files and functions are, in plain words. A name that several products
// share is left out, because it proves nothing.
//
// To add one, add a row to its table in the .cpp.
namespace kprof
{
enum class Activity : uint8_t
{
    None,               // known, but it does not say what kind of work it is
    Shaders,            // compiling shaders or building pipelines
    GarbageCollection,
    Memory,             // allocating, clearing, freeing or making room for memory
    Antivirus, AntiCheat,
    Overlay,            // overlays, and what records or captures the screen
    Audio,
    Maintenance         // Windows Update, indexing, telemetry, synchronization...
};
std::string_view activityKey(Activity activity);        // stable, for CSV: "shaders"
std::string_view activityTitle(Activity activity);      // "Compiling shaders"

struct Known
{
    std::string_view pattern;       // lower case; * stands for any text
    std::string_view label;         // "NVIDIA graphics driver"
    Activity activity = Activity::None;
    // It intercepts calls of the program (drawing, opening files...), so it also appears in the stack of work that is
    // not its own. It only counts when nothing but basic Windows code runs above it.
    bool hook = false;
};
struct KnownFunction
{
    std::string_view module;        // pattern, like the function
    std::string_view function;      // without its module
    Activity activity = Activity::None;
};

// By name, ignoring case. nullptr if it is not known.
const Known* knownModule(std::string_view fileName);    // DLLs and drivers
const Known* knownProcess(std::string_view name);
const Known* knownFile(std::string_view path);          // the whole path
const Known* knownThread(std::string_view name);
const KnownFunction* knownFunction(std::string_view name);      // "module!function"
bool hasKnownFunctions(std::string_view module);        // whether its functions are worth naming

// "storport.sys (Windows storage)"; only the name if it is not known.
std::string withLabel(std::string_view name, const Known* known);
// Whether it is the kernel of Windows or its layer over the hardware, so that its interrupts belong to no driver.
bool isWindowsKernel(std::string_view module);

std::span<const Known> knownModules();
std::span<const Known> knownProcesses();
std::span<const Known> knownFiles();
std::span<const KnownFunction> knownFunctions();

// Whether `text`, in lower case, matches a pattern. Exposed for the tests.
bool matchesPattern(std::string_view text, std::string_view pattern);
}
