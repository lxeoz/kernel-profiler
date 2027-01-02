#include "analysis/html_report.h"
#include "analysis/cause_evidence.h"
#include "analysis/cause_group.h"
#include "analysis/counter_totals.h"
#include "analysis/diagnosis_text.h"
#include "analysis/file_costs.h"
#include "analysis/frame_text.h"
#include "analysis/function_costs.h"
#include "analysis/gpu_clock.h"
#include "analysis/html_charts.h"
#include "analysis/interrupt_costs.h"
#include "analysis/interrupt_impact.h"
#include "analysis/network_text.h"
#include "analysis/report_names.h"
#include "analysis/system_notes.h"
#include "base/text.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <map>
#include <set>

namespace kprof
{
namespace
{
// The policy blocks scripts and requests, whatever ends up in the page.
constexpr std::string_view kHead = R"(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="color-scheme" content="light dark">
<style>
:root { --page: #ffffff; --text: #191919; --muted: #5f6368; --grid: #e4e6ea; --axis: #b9bdc4; --series: #257de0; --critical: #dc3c3d; --work: #257de0; --nocpu: #b47a00; --driver: #c42f45; --disk: #b53baa; --graphics: #0b9c8b; --pause: #5b3a9e; --unknown: #8a9099; }
@media (prefers-color-scheme: dark) { :root { --page: #101113; --text: #efefef; --muted: #a3a6ab; --grid: #2c2d30; --axis: #56585d; --series: #338ced; --critical: #dc3c3d; --work: #338ced; --nocpu: #c98f0e; --driver: #cf3a4e; --disk: #c74dbc; --graphics: #12b3a0; --pause: #baa3ec; --unknown: #d5d9e0; } }
@media print { :root { --page: #ffffff; --text: #000000; --muted: #4a4a4a; --grid: #dddddd; --axis: #999999; --series: #257de0; --critical: #dc3c3d; --work: #257de0; --nocpu: #b47a00; --driver: #c42f45; --disk: #b53baa; --graphics: #0b9c8b; --pause: #5b3a9e; --unknown: #8a9099; } body { font-size: 10.5pt; } section, .finding { box-shadow: none !important; } h2, h3 { break-after: avoid; } .finding, tr, svg, .tile { break-inside: avoid; } svg { min-width: 0; } }
* { box-sizing: border-box; }
body { margin: 0; background: var(--page); color: var(--text); font: 15px/1.5 "Segoe UI", system-ui, sans-serif; }
main { max-width: 1040px; margin: 0 auto; padding: 32px 20px 48px; }
h1 { font-size: 26px; line-height: 1.25; margin: 0 0 4px; }
h2 { font-size: 19px; margin: 36px 0 10px; }
h3 { font-size: 16px; margin: 0; }
p { margin: 0 0 8px; max-width: 88ch; overflow-wrap: anywhere; }
.muted, .tick { color: var(--muted); }
section, .finding { border-top: 1px solid var(--grid); padding: 14px 0; }
.finding { margin: 0; }
.finding ul { margin: 8px 0; padding-left: 20px; }
.finding li { max-width: 88ch; overflow-wrap: anywhere; }
.cost { color: var(--muted); }
.tiles { display: grid; grid-template-columns: repeat(auto-fit, minmax(140px, 1fr)); gap: 12px 24px; margin: 0 0 8px; }
.tile dt { color: var(--muted); font-size: 13px; }
.tile dd { margin: 0; font-size: 21px; font-weight: 600; }
.wide { overflow-x: auto; }
table { border-collapse: collapse; width: 100%; font-size: 14px; }
th { text-align: left; font-weight: 600; color: var(--muted); font-size: 13px; }
th, td { padding: 5px 14px 5px 0; border-bottom: 1px solid var(--grid); vertical-align: top; }
th { white-space: nowrap; } td { overflow-wrap: break-word; } td:first-child:not(.n) { overflow-wrap: anywhere; min-width: 150px; }
tr:last-child td { border-bottom: 0; }
.n { text-align: right; font-variant-numeric: tabular-nums; white-space: nowrap; }
.share { display: block; width: 150px; }
.share i { display: block; height: 8px; margin-top: 7px; border-radius: 0 4px 4px 0; background: var(--cause, var(--series)); }
svg { width: 100%; min-width: 620px; height: auto; display: block; margin: 8px 0 4px; }
.grid { stroke: var(--grid); } .axis { stroke: var(--axis); }
.line { fill: none; stroke: var(--series); stroke-width: 2; stroke-linejoin: round; }
.bar { fill: var(--series); } .mark { fill: var(--cause, var(--critical)); stroke: var(--page); stroke-width: 2; }
.hit { fill: transparent; } g:hover > .bar { opacity: .75; } g:hover > .mark { stroke: var(--text); }
.tick { font-size: 12px; fill: var(--muted); }
.key { display: inline-block; width: 10px; height: 10px; border-radius: 50%; background: var(--cause, var(--critical)); margin-right: 6px; }
.keys { color: var(--muted); } .keys > span { margin-right: 18px; white-space: nowrap; }
.work { --cause: var(--work); } .nocpu { --cause: var(--nocpu); } .driver { --cause: var(--driver); } .disk { --cause: var(--disk); } .graphics { --cause: var(--graphics); } .pause { --cause: var(--pause); } .unknown { --cause: var(--unknown); }
footer { margin-top: 36px; }
</style>
)";

constexpr size_t kMostMarks = 300;          // slow frames in the chart

struct Column
{
    std::string_view title;
    bool numeric = false;
};

class Report
{
public:
    Report(const Trace& trace, const CpuUsage& usage, const GameStudy& study, const Findings& findings, FrameNamer& namer, const HtmlReportOptions& options, std::stop_token stop)
        : trace_(trace), usage_(usage), study_(study), findings_(findings), namer_(namer), options_(options), stop_(stop), names_(trace, { options.privateWords, options.programs == NamedPrograms::All, programsToName(options.programs, trace, usage, study, findings) }) {}

    std::string write()
    {
        addHeader();
        addFindings();
        using Part = void (Report::*)();
        for (Part part : { &Report::addFrames, &Report::addSlowFrames, &Report::addFunctions, &Report::addDrivers, &Report::addFiles, &Report::addNetwork, &Report::addCounters, &Report::addPrograms, &Report::addSettings, &Report::addContents })
        {
            if (stop_.stop_requested()) return {};
            (this->*part)();
        }
        page_ += "</main>\n</body>\n</html>\n";
        return std::move(page_);
    }

private:
    // Every text that comes from the capture must go through here.
    std::string safe(std::string_view text) const { return escapeHtml(names_.clean(text)); }
    std::string ms(int64_t ticks) const { return std::format("{:.2f} ms", trace_.ms(ticks)); }

    void section(std::string_view title, std::string_view about = {})
    {
        contents_.emplace_back(title);
        page_ += std::format("<h2>{}</h2>\n<section>\n", title);
        if (!about.empty()) page_ += std::format("<p class=\"muted\">{}</p>\n", about);
    }
    void endSection() { page_ += "</section>\n"; }

    void openTable(std::initializer_list<Column> columns)
    {
        columns_ = columns;
        page_ += "<div class=\"wide\"><table>\n<thead><tr>";
        for (const Column& column : columns_) page_ += std::format("<th{} scope=\"col\">{}</th>", column.numeric ? " class=\"n\"" : "", column.title);
        page_ += "</tr></thead>\n<tbody>\n";
    }
    void row(std::initializer_list<std::string> cells)      // cells: already escaped
    {
        page_ += "<tr>";
        size_t i = 0;
        for (const std::string& cell : cells) page_ += std::format("<td{}>{}</td>", columns_[i++].numeric ? " class=\"n\"" : "", cell);
        page_ += "</tr>\n";
    }
    void closeTable() { page_ += "</tbody>\n</table></div>\n"; }
    static std::string bar(double share, std::string_view group = {}) { return std::format("<span class=\"share {}\"><i style=\"width:{:.1f}%\"></i></span>", group, std::clamp(100 * share, 0.5, 100.0)); }
    static std::string key(CauseGroup group) { return std::format("<span class=\"key {}\"></span>", causeGroupKey(group)); }

    void addHeader()
    {
        const std::string game = study_.process == kNoIndex ? "a PC" : names_.program(study_.process);
        const std::string title = escapeHtml("Performance of " + game);
        page_ = kHead;
        page_ += std::format("<title>{}</title>\n</head>\n<body>\n<main>\n<h1>{}</h1>\n", title, title);
        std::string about = std::format("{:.1f} seconds recorded", trace_.seconds());
        if (trace_.startedAt) about += std::format(" on {:%F}", std::chrono::floor<std::chrono::days>(std::chrono::sys_time<std::chrono::milliseconds>(std::chrono::milliseconds(trace_.startedAt))));
        page_ += std::format("<p class=\"muted\">{} with Kernel-Profiler.</p>\n", about);
    }

    void addFindings()
    {
        contents_.emplace_back("What stands out");
        page_ += std::format("<h2>What stands out</h2>\n<p><strong>{}.</strong> {}</p>\n", safe(findings_.title), safe(findings_.summary));
        for (const Finding& finding : findings_.list)
        {
            page_ += std::format("<article class=\"finding\">\n<h3>{}{}</h3>\n<p class=\"cost\">{}{}</p>\n", finding.cause ? key(*finding.cause) : finding.tone == FindingTone::Capture ? "⚠ " : "",
                safe(finding.title), safe(finding.cost), !doubtLabel(finding).empty() ? std::format(" {}.", doubtLabel(finding)) : "");
            if (!finding.evidence.empty())
            {
                page_ += "<ul>\n";
                for (const std::string& text : finding.evidence) page_ += std::format("<li>{}</li>\n", safe(text));
                page_ += "</ul>\n";
            }
            if (!finding.doubt.empty()) page_ += std::format("<p class=\"muted\">{}</p>\n", safe(finding.doubt));
            page_ += "</article>\n";
        }
    }

    void tile(std::string_view name, const std::string& value) { page_ += std::format("<div class=\"tile\"><dt>{}</dt><dd>{}</dd></div>\n", name, value); }

    void addFrames()
    {
        if (!study_.hasFrames() || !study_.stats.frames) return;
        const FrameStats& stats = study_.stats;
        const FrameSeries& series = study_.series[study_.main];
        section("Frames", series.onDemand ? "This program only draws when something changes: these figures say nothing about its speed." : "");
        page_ += "<dl class=\"tiles\">\n";
        tile("Average FPS", std::format("{:.1f}", stats.averageFps));
        if (stats.low1) tile(figureName(Figure::Low1), std::format("{:.1f} FPS", *stats.low1));
        if (stats.low01) tile(figureName(Figure::Low01), std::format("{:.1f} FPS", *stats.low01));
        tile("Median frame", std::format("{:.2f} ms", stats.time.median));
        tile(kPlainP99, std::format("{:.2f} ms", stats.time.p99));
        tile("Worst frame", std::format("{:.1f} ms", stats.time.worst));
        tile("Slow frames", std::to_string(study_.frames().slow.size()));
        if (stats.latency.count) tile("Median latency", std::format("{:.1f} ms", stats.latency.median));
        const std::vector<GpuCard> cards = gpuCards(trace_);
        if (const GpuCard* card = cardOf(trace_, cards, study_.process); card && card->usual) tile("Graphics card, while busy", mhzText(*card->usual));
        page_ += "</dl>\n";
        page_ += std::format("<h3>Time of each frame</h3>\n<div class=\"wide\">{}</div>\n", frameTimeSvg(trace_, series, stats, marks()));
        if (!study_.frames().slow.empty()) page_ += std::format("<p class=\"keys\">Slow frames, which took {}, by what made them late: {}</p>\n", escapeHtml(slowRuleText()), causeKeys());
        page_ += std::format("<h3>How many frames took each time</h3>\n<div class=\"wide\">{}</div>\n", distributionSvg(stats));
        const LimitText limit = limitText(stats, series);
        page_ += std::format("<p><strong>What limits it: {}.</strong> {}</p>\n", safe(limit.title), safe(limit.detail));
        endSection();
    }

    std::string causeKeys() const
    {
        CauseTally frames{};
        for (const SlowFrame& slow : study_.frames().slow) ++frames[(size_t)causeGroup(slow)];
        std::string keys;
        for (size_t i = 0; i < kCauseGroups; ++i)
            if (frames[i]) keys += std::format("<span>{}{}, {}</span> ", key((CauseGroup)i), causeGroupTitle((CauseGroup)i), frames[i]);
        return keys;
    }

    std::vector<FrameMark> marks() const
    {
        std::vector<const SlowFrame*> worst = worstSlow(kMostMarks);
        std::vector<FrameMark> marks;
        for (const SlowFrame* slow : worst)
            marks.push_back({ slow->window.t0, slow->window.t1, std::format("{} at {:.2f} s, instead of {}. {}", ms(slow->window.t1 - slow->window.t0), trace_.ms(slow->window.t0 - trace_.start) / 1000, ms(slow->typical), safe(mainCauseText(trace_, *slow, namer_))), causeGroupKey(causeGroup(*slow)) });
        return marks;
    }

    std::vector<const SlowFrame*> worstSlow(size_t count) const
    {
        std::vector<const SlowFrame*> worst;
        for (const SlowFrame& slow : study_.frames().slow) worst.push_back(&slow);
        std::ranges::stable_sort(worst, std::greater{}, &SlowFrame::excess);
        if (worst.size() > count) worst.resize(count);
        std::ranges::sort(worst, {}, [](const SlowFrame* s) { return s->window.t0; });
        return worst;
    }

    struct NamedCause
    {
        std::string title, who;             // already escaped
        CauseGroup group = CauseGroup::Unknown;
        int64_t excess = 0;
        std::set<uint32_t> frames;
    };
    // Several processes of the same program share a row. Causes that took hardly any time are left out.
    std::vector<NamedCause> causesByName(const SequenceBlame& blame) const
    {
        constexpr double kWorthARow = 0.005;
        std::map<std::pair<std::string, std::string>, NamedCause> byName;
        for (const SlowFrame& slow : blame.slow)
        {
            const Presenter presenter = presenterOf(trace_, slow);
            for (const FrameCause& cause : slow.causes)
            {
                if (cause.induced) continue;
                std::string title = escapeHtml(causeTitle(cause, presenter)), who = cause.process == presenter.process ? "" : safe(whoIs(cause));
                NamedCause& named = byName[{ title, who }];
                named.title = std::move(title);
                named.who = std::move(who);
                named.group = causeGroup(cause.category, cause.what);
                named.excess += lostTo(slow, cause);
                named.frames.insert(slow.window.frame);
            }
        }
        const int64_t lost = timeLost(blame);
        std::vector<NamedCause> causes;
        for (auto& [name, cause] : byName)
            if ((double)cause.excess >= kWorthARow * (double)lost) causes.push_back(std::move(cause));
        std::ranges::stable_sort(causes, std::greater{}, &NamedCause::excess);
        return causes;
    }
    // The program or the driver, without naming the thread.
    std::string whoIs(const FrameCause& cause) const
    {
        if (cause.category != CauseCategory::Interrupt) return cause.process == kNoIndex ? "" : names_.label(cause.process);
        const uint32_t module = frameModule(cause.routine);
        if (module >= trace_.modules.size()) return "";
        const std::string name = narrow(fileNameOf(trace_.modules[module].path));
        return withLabel(name, knownModule(name));
    }

    void addSlowFrames()
    {
        if (!study_.hasFrames() || study_.frames().slow.empty()) return;
        const SequenceBlame& blame = study_.frames();
        const StutterVerdict verdict = stutterVerdict(trace_, blame, namer_, study_.seen, findings_.list);
        section("Slow frames and their causes");
        page_ += std::format("<p><strong>{}.</strong> {} {}</p>\n", safe(verdict.title), safe(verdict.summary), safe(verdict.confidence));
        for (const std::string& note : verdict.notes) page_ += std::format("<p class=\"muted\">{}</p>\n", safe(note));

        const int64_t lost = timeLost(blame);
        if (!blame.causes.empty() && lost > 0)
        {
            openTable({ { "Cause" }, { "Who" }, { "Share" }, { "Time lost", true }, { "Frames", true } });
            const auto causes = causesByName(blame);
            for (size_t i = 0; i < std::min(options_.rows, causes.size()); ++i)
                row({ causes[i].title, causes[i].who, bar((double)causes[i].excess / (double)lost, causeGroupKey(causes[i].group)), ms(causes[i].excess), std::to_string(causes[i].frames.size()) });
            closeTable();
            page_ += "<p class=\"muted\">Each cause apart, with its part of the time lost in all the slow frames. \"What stands out\" puts together those that are the same problem and leaves out what was too little to make a frame late, so its figures are not the same.</p>\n";
        }

        const auto worst = worstSlow(options_.rows);
        page_ += std::format("<h3 style=\"margin-top:20px\">{}</h3>\n", worst.size() < blame.slow.size() ? std::format("The {} worst, in order", worst.size()) : std::string("All of them, in order"));
        openTable({ { "At", true }, { "Took", true }, { "Instead of", true }, { "Main cause" }, { "Certain" } });
        for (const SlowFrame* slow : worst)
            row({ std::format("{:.2f} s", trace_.ms(slow->window.t0 - trace_.start) / 1000), ms(slow->window.t1 - slow->window.t0), ms(slow->typical), key(causeGroup(*slow)) + safe(mainCauseText(trace_, *slow, namer_)), slow->conclusive() ? "Yes" : safe("No: " + doubtsText(slow->doubts)) });
        closeTable();
        endSection();
    }

    void addFunctions()
    {
        const auto usage = std::ranges::find(usage_.processes, study_.process, &ProcessUsage::process);
        if (study_.process == kNoIndex || usage == usage_.processes.end() || usage->samples.empty()) return;
        const auto top = topBySelf(functionCosts(trace_, usage->samples, namer_, stop_), options_.rows);
        if (top.empty()) return;
        section("Functions of the game that use the CPU most", std::format("Out of {} samples taken of its threads. A name such as sub_12AB means that its maker does not publish the names.", usage->samples.size()));
        openTable({ { "Function" }, { "Share" }, { "Itself", true }, { "With what it calls", true } });
        const double all = (double)usage->samples.size();
        for (const FunctionCost& f : top) row({ safe(f.name), bar(f.self / all), std::format("{:.1f}%", 100 * f.self / all), std::format("{:.1f}%", 100 * f.total / all) });
        closeTable();
        endSection();
    }

    void addDrivers()
    {
        std::vector<InterruptCost> costs = interruptCosts(trace_, namer_, stop_);
        if (costs.empty()) return;
        std::map<std::string, int64_t> onFrames;
        const FrameInterrupts found = study_.hasFrames() ? interruptImpact(trace_, { .process = study_.process, .swapChain = study_.frames().sequence.swapChain }, namer_, stop_) : FrameInterrupts{};
        for (const InterruptImpact& impact : found.routines) onFrames[impact.routine + (impact.isr ? "i" : "d")] = impact.total;
        if (costs.size() > options_.rows) costs.resize(options_.rows);
        section("Drivers that interrupted", "Interrupts (ISR) and the work they leave for later (DPC). What matters to the game is the time taken from its frames.");
        openTable({ { "Routine" }, { "Type" }, { "Times", true }, { "Total", true }, { "Longest", true }, { "From the frames", true } });
        for (const InterruptCost& c : costs)
        {
            const auto taken = onFrames.find(c.routine + (c.isr ? "i" : "d"));
            row({ safe(c.routine), c.isr ? "ISR" : "DPC", std::to_string(c.count), ms(c.exclusive), ms(c.longest), !found.frames ? "-" : taken == onFrames.end() ? "0" : ms(taken->second) });
        }
        closeTable();
        endSection();
    }

    // Only the files of the game: the names of other files can be private.
    void addFiles()
    {
        if (study_.process == kNoIndex || !trace_.fileNames) return;
        std::vector<FileCost> costs = fileCosts(trace_, { .processes = { study_.process } }, stop_);
        std::erase_if(costs, [](const FileCost& c) { return c.file == kNoIndex; });
        if (costs.empty()) return;
        if (costs.size() > options_.rows) costs.resize(options_.rows);
        section("Files that the game read or wrote on the disk", "Only their names, without the folder.");
        openTable({ { "File" }, { "Read", true }, { "Written", true }, { "Disk time", true }, { "Longest", true } });
        for (const FileCost& c : costs) row({ safe(fileTitle(trace_, c.file)), escapeHtml(sizeText(c.readBytes)), escapeHtml(sizeText(c.writtenBytes)), ms(c.time + c.faultTime), ms(c.worst) });
        closeTable();
        endSection();
    }

    void addNetwork()
    {
        if (!trace_.network.recorded) return;
        section("Network", "How much each program sent and received. What it was and who with was not recorded.");
        const std::vector<ProgramTraffic> programs = trafficByProgram(trace_, {}, stop_);
        ProgramTraffic others;
        size_t shown = 0;
        if (programs.empty()) page_ += "<p>No program used it.</p>\n";
        else openTable({ { "Program" }, { "Received", true }, { "Sent", true }, { "Busiest second, in", true }, { "Busiest second, out", true }, { "UDP packets per second, in", true } });
        const double seconds = std::max(networkSeconds(trace_, {}), 0.001);
        for (const ProgramTraffic& p : programs)
        {
            if (!names_.named(p.process) || shown >= options_.rows)
            {
                others.tcpReceived += p.received();
                others.tcpSent += p.sent();
                continue;
            }
            row({ escapeHtml(names_.label(p.process)), sizeText(p.received().bytes), sizeText(p.sent().bytes), rateText(p.fastestReceived), rateText(p.fastestSent), std::format("{:.0f}", (double)p.received().packets / seconds) });
            ++shown;
        }
        if (others.bytes()) row({ "All the others", sizeText(others.received().bytes), sizeText(others.sent().bytes), "", "", std::format("{:.0f}", (double)others.received().packets / seconds) });
        if (!programs.empty()) closeTable();
        if (const std::string lost = lostTrafficText(trace_); !lost.empty()) page_ += std::format("<p class=\"muted\">{}</p>\n", lost);
        if (study_.process != kNoIndex)
            if (const IncomingPace pace = incomingPace(trace_, study_.process); pace.steady && !pace.incomplete)
                page_ += std::format("<p>What reached the game: {}</p>\n<p class=\"muted\">{}</p>\n", escapeHtml(paceText(trace_, pace)), gapMeaning());
        endSection();
    }

    void addCounters()
    {
        if (!trace_.counters.recorded() || study_.process == kNoIndex) return;
        const auto usage = std::ranges::find(usage_.processes, study_.process, &ProcessUsage::process);
        if (usage == usage_.processes.end()) return;
        const CounterUsage counted = counterUsage(trace_, {}, {}, stop_);
        if (counted.threads.size() != trace_.threads.size()) return;
        section("Hardware counters", "What the processor counted while the threads of the game were running. More instructions per cycle is faster code; a cache miss is a wait for the memory.");
        openTable({ { "Thread" }, { "CPU time", true }, { "Clock", true }, { "Instructions per cycle", true }, { "Cache misses per 1,000", true }, { "Wrong branches per 1,000", true } });
        for (size_t i = 0; i < std::min(options_.rows, usage->threads.size()); ++i)
        {
            const uint32_t thread = usage->threads[i];
            const CounterTotals& totals = counted.threads[thread];
            const std::optional<WorkFigures> work = figuresOf(trace_, totals);
            if (!work) continue;
            auto optional = [](const std::optional<double>& value) { return value ? std::format("{:.2f}", *value) : std::string("-"); };
            const std::string& name = trace_.threads[thread].name;
            row({ safe(name.empty() ? "Without a name" : name), ms((int64_t)totals.ticks), std::format("{:.2f} GHz", work->ghz), std::format("{:.2f}", work->perCycle), optional(work->cacheMisses), optional(work->branchMisses) });
        }
        closeTable();
        endSection();
    }

    void addPrograms()
    {
        if (usage_.capacity <= 0) return;
        section("Programs that used the CPU", usage_.estimated ? kEstimatedUsage : "");
        openTable({ { "Program" }, { "Share of the PC" }, { "", true } });
        int64_t others = 0;
        size_t shown = 0;
        for (const ProgramShare& program : programsByName(trace_, usage_))
        {
            if (!names_.named(program.process) || shown >= options_.rows) { others += program.running; continue; }
            const double share = (double)program.running / (double)usage_.capacity;
            row({ escapeHtml(names_.program(program.process)), bar(share), std::format("{:.1f}%", 100 * share) });
            ++shown;
        }
        if (others) row({ "All the others", bar((double)others / (double)usage_.capacity), std::format("{:.1f}%", 100 * (double)others / (double)usage_.capacity) });
        closeTable();
        endSection();
    }

    void addSettings()
    {
        const std::vector<SharedSetting> known = sharedSettings(trace_, study_.process);
        if (known.empty()) return;
        section("The PC when recorded");
        openTable({ { "Setting" }, { "Value" } });
        for (const auto& [key, value] : known) row({ escapeHtml(settingTitle(std::string(key))), safe(value) });
        closeTable();
        endSection();
    }

    void addContents()
    {
        page_ += "<footer>\n<h2>What this file contains</h2>\n<section>\n<p>";
        for (size_t i = 0; i < contents_.size(); ++i) page_ += std::format("{}{}", i ? "; " : "", contents_[i]);
        page_ += ". Nothing else: neither the recording nor a way back to it.</p>\n";
        page_ += "<p>It does not hold the name of the Windows user or of the PC, folders, command lines, serial numbers or network addresses, and it asks nothing from the network.</p>\n<p>";
        switch (options_.programs)
        {
        case NamedPrograms::All: page_ += "Every program that was running can be named in it."; break;
        case NamedPrograms::OnlyGame: page_ += "Of the programs that were running, only the game is named."; break;
        case NamedPrograms::Relevant: page_ += "Of the programs that were running, it only names the game, those that a finding is about and those that used the CPU most."; break;
        }
        if (names_.unnamed()) page_ += std::format(" {} not named.", names_.unnamed() == 1 ? "One more is" : std::format("{} more are", names_.unnamed()));
        page_ += " The names of files, threads and functions are the ones that the game gives them.</p>\n</section>\n</footer>\n";
    }

    const Trace& trace_;
    const CpuUsage& usage_;
    const GameStudy& study_;
    const Findings& findings_;
    FrameNamer& namer_;
    const HtmlReportOptions& options_;
    std::stop_token stop_;
    ReportNames names_;
    std::vector<Column> columns_;
    std::vector<std::string> contents_;         // titles of the sections written
    std::string page_;
};
}

std::string htmlReport(const Trace& trace, const CpuUsage& usage, const GameStudy& study, const Findings& findings, FrameNamer& namer, const HtmlReportOptions& options, std::stop_token stop)
{
    return Report(trace, usage, study, findings, namer, options, stop).write();
}
}
