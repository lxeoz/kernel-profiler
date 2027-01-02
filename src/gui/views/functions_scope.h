#pragma once
#include "gui/view.h"
#include "gui/widgets.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Shared by the views that answer "where does the time go": what part of the capture they show,
// how they say so and which color a piece of code has.
namespace kprof::gui
{
// The part of the selection that decides which data is used. It is the key of their calculations.
struct Scope
{
    TimeRange range;
    std::optional<uint32_t> process, thread, cpu;
    bool operator==(const Scope&) const = default;
};
Scope scopeOf(const Selection& selection);

// The range to compare the times of events with. The end of a range is exclusive, but the last event
// is exactly at the end of the capture, and some interrupts come before its start. So a range that
// reaches an edge of the capture has no limit on that side.
TimeRange eventLimits(const Trace& trace, TimeRange range);

// Samples in the scope. If no process is chosen Idle is left out, except for the DPCs and ISRs that
// ran on top of it, which are real work. Empty if a stop is requested.
std::vector<uint32_t> samplesIn(const Trace& trace, const Scope& scope, std::stop_token stop);

std::string describeRange(const Trace& trace, TimeRange range);
std::string describeScope(const Trace& trace, const Scope& scope);      // game.exe · thread 1234 render · 36.7–36.8 s

struct Notice
{
    std::string text, detail;       // short, next to the scope; the detail goes in a tooltip
    bool warning = true;            // false: good to know, but the data can be trusted
};
// Sampling works like a poll: with n samples a share can be off by about 1/sqrt(n).
std::optional<Notice> fewSamplesNotice(size_t samples);
// For a process with far more CPU time than its samples add up to, as happens with virtual machines.
std::optional<Notice> unsampledNotice(const Trace& trace, const CpuUsage& usage, const Scope& scope);

// The top of these views: what is being shown and the controls, in one line if both fit and in two
// otherwise.
class ScopeHeader
{
public:
    void draw(ViewContext& context, const std::string& scope, const std::vector<Notice>& notices, bool updating,
        const std::function<void()>& controls);
private:
    float controlsWidth_ = 0;
    double updatingSince_ = -1;
};

// A few options side by side, always visible. Returns the current one.
int segmented(const char* id, int current, std::initializer_list<std::pair<const char*, const char*>> labelsAndHelp);
// What the figures of code mean, for the headers of the tables that have them.
constexpr const char* kSelfHelp = "Time in the function itself, without what it calls.";
constexpr const char* kSelfShareHelp = "Self, as a part of all the time in the selection.";
constexpr const char* kTotalHelp = "Self, plus everything it calls.";
constexpr const char* kTotalShareHelp = "Total, as a part of all the time in the selection. They add up to more than 100%, because what is called is also in whoever calls it.";
constexpr const char* kSelfSamplesHelp = "In how many of the CPU readings it was the one running.";
constexpr const char* kTotalSamplesHelp = "In how many of the CPU readings it was running, or something that it had called.";
// A warning with its icon, aligned with the buttons of the line.
void warningText(std::string_view value);
float warningTextWidth(std::string_view value);
// Separates two groups of controls in the same line: a thin line with space on both sides.
constexpr float kToolbarGap = 25;       // px at 96 DPI
void toolbarGap();
// A text box that Ctrl+F focuses. Returns whether the text changed.
bool searchBox(const char* id, const char* hint, std::string& value, float width);

// What a function belongs to. There are few kinds, so that their colors can be learned.
enum class CodeKind : uint8_t { Program, Windows, Driver, Kernel, Unknown };
constexpr size_t kCodeKinds = 5;
ImU32 kindColor(CodeKind kind);
const char* kindLabel(CodeKind kind);
void kindSwatch(CodeKind kind);     // a small square, in the same line as the next item

class CodeKinds
{
public:
    explicit CodeKinds(const Trace& trace);
    CodeKind of(std::string_view function) const;       // by its full name, "module!function"
private:
    std::unordered_map<std::string, CodeKind> byModule_;
};

inline constexpr const char* kInlinedHelp = "The compiler pasted this function's code into those that call it. Its time is worked out from the symbols and is also part of the total of whoever holds it.";

struct FunctionName
{
    std::string_view module, name;
};
FunctionName splitName(std::string_view function);
// The name without the module and without the parts that the compiler adds.
std::string shortName(std::string_view function);

// Table cell: the name and, if it is not empty and there is room, the module in gray.
void drawFunctionName(std::string_view label, std::string_view module);

// Every word has to appear, in any order and case.
class TextMatcher
{
public:
    explicit TextMatcher(std::string_view query);
    bool empty() const { return words_.empty(); }
    bool matches(std::string_view text) const;
private:
    std::vector<std::string> words_;
};
}
