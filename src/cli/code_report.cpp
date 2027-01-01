#include "cli/code_report.h"
#include "cli/printable.h"

#include <algorithm>
#include <cstdio>

namespace kprof::cli
{
namespace
{
constexpr size_t kWholeBelow = 100;     // instructions: a function this short is printed whole
constexpr size_t kContext = 4;          // instructions around the ones with samples
constexpr size_t kMaxText = 110;

std::string fileName(const std::string& path) { return printable(path.substr(path.find_last_of("\\/") + 1)); }

class Report
{
public:
    Report(const AnnotatedCode& code, std::span<const Result<SourceText>> sources) : annotated_(code), code_(*code.code), sources_(sources) {}

    void printHeader() const
    {
        const CodeCost& cost = annotated_.cost;
        printf("%s\n", printable(code_.name).c_str());
        if (!code_.moduleDescription.empty()) printf("  %s\n", printable(code_.moduleDescription).c_str());
        printf("  %u of %zu samples in it (%.2f%%), %u with what it calls (%.2f%%)\n", cost.self, annotated_.samples,
            percent(cost.self, annotated_.samples), cost.total, percent(cost.total, annotated_.samples));
        if (annotated_.copies.size() > 1)
            printf("  Its code is in %zu places; this is the one with the most samples (%s)\n", annotated_.copies.size(), describe(annotated_.copies[annotated_.copy]).c_str());
        if (!code_.named) printf("  Without symbols: the name comes from its address\n");
        if (code_.truncated) printf("  WARNING: the function is too large and the end is missing\n");
        if (annotated_.misplaced) printf("  WARNING: %u samples do not match the code in the file: it was changed while running\n", annotated_.misplaced);
        for (size_t i = 0; i < code_.files.size(); ++i)
            if (sources_[i] && sources_[i]->match == SourceText::Match::Different && usesFile((uint32_t)i))
                printf("  WARNING: %s changed since the program was built: its lines may be off\n", fileName(code_.files[i].path).c_str());
    }

    void printLines(size_t rows) const
    {
        if (annotated_.lines.empty()) return;
        std::vector<LineCost> lines = annotated_.lines;
        std::ranges::stable_sort(lines, std::ranges::greater{}, [](const LineCost& l) { return std::pair(l.cost.self, l.cost.total); });
        lines.resize(std::min(lines.size(), rows));
        printf("\n  Hottest lines\n  %8s %8s %8s  %s\n", "self%", "self", "total%", "line");
        for (const LineCost& l : lines)
            printf("  %7.2f%% %8u %7.2f%%  %s\n", share(l.cost.self), l.cost.self, share(l.cost.total), describeLine(l.file, l.line).c_str());
    }

    void printInstructions(bool whole) const
    {
        const auto& list = code_.instructions;
        printf("\n  Instructions. A sample lands on the one that runs after the slow one, so look also at the one above.\n"
               "  %8s %8s %8s %10s  %s\n", "self%", "self", "total%", "address", "instruction");
        std::vector<bool> shown(list.size(), whole || list.size() <= kWholeBelow);
        for (size_t i = 0; i < list.size(); ++i)
            if (annotated_.instructions[i].total)
                for (size_t k = i < kContext ? 0 : i - kContext; k < std::min(i + kContext + 1, list.size()); ++k) shown[k] = true;

        uint32_t place = kNoIndex;
        for (size_t i = 0; i < list.size(); ++i)
        {
            if (!shown[i])
            {
                size_t end = i;
                while (end < list.size() && !shown[end]) ++end;
                printf("  %38s ... %zu instructions without samples (--all shows them)\n", "", end - i);
                i = end - 1;
                place = kNoIndex;
                continue;
            }
            if (list[i].place != place && list[i].place != kNoIndex) printPlace(list[i].place);
            place = list[i].place;
            const CodeCost& cost = annotated_.instructions[i];
            char figures[64] = "";
            if (cost.total) snprintf(figures, sizeof(figures), "%7.2f%% %8u %7.2f%%", share(cost.self), cost.self, share(cost.total));
            // The text of the instruction already names calls within the same module.
            const bool elsewhere = !list[i].calls.empty() && !list[i].calls.starts_with(code_.name.substr(0, code_.name.find('!') + 1));
            printf("  %26s %10X  %s%s\n", figures, list[i].rva, printable(list[i].text).c_str(), elsewhere ? ("    ; " + printable(list[i].calls)).c_str() : "");
        }
    }

private:
    static double percent(double part, size_t whole) { return whole ? 100 * part / (double)whole : 0; }
    // Of the time in the function, counting what it calls.
    double share(uint32_t samples) const { return percent(samples, annotated_.cost.total); }

    bool usesFile(uint32_t file) const { return std::ranges::contains(annotated_.lines, file, &LineCost::file); }

    std::string describe(const CodeCopy& copy) const
    {
        char text[32];
        snprintf(text, sizeof(text), "at %X", frameRva(copy.start));
        return copy.holder.empty() ? text : "inlined into " + printable(copy.holder);
    }

    std::string describeLine(uint32_t file, uint32_t line) const
    {
        std::string out = fileName(code_.files[file].path) + ":" + std::to_string(line);
        if (sources_[file] && line >= 1 && line <= sources_[file]->lines.size())
        {
            std::string text = sources_[file]->lines[line - 1];
            text.erase(0, text.find_first_not_of(' '));
            if (text.size() > kMaxText)
            {
                size_t cut = kMaxText;
                while (cut && ((unsigned char)text[cut] & 0xC0) == 0x80) --cut;     // never half a UTF-8 character
                text = text.substr(0, cut) + "...";
            }
            out += "  " + printable(text);
        }
        return out;
    }

    void printPlace(uint32_t index) const
    {
        const SourcePlace& place = code_.places[index];
        const std::string line = place.file == kNoIndex ? "(no line)" : describeLine(place.file, place.line);
        const std::string from = place.inlined == kNoIndex ? "" : "   [inlined " + printable(code_.inlined[place.inlined]) + "]";
        printf("  %38s ; %s%s\n", "", line.c_str(), from.c_str());
    }

    const AnnotatedCode& annotated_;
    const FunctionCode& code_;
    std::span<const Result<SourceText>> sources_;
};
}

void printCode(const AnnotatedCode& code, std::span<const Result<SourceText>> sources, size_t rows, bool whole)
{
    const Report report(code, sources);
    report.printHeader();
    report.printLines(rows);
    report.printInstructions(whole);
}

void printOtherMatches(std::span<const std::string> matches)
{
    constexpr size_t kShown = 8;
    if (matches.size() < 2) return;
    printf("\n  Other functions with that name\n");
    for (size_t i = 1; i < std::min(matches.size(), kShown + 1); ++i) printf("    %s\n", printable(matches[i]).c_str());
    if (matches.size() > kShown + 1) printf("    ... and %zu more\n", matches.size() - kShown - 1);
}
}
