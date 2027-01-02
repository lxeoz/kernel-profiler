#include "analysis/diagnosis_text.h"
#include "analysis/interrupt_costs.h"
#include "analysis/interrupt_impact.h"
#include "gui/views/code_link.h"
#include "gui/views/copy_button.h"
#include "gui/views/functions_scope.h"
#include "gui/views/program_picker.h"
#include "session/driver_names.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numeric>

// The DPC and ISR view: interrupts by routine and by CPU. It is a good example of a view with a
// background calculation that also depends on the names of functions.
namespace kprof::gui
{
namespace
{
constexpr double kLongMicros = 100;     // from this length on, an interrupt can be noticeable
constexpr float kTableWidth = 1440, kCpuWidth = 300;        // px at 96 DPI: minimum of the first table, and ideal width of a column of CPUs

std::string groupLabel(size_t group)
{
    auto limit = [](size_t i) { return kDurationLimits[i] >= 1000 ? std::format("{} ms", kDurationLimits[i] / 1000) : std::format("{} µs", kDurationLimits[i]); };
    if (!group) return "under " + limit(0);
    return group == kDurationLimits.size() ? "over " + limit(group - 1) : limit(group - 1) + " to " + limit(group);
}

// The distribution of the durations, in one cell. It uses a square root scale, because the long ones are
// few but matter most.
void drawHistogram(const InterruptCost& cost)
{
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, height = ImGui::GetTextLineHeight();
    const float step = std::floor(width / (float)cost.histogram.size());
    const double most = std::sqrt((double)std::ranges::max(cost.histogram));
    ImDrawList* list = ImGui::GetWindowDrawList();
    std::string help = "How long they took:";
    for (size_t i = 0; i < cost.histogram.size(); ++i)
    {
        const float x = at.x + step * (float)i, bottom = at.y + height;
        list->AddRectFilled({ x, bottom - px(1) }, { x + step - px(1), bottom }, palette().grid);
        if (!cost.histogram[i]) continue;
        const float bar = std::max(px(2), (float)(std::sqrt((double)cost.histogram[i]) / most) * height);
        const bool isLong = i && kDurationLimits[i - 1] >= kLongMicros;
        list->AddRectFilled({ x, bottom - bar }, { x + step - px(1), bottom }, isLong ? palette().warning : palette().interrupt);
        help += std::format("\n{}: {} ({})", groupLabel(i), formatCount(cost.histogram[i]), formatPercent(cost.histogram[i], cost.count));
    }
    ImGui::Dummy({ width, height });
    tooltip(help);
}

class InterruptsView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        if (context.trace().interrupts.empty())
        {
            emptyState("No DPCs or ISRs", "This capture has no interrupt events.");
            return;
        }
        const Trace& trace = context.trace();
        const Key key{ context.selection().range, context.selection().cpu, presenterFor(context) };
        const Costs* costs = costs_.get(context.document(), key, UsesNames::Yes, [key](const AnalysisContext& c, std::stop_token stop) { return calculate(c, key, stop); });

        // An interrupt runs on top of any thread, so the selected process and thread do not apply.
        std::string title = describeScope(trace, { .range = costs ? costs->key.range : key.range, .cpu = costs ? costs->key.cpu : key.cpu });
        if (costs) title += " · " + formatCount(costs->count) + (costs->count == 1 ? " interrupt" : " interrupts");
        std::vector<Notice> notices;
        if (context.selection().process || context.selection().thread)
            notices.push_back({ "Not limited to the process", "A DPC or ISR runs on top of whatever thread its CPU was running, so it belongs to no process. The time range and the CPU do apply.", false });

        // Side by side if the names fit without being cut. Otherwise one below the other or, in a short
        // panel, one at a time.
        const float width = ImGui::GetContentRegionAvail().x;
        const bool beside = width >= px(kTableWidth + 24 + kCpuWidth);
        const bool tall = ImGui::GetContentRegionAvail().y >= px(420), single = !beside && !tall;
        header_.draw(context, title, notices, costs_.stale(), !single ? std::function<void()>() : [&] {
            (showCpus_ ? copyCpus_ : copyRoutines_).button(context);
            ImGui::SameLine(0, px(8));
            showCpus_ = segmented("table", showCpus_, { { "By routine", "Which driver or part of Windows they belong to." }, { "By CPU", "How much of each CPU they take." } });
        });
        if (!costs)
        {
            if (costs_.error().empty()) emptyState("Calculating…", "Grouping interrupts by routine.");
            else emptyState("Calculation failed", costs_.error());
            return;
        }

        const ImVec2 space = ImGui::GetContentRegionAvail();
        ImVec2 size;
        if (beside) size.x = space.x - px(24) - std::clamp(space.x * 0.2f, px(kCpuWidth), px(kCpuWidth * 1.5f));
        else if (!single) size.y = std::max(space.y * 0.55f, space.y - px(16) - cpusHeight(costs->cpus.size(), width));
        if (!single || !showCpus_)
        {
            if (ImGui::BeginChild("routines", size, ImGuiChildFlags_NavFlattened)) drawRoutines(context, *costs, !single);
            ImGui::EndChild();
        }
        if (single && !showCpus_) return;
        if (beside) ImGui::SameLine(0, px(24));
        else if (!single) ImGui::Dummy({ 0, px(4) });
        if (ImGui::BeginChild("cpus", {}, ImGuiChildFlags_NavFlattened)) drawCpus(context, *costs, !single);
        ImGui::EndChild();
    }

private:
    struct Key
    {
        TimeRange range;
        std::optional<uint32_t> cpu;
        std::optional<Document::ProgramPick> presenter;     // whose frames count
        bool operator==(const Key&) const = default;
    };
    struct Costs
    {
        Key key;                                // what it was calculated for
        std::vector<InterruptCost> routines;    // of the chosen CPU
        std::vector<std::string> drivers;       // what each driver is; parallel to routines
        std::vector<InterruptImpact> impact;    // on the frames; parallel to routines
        uint32_t frames = 0;                    // looked at; 0 if nothing can be said about them
        int64_t frameTime = 0, taken = 0;       // and how much of it all of these took
        std::vector<CpuInterruptLoad> cpus;     // all of them, so that another one can be chosen
        size_t count = 0;
    };

    static Costs calculate(const AnalysisContext& c, const Key& key, std::stop_token stop)
    {
        // The analysis works on a whole trace, so it gets a copy with only these interrupts.
        const Trace& trace = c.trace();
        Trace part;
        part.frequency = trace.frequency;
        part.cpus = trace.cpus;
        size_t seen = 0;
        const TimeRange limits = eventLimits(trace, key.range);
        for (const Interrupt& interrupt : trace.interrupts)
        {
            if (seen++ % 65536 == 0 && stop.stop_requested()) return {};
            if ((interrupt.t1 > limits.t0 || interrupt.t0 >= limits.t0) && interrupt.t0 < limits.t1) part.interrupts.push_back(interrupt);
        }

        // The shares only count the time inside the range, but the durations are the real ones. So the few
        // interrupts that cross an edge are trimmed for the shares and restored for the durations.
        std::vector<std::pair<size_t, Interrupt>> trimmed;
        for (size_t i = 0; i < part.interrupts.size(); ++i)
            if (const Interrupt& interrupt = part.interrupts[i]; interrupt.t0 < limits.t0 || interrupt.t1 > limits.t1) trimmed.push_back({ i, interrupt });
        std::vector<Interrupt> inside;
        for (const auto& [index, interrupt] : trimmed) inside.push_back(trim(interrupt, part.interrupts, limits));
        for (size_t i = 0; i < trimmed.size(); ++i) part.interrupts[trimmed[i].first] = inside[i];
        Costs out{ .key = key, .cpus = interruptsByCpu(part, stop) };
        for (const auto& [index, interrupt] : trimmed) part.interrupts[index] = interrupt;

        if (key.cpu) std::erase_if(part.interrupts, [&](const Interrupt& i) { return i.cpu != *key.cpu; });
        out.count = part.interrupts.size();
        out.routines = interruptCosts(part, c.names(), stop);
        for (const InterruptCost& cost : out.routines)
        {
            if (stop.stop_requested()) return {};
            out.drivers.push_back(driverDescription(trace, cost.routine));
        }
        addImpact(out, trace, c.names(), stop);
        return out;
    }

    static void addImpact(Costs& out, const Trace& trace, FrameNamer& names, std::stop_token stop)
    {
        out.impact.resize(out.routines.size());
        if (!out.key.presenter) return;
        const FrameInterrupts found = interruptImpact(trace, { .process = out.key.presenter->process, .swapChain = out.key.presenter->swapChain,
            .t0 = out.key.range.t0, .t1 = out.key.range.t1, .cpu = out.key.cpu }, names, stop);
        out.frames = found.frames;
        out.frameTime = found.time;
        out.taken = found.taken;
        for (size_t i = 0; i < out.routines.size(); ++i)
            for (const InterruptImpact& impact : found.routines)
                if (impact.routine == out.routines[i].routine && impact.isr == out.routines[i].isr) out.impact[i] = impact;
    }

    static Interrupt trim(Interrupt interrupt, const std::vector<Interrupt>& all, TimeRange range)
    {
        // The own times of everything inside an interrupt add up to the time of what is directly nested in it.
        int64_t inside = 0;
        for (const Interrupt& other : all)
        {
            if (other.cpu != interrupt.cpu || other.t0 < interrupt.t0 || other.t1 > interrupt.t1 || (other.t0 == interrupt.t0 && other.t1 == interrupt.t1)) continue;
            const int64_t length = std::min(other.t1, range.t1) - std::max(other.t0, range.t0), own = other.t1 - other.t0;
            if (length > 0 && own > 0) inside += (int64_t)((double)length * (double)(own - other.nested) / (double)own);
        }
        interrupt.t0 = std::max(interrupt.t0, range.t0);
        interrupt.t1 = std::min(interrupt.t1, range.t1);
        interrupt.nested = std::min(inside, interrupt.t1 - interrupt.t0);
        return interrupt;
    }

    // The program whose frames the other views show. The desktop only counts if it is the one selected.
    std::optional<Document::ProgramPick> presenterFor(const ViewContext& context)
    {
        picker_.attach(context.document());
        if (picker_.empty()) return {};
        picker_.follow(context);
        if (!hasPrograms_) hasPrograms_ = mainPresenter(context.trace()) != kNoIndex;
        const PickedProgram& chosen = picker_.chosen();
        if (!*hasPrograms_ && context.selection().process != chosen.process) return {};
        return Document::ProgramPick{ chosen.process, chosen.swapChain };
    }

    static bool partial(const Trace& trace, const Costs& all) { return all.key.range.t0 > trace.start || all.key.range.t1 < trace.end; }

    static std::string impactHelp(const Trace& trace, const Costs& all, const InterruptImpact& impact)
    {
        if (!all.key.presenter) return "There are no frames in this capture.";
        const std::string& program = trace.processes[all.key.presenter->process].name;
        if (trace.schedule.runs.empty()) return "Not known: this capture does not say what each thread was doing.";
        if (!all.frames) return std::format("{} was not making a frame {}, or it was in a pause.", program, partial(trace, all) ? "in the selected time" : "that could be looked at");
        const std::string frames = std::format("{} {}", formatCount(all.frames), all.frames == 1 ? "frame" : "frames");
        std::string limits = partial(trace, all) ? " in the selected time" : "";
        if (all.key.cpu) limits += std::format(" on CPU {}", *all.key.cpu);
        if (!limits.empty()) limits = "\nOnly what it did" + limits + " counts.";
        if (!impact.total) return std::format("It did not hold up the {} of {} looked at.", frames, program) + limits;
        return std::format("Time it took from the threads that the frames of {} were waiting for: {} of the time of those frames.\nIt touched {} of {}, and {} at most in one.",
            program, formatPercent((double)impact.total, (double)all.frameTime), formatCount(impact.frames), frames, formatDuration(trace, impact.worst)) + limits;
    }

    // What all of them together did to the frames, because the totals alone look like a problem when they are not.
    static std::string impactSummary(const Trace& trace, const Costs& all)
    {
        if (!all.frames) return {};
        const std::string& program = trace.processes[all.key.presenter->process].name;
        const std::string when = partial(trace, all) ? " in the selected time" : "";
        std::string text;
        if (all.taken)
        {
            const double share = (double)all.taken / (double)all.frameTime;
            text = std::format("These took {} from the frames of {}{}, {} of their time.", formatDuration(trace, all.taken), program, when, share < 0.0001 ? "less than 0.01%" : formatPercent(share, 1));
        }
        else text = std::format("{} of these held up the frames of {}{}.", missingDataText(trace).empty() ? "None" : "As far as this capture shows, none", program, when);
        return text + " The totals are what they took from " + (all.key.cpu ? std::format("CPU {}.", *all.key.cpu) : "all the CPUs of the PC.");
    }

    // The title of a table when both are visible, with its copy button at the other end.
    static void drawTitle(ViewContext& context, const char* title, TableCopy& copy)
    {
        ImGui::AlignTextToFramePadding();
        heading(title);
        ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - CopyButton::widthOf(TableCopy::kLabel));
        copy.button(context);
    }

    enum Column { Routine, What, Kind, OnFrames, Count, Total, Median, P99, Longest, Long, Spread, Interval, Busiest, ColumnCount };

    // The distribution in words, for the tooltip and for copying.
    static std::string spreadText(const InterruptCost& cost)
    {
        std::string out;
        for (size_t i = 0; i < cost.histogram.size(); ++i)
            if (cost.histogram[i]) out += std::format("{}{}: {}", out.empty() ? "" : "; ", groupLabel(i), formatCount(cost.histogram[i]));
        return out;
    }

    // The texts of a row, by Column. The distribution is drawn, so it has none.
    static std::vector<std::string> cellsOf(const Trace& trace, const Costs& all, uint32_t row)
    {
        const InterruptCost& c = all.routines[row];
        auto micros = [&](int64_t ticks) { return formatMicros(trace.ms(ticks) * 1000); };
        const uint32_t cpu = busiestCpu(c);
        return { c.routine, all.drivers[row], c.isr ? "ISR" : "DPC", !all.frames ? "–" : all.impact[row].total ? formatMs(trace.ms(all.impact[row].total)) : "none",
            formatCount(c.count), formatMs(trace.ms(c.exclusive)), micros(c.median), micros(c.p99), micros(c.longest), formatCount(c.over100us), "",
            c.interval ? formatDuration(trace, c.interval) : "", std::to_string(cpu) + " (" + std::to_string((int)(100.0 * c.countByCpu[cpu] / c.count + 0.5)) + "%)" };
    }

    void drawRoutines(ViewContext& context, const Costs& all, bool titled)
    {
        const std::vector<InterruptCost>& costs = all.routines;
        if (costs.empty())
        {
            emptyState("No DPCs or ISRs here", "None ran in this time range on this CPU.");
            return;
        }
        const Trace& trace = context.trace();
        if (titled) drawTitle(context, "By routine", copyRoutines_);
        if (const std::string summary = impactSummary(trace, all); !summary.empty()) wrapped(palette().text, summary);
        if (!beginTable("table", ColumnCount, kTableWidth)) return;
        ImGui::TableSetupColumn("Routine", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("What it is", ImGuiTableColumnFlags_WidthStretch, 1);
        setupColumn("Type", 38);
        // With frames to look at, what matters of an interrupt is what it took from them.
        const bool byFrames = all.key.presenter && !trace.schedule.runs.empty();
        setupColumn("On frames", 82, kNumeric | (byFrames ? ImGuiTableColumnFlags_DefaultSort : 0));
        setupColumn("Count", 60, kNumeric);
        setupColumn("Total", 140, kNumeric | (byFrames ? 0 : ImGuiTableColumnFlags_DefaultSort));
        setupColumn("Median", 70, kNumeric);
        setupColumn("p99", 70, kNumeric);
        setupColumn("Max", 75, kNumeric);
        setupColumn("> 100 µs", 72, kNumeric);
        setupColumn("Durations", 82, ImGuiTableColumnFlags_NoSort);
        setupColumn("Interval", 80, kNumeric);
        setupColumn("CPU", 75, kNumeric);
        tableHeaders({
            { Kind, "ISR: the first answer to a device. DPC: the work it leaves for a moment later." },
            { OnFrames, "Time it took from the frames: only when it stopped a thread that a frame was waiting for." },
            { Total, "All its time added up, without other interrupts that ran on top of it." },
            { Median, "Half of the times it took this long or less." },
            { P99, "99 of every 100 took this long or less." },
            { Long, "How many times it took longer than 100 µs." },
            { Spread, "How many were short and how many long, from under 2 µs on the left to over 1 ms on the right." },
            { Interval, "Usual time from one start to the next." },
            { Busiest, "The CPU that handled it most often, and its share." } });

        const auto& rows = order_.sort(costs.size(), costs_.generation(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const InterruptCost &x = costs[a], &y = costs[b];
            switch (column)
            {
            case Routine: return x.routine <=> y.routine;
            case What: return all.drivers[a] <=> all.drivers[b];
            case Kind: return x.isr <=> y.isr;
            case OnFrames: return std::pair(all.impact[a].total, x.exclusive) <=> std::pair(all.impact[b].total, y.exclusive);
            case Count: return x.count <=> y.count;
            case Median: return x.median <=> y.median;
            case P99: return x.p99 <=> y.p99;
            case Longest: return x.longest <=> y.longest;
            case Long: return x.over100us <=> y.over100us;
            case Interval: return x.interval <=> y.interval;
            case Busiest: return busiestCpu(x) <=> busiestCpu(y);
            default: return x.exclusive <=> y.exclusive;
            }
        });

        copyRoutines_.table(context, rows, [&](uint32_t row) {
            std::vector<std::string> cells = cellsOf(trace, all, row);
            cells[Spread] = spreadText(costs[row]);
            return cells;
        });
        int64_t most = 0;                       // the largest value, for the length of the bars
        for (const InterruptCost& c : costs) most = std::max(most, c.exclusive);
        const std::string widest = formatMs(trace.ms(most));
        ImGuiListClipper clipper;
        clipper.Begin((int)rows.size());
        const int reveal = rowToReveal(context, costs, rows);
        if (reveal >= 0) clipper.IncludeItemByIndex(reveal);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const uint32_t row = rows[(size_t)i];
                const InterruptCost& c = costs[row];
                const std::vector<std::string> cells = cellsOf(trace, all, row);
                const bool selected = context.selection().function == c.routine;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (selectableRow(row, selected) && !endsDoubleClick())
                {
                    revealed_ = selected ? std::nullopt : std::optional(c.routine);     // it is already in view
                    context.select([function = revealed_](Selection& s) { s.function = function; });
                }
                if (codeRowLinks(context, c.routine))
                {
                    revealed_ = c.routine;
                    context.select(&anyProcess);
                }
                if (i == reveal) ImGui::SetScrollHereY(0.35f);
                cellText(cells[Routine]);
                ImGui::TableNextColumn();
                cellText(cells[What]);
                ImGui::TableNextColumn();
                text(cells[Kind]);
                ImGui::TableNextColumn();
                cellNumber(cells[OnFrames]);
                tooltip(impactHelp(trace, all, all.impact[row]));
                ImGui::TableNextColumn();
                cellNumber(cells[Count]);
                ImGui::TableNextColumn();
                cellBar(most > 0 ? (double)c.exclusive / (double)most : 0, palette().interrupt, cells[Total], widest);
                ImGui::TableNextColumn();
                cellNumber(cells[Median]);
                ImGui::TableNextColumn();
                cellNumber(cells[P99]);
                ImGui::TableNextColumn();
                // The color is not the only cue: the next column says how many were long.
                ImGui::PushStyleColor(ImGuiCol_Text, trace.ms(c.longest) * 1000 > kLongMicros ? palette().warning : palette().text);
                cellNumber(cells[Longest]);
                ImGui::PopStyleColor();
                ImGui::TableNextColumn();
                cellNumber(cells[Long]);
                ImGui::TableNextColumn();
                drawHistogram(c);
                ImGui::TableNextColumn();
                cellNumber(cells[Interval]);
                ImGui::TableNextColumn();
                cellNumber(cells[Busiest]);
                tooltip("The CPU that handled it most often, and its share.");
            }
        endTable();
    }

    // A routine selected in another view is scrolled into view once.
    int rowToReveal(ViewContext& context, const std::vector<InterruptCost>& costs, const std::vector<uint32_t>& rows)
    {
        const std::optional<std::string>& wanted = context.selection().function;
        if (wanted == revealed_ || costs_.stale()) return -1;
        revealed_ = wanted;
        auto found = std::ranges::find_if(rows, [&](uint32_t row) { return costs[row].routine == wanted; });
        if (found == rows.end()) return -1;
        context.animate();
        return (int)(found - rows.begin());
    }

    static uint32_t busiestCpu(const InterruptCost& cost)
    {
        return (uint32_t)(std::ranges::max_element(cost.countByCpu) - cost.countByCpu.begin());
    }

    // The CPUs go in as many columns as fit, because a single one would take the whole view on a PC with many CPUs.
    static int cpuColumns(size_t cpus, float width) { return std::clamp((int)(width / px(kCpuWidth + 60)), 1, (int)std::max<size_t>((cpus + 3) / 4, 1)); }

    static float cpusHeight(size_t cpus, float width)
    {
        const size_t columns = (size_t)cpuColumns(cpus, width), rows = (cpus + columns - 1) / columns;
        return ImGui::GetFrameHeightWithSpacing() + (float)(rows + 1) * (ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().CellPadding.y + 1);
    }

    void drawCpus(ViewContext& context, const Costs& costs, bool titled)
    {
        const std::vector<CpuInterruptLoad>& cpus = costs.cpus;
        const double wall = (double)costs.key.range.length();
        double most = 0;
        for (const CpuInterruptLoad& c : cpus) most = std::max(most, (double)(c.dpc + c.isr));

        if (titled) drawTitle(context, "By CPU", copyCpus_);
        const float width = ImGui::GetContentRegionAvail().x, gap = px(32);
        const uint32_t columns = (uint32_t)cpuColumns(cpus.size(), width), count = (uint32_t)cpus.size(), rows = (count + columns - 1) / columns;
        for (uint32_t column = 0; column < columns; ++column)
        {
            if (column) ImGui::SameLine(0, gap);
            ImGui::PushID((int)column);
            const bool open = ImGui::BeginTable("cpus", 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoPadOuterX, { std::floor((width - gap * (float)(columns - 1)) / (float)columns), 0 });
            if (!open) { ImGui::PopID(); continue; }
            setupColumn("CPU", 32);
            setupColumn("DPC", 0, kNumeric);
            setupColumn("ISR", 0, kNumeric);
            tableHeaders({
                { 1, "How much of the time of this CPU went to DPCs, the work that interrupts leave for a moment later." },
                { 2, "How much of the time of this CPU went to ISRs, the first answer to a device." } });
            if (!column)
            {
                std::vector<uint32_t> all(count);
                std::iota(all.begin(), all.end(), 0u);
                copyCpus_.table(context, all, [&](uint32_t i) -> std::vector<std::string> {
                    return { std::to_string(i), formatPercent((double)cpus[i].dpc, wall), formatPercent((double)cpus[i].isr, wall) };
                });
            }
            for (uint32_t i = column * rows; i < std::min((column + 1) * rows, count); ++i)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (selectableRow(i, context.selection().cpu == i))
                    context.select([i](Selection& s) { s.cpu = s.cpu == i ? std::nullopt : std::optional(i); });
                text(std::to_string(i));
                for (int64_t ticks : { cpus[i].dpc, cpus[i].isr })
                {
                    ImGui::TableNextColumn();
                    // The bar is relative to the busiest CPU, and the figure is the share of the total time.
                    cellBar(most > 0 ? (double)ticks / most : 0, palette().interrupt, formatPercent((double)ticks, wall));
                }
            }
            ImGui::EndTable();
            ImGui::PopID();
        }
    }

    ScopeHeader header_;
    Query<Key, Costs> costs_;
    RowOrder order_;
    TableCopy copyRoutines_, copyCpus_;
    int showCpus_ = 0;                          // which of the two tables is shown in a short panel
    ProgramPicker picker_;
    std::optional<bool> hasPrograms_;           // whether something besides the desktop drew frames
    std::optional<std::string> revealed_;       // last selected routine that was scrolled into view
};

const RegisterView registration{ { "interrupts", "DPC and ISR", DockArea::Bottom, 40, "What each driver takes from the CPUs" }, makeView<InterruptsView> };
}
}
