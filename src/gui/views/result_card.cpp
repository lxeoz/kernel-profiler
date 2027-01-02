#include "gui/views/result_card.h"
#include "analysis/diagnosis_text.h"
#include "analysis/frame_text.h"
#include "analysis/report_names.h"
#include "gui/views/table_text.h"

#include <windows.h>
#include <algorithm>
#include <format>
#include <span>

namespace kprof::gui
{
namespace
{
constexpr size_t kMostCauses = 3;
constexpr size_t kLongestWord = 34;         // characters
constexpr double kWorthTelling = 0.2;       // share of the lost time; below it, the unexplained part is not worth mentioning

std::string dayOf(int64_t startedAt)
{
    if (startedAt <= 0) return {};
    constexpr int64_t kFrom1601 = 11'644'473'600'000;       // ms from 1601 to 1970
    const uint64_t time = (uint64_t)(startedAt + kFrom1601) * 10'000;
    const FILETIME file{ (DWORD)time, (DWORD)(time >> 32) };
    SYSTEMTIME utc{}, here{};
    if (!FileTimeToSystemTime(&file, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &here) || here.wMonth < 1 || here.wMonth > 12) return {};
    constexpr const char* kMonths[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    return std::format("{} {} {}", here.wDay, kMonths[here.wMonth - 1], here.wYear);
}

std::string settingOf(const OverviewData& data, std::string_view key)
{
    const auto found = std::ranges::find(data.settings, key, [](const auto& row) { return std::string_view(row.first); });
    return found == data.settings.end() ? std::string() : found->second;
}

std::string without(std::string text, std::initializer_list<std::string_view> marks)
{
    for (std::string_view mark : marks)
        for (size_t at; (at = text.find(mark)) != std::string::npos;) text.erase(at, mark.size());
    return text;
}

// Starts with a capital, because the first words can be "another program" in place of a name.
std::string asSentence(std::string text)
{
    constexpr std::string_view kHidden = "another program";
    if (text.starts_with(kHidden)) text[0] = 'A';
    return text;
}

std::vector<CardFigure> figuresOf(const Trace& trace, const OverviewData& data)
{
    std::vector<CardFigure> figures;
    const std::vector<Fact> all = keyFigures(data);
    // With too few frames there is no 1% low, and the worst frame is shown instead.
    for (std::string_view wanted : { figureName(Figure::AverageFps), figureName(data.stats.low1 ? Figure::Low1 : Figure::Worst), std::string_view("Slow frames") })
        if (const auto fact = std::ranges::find(all, wanted, [](const Fact& f) { return std::string_view(f.label); }); fact != all.end()) figures.push_back({ fact->label, fact->value, fact->unit });
    if (figures.size() > 1 && !data.stats.low1) figures[1].label = "Worst frame";
    if (data.slowFrames && !figures.empty()) figures.back().unit = timeText(trace, data.lost) + " lost";
    return figures;
}
}

std::string withShortWords(std::string_view text, size_t longest)
{
    // Counts characters and not bytes, so that none is cut in half.
    const auto starts = [](char c) { return ((unsigned char)c & 0xC0) != 0x80; };
    std::string out;
    while (!text.empty())
    {
        const size_t end = std::min(text.find(' '), text.size());
        const std::string_view word = text.substr(0, end);
        const size_t letters = (size_t)std::ranges::count_if(word, starts);
        if (letters <= longest) out += word;
        else
        {
            const size_t tail = longest / 3, head = longest - tail - 1;
            size_t seen = 0, headEnd = word.size(), tailStart = word.size();
            for (size_t i = 0; i < word.size(); ++i)
            {
                if (!starts(word[i])) continue;
                if (seen == head) headEnd = i;
                if (seen == letters - tail) tailStart = i;
                ++seen;
            }
            out += std::format("{}…{}", word.substr(0, headEnd), word.substr(tailStart));
        }
        text.remove_prefix(end);
        if (!text.empty()) out += ' ', text.remove_prefix(1);
    }
    return out;
}

std::string plainProcessorName(std::string_view name)
{
    std::string out = without(oneLine(name.substr(0, std::min(name.find(" @ "), name.size()))), { "(R)", "(TM)", "(r)", "(tm)", " Processor", " CPU" });
    // Removes "16-Core Processor", because the model already tells it.
    if (const size_t cores = out.find("-Core"); cores != std::string::npos)
    {
        size_t from = cores;
        while (from && out[from - 1] >= '0' && out[from - 1] <= '9') --from;
        if (from < cores) out.erase(from, cores + 5 - from);
    }
    std::string single;
    for (char c : out)
        if (c != ' ' || (!single.empty() && single.back() != ' ')) single += c;
    while (single.ends_with(' ')) single.pop_back();
    return single;
}

ResultCard resultCard(const Trace& trace, const OverviewData& data, const CardOptions& options)
{
    ResultCard card;
    std::vector<const Finding*> hurts;
    for (const Finding& finding : data.findings.list)
        if (finding.tone == FindingTone::Hurts) hurts.push_back(&finding);
    const std::span<const Finding* const> shown(hurts.data(), std::min(hurts.size(), kMostCauses));
    std::vector<uint32_t> named;
    if (data.process != kNoIndex) named.push_back(data.process);
    if (options.programs != NamedPrograms::OnlyGame)
        for (const Finding* finding : shown) named.append_range(finding->processes);
    const ReportNames names(trace, { options.privateWords, options.programs == NamedPrograms::All, named });
    // Every text that comes from the capture goes through here.
    const auto safe = [&](std::string_view text) { return withShortWords(oneLine(names.clean(text)), kLongestWord); };

    if (data.process == kNoIndex || data.onDemand || !data.stats.frames)
    {
        card.problem = data.process == kNoIndex ? std::string("Nothing in this capture looks like a game. If it is one of its programs, choose it at the top of Overview.")
            : data.onDemand ? names.program(data.process) + " only draws when something changes, so its frames per second say nothing about how well it runs."
            : "There are not enough frames of " + names.program(data.process) + " to make an image of them.";
        return card;
    }

    card.game = oneLine(names.program(data.process));
    // Cleaned before being shortened, because a private name that has been cut would not be recognized.
    card.verdict = safe(withShortName(names.clean(data.findings.title), names.clean(data.findings.who)));
    for (const Finding& finding : data.findings.list)
    {
        if (finding.tone == FindingTone::Capture) card.warnings.push_back(safe(finding.title));
        if (finding.kind == FindingKind::FrameGeneration)
            card.remarks.push_back(finding.title + (data.generatedCounted ? ": the figures include its frames" : ": the figures are only of the frames that the game rendered"));
    }
    if (data.stats.gaps)
        card.remarks.push_back(std::format("Not counted: {} longer than {:.0f} s, for loading, a menu or a freeze", data.stats.gaps == 1 ? "a pause" : std::format("{} pauses", data.stats.gaps), FrameBlameOptions{}.pauseMs / 1000));
    if (data.stats.away) card.remarks.push_back(std::format("Not counted: {} drawn while another program was in front", countText(data.stats.away, "frame", "frames")));
    card.figures = figuresOf(trace, data);
    bool toldUnexplained = false;
    for (const Finding* finding : shown)
    {
        card.causes.push_back({ .title = asSentence(safe(finding->title)), .doubt = std::string(doubtLabel(*finding)), .lost = finding->lost,
            .everyFrame = finding->everyFrame.empty() ? "" : finding->everyFrame + " per frame", .group = finding->cause });
        toldUnexplained |= finding->kind == FindingKind::Unexplained;
    }
    if (hurts.size() > shown.size()) card.rest = std::format("And {} more.", hurts.size() - shown.size());
    if (!toldUnexplained && data.unexplained > 0 && (double)data.unexplained >= kWorthTelling * (double)data.lost && !hurts.empty())
        card.rest += std::format("{}Nothing explains {} of the {} lost.", card.rest.empty() ? "" : " ", timeText(trace, data.unexplained), timeText(trace, data.lost));
    const std::string processor = plainProcessorName(names.clean(settingOf(data, "cpu"))), graphics = without(oneLine(names.clean(settingOf(data, "gpu"))), { "(R)", "(TM)" });
    card.hardware = processor + (processor.empty() || graphics.empty() ? "" : " · ") + graphics;
    card.day = dayOf(trace.startedAt);
    card.chart = data.chart;
    // They are not drawn, so they are removed in case they hold a name.
    for (GameChart::Slow& slow : card.chart.slow) slow.cause.clear();
    return card;
}
}
