#include "cli/diff_report.h"
#include "cli/printable.h"

#include <algorithm>
#include <cstdio>
#include <format>
#include <ranges>

namespace kprof::cli
{
namespace
{
void printSide(const char* when, const StackProfile& profile, const DiffSide& side)
{
    const double seconds = profile.frequency > 0 ? (double)(profile.end - profile.start) / (double)profile.frequency : 0;
    const std::string frames = side.frames ? std::format(", {} frames", side.frames) : "";
    printf("  %-7s %.1f s, %zu samples%s\n", when, seconds, side.samples, frames.c_str());
}

void printFunctions(const ProfileDiff& diff, DiffChange DiffFunction::* part, const char* what, size_t rows)
{
    printf("\n== What changed most: %s of each function, %s ==\n", diff.unit == DiffUnit::PerFrame ? "ms of CPU per frame" : "share of the CPU time", what);
    const std::vector<uint32_t> changed = changedFunctions(diff, part);
    if (changed.empty())
    {
        printf("  Nothing beyond what chance explains.\n");
        return;
    }
    printf("  %12s %12s %15s %11s  function\n", "before", "now", "change", "");
    for (uint32_t i : changed | std::views::take(rows))
    {
        const DiffChange& change = diff.functions[i].*part;
        printf("  %12s %12s %15s %11s  %s\n", diffValue(diff.unit, change.before).c_str(), diffValue(diff.unit, change.now).c_str(),
            diffAmount(diff.unit, change.difference()).c_str(), diffPercent(change).c_str(), printable(diff.names[diff.functions[i].function]).c_str());
    }
    if (changed.size() > rows) printf("  and %zu more (-n)\n", changed.size() - rows);
}
}

void printDiff(const std::string& program, const std::vector<std::string>& remarks, const StackProfile& before, const StackProfile& now, const ProfileDiff& diff, size_t rows)
{
    printf("CPU time of %s%s\n", printable(program).c_str(), diff.unit == DiffUnit::PerFrame ? ", per frame of the game" : ", as a share of all of it");
    printSide("before:", before, diff.before);
    printSide("now:", now, diff.now);
    printf("  %s.\n", diffHeadline(diff).c_str());
    for (const std::string& remark : remarks) printf("NOTE: %s\n", printable(remark).c_str());
    for (const DiffNote& note : diffNotes(before, now, diff))
    {
        std::string detail = note.detail;
        std::ranges::replace(detail, '\n', ' ');
        printf("%s%s: %s\n", note.warning ? "WARNING: " : "NOTE: ", note.text.c_str(), printable(detail).c_str());
    }

    printFunctions(diff, &DiffFunction::own, "in its own code", rows);
    printFunctions(diff, &DiffFunction::total, "adding what it calls", rows);
    printf("\n%s\n", kOneCaptureText);
}
}
