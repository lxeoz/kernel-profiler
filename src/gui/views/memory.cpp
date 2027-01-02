#include "analysis/memory_requests.h"
#include "analysis/process_label.h"
#include "analysis/program_choice.h"
#include "analysis/system_series.h"
#include "gui/theme.h"
#include "gui/view.h"
#include "gui/views/code_link.h"
#include "gui/views/copy_button.h"
#include "gui/views/functions_scope.h"

#include <algorithm>
#include <format>

// The Memory view: how much memory and video memory each program takes up. The Timeline shows it over time.
namespace kprof::gui
{
namespace
{
struct MemoryData
{
    TimeRange range;
    std::vector<ProgramMemory> programs;
    std::optional<StepSeries::Extremes> inUse;              // of the whole PC
    uint64_t total = 0, low = 0, mostPromised = 0;
    std::optional<uint32_t> shown;                          // the selected program or the game, which has more details
    std::vector<VideoMemorySeries> video;                   // its own
};

MemoryData memoryData(const Trace& trace, TimeRange range, std::optional<uint32_t> process)
{
    MemoryData data{ .range = range, .programs = memoryByProgram(trace, range.t0, range.t1), .inUse = memoryInUse(trace).within(range.t0, range.t1), .total = totalMemory(trace), .low = lowMemory(trace), .shown = process };
    for (const MemoryReading& reading : trace.system.memory)
        if (reading.time < range.t1 && reading.time + trace.frequency >= range.t0) data.mostPromised = std::max(data.mostPromised, reading.commit);
    if (process) data.video = videoMemory(trace, *process);
    return data;
}

struct MemoryKey
{
    TimeRange range;
    std::optional<uint32_t> process;
    bool operator==(const MemoryKey&) const = default;
};

std::string signedSize(int64_t bytes) { return bytes ? (bytes > 0 ? "+" : "−") + sizeText((uint64_t)std::abs(bytes)) : std::string(); }

class MemoryView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        const Trace& trace = context.trace();
        const SystemState& system = trace.system;
        if (system.memory.empty() && system.processMemory.empty() && system.videoMemory.empty())
        {
            emptyState("Memory was not recorded", "Only \"Everything\" (diagnose) records how much memory each program uses.");
            return;
        }
        const Selection& selection = context.selection();
        const MemoryKey key{ selection.range, selection.process };
        const MemoryData* data = data_.get(context.document(), key, UsesNames::No, [key](const AnalysisContext& c, std::stop_token) { return memoryData(c.trace(), key.range, key.process ? key.process : mainProgram(c)); });

        std::vector<Notice> notices;
        if (system.processMemory.empty()) notices.push_back({ "Only video memory by program", "How much normal memory each program uses was not recorded in this capture. Record again to see it." });
        const bool canAsk = requestsRecorded(trace), asking = canAsk && whoAsked_;
        header_.draw(context, describeScope(trace, { .range = data ? data->range : key.range, .process = asking ? key.process : std::nullopt }), notices, asking ? costs_.stale() : data_.stale(), [&] {
            (asking ? copyCosts_ : copy_).button(context);
            if (!canAsk) return;
            ImGui::SameLine(0, px(8));
            whoAsked_ = segmented("table", whoAsked_, { { "By program", "How much memory each program has." }, { "Who asked for it", "Which functions asked Windows for memory, and how much they did not give back." } });
        });
        if (asking)
        {
            drawCosts(context, key);
            return;
        }
        if (!data)
        {
            if (data_.error().empty()) emptyState("Calculating…", "Finding out how much memory each program had.");
            else emptyState("Calculation failed", data_.error());
            return;
        }
        drawFacts(trace, *data);
        ImGui::Dummy({ 0, px(6) });
        if (data->programs.empty()) emptyState("Nothing here", "No program has a reading in this selection.");
        else drawPrograms(context, *data);
    }

private:
    static std::optional<uint32_t> mainProgram(const AnalysisContext& c)
    {
        if (!c.trace().graphics.frames.empty())
            if (const auto game = presentingProcess(c.trace(), {})) return *game;
        return std::nullopt;
    }

    static void drawFacts(const Trace& trace, const MemoryData& data)
    {
        const Palette& p = palette();
        std::vector<Fact> facts;
        if (data.inUse)
        {
            const uint64_t free = data.total - data.inUse->most;
            facts.push_back({ "Most in use", sizeText(data.inUse->most), "of " + sizeText(data.total), "Of the whole PC, without copies of files that Windows can drop at once." });
            facts.push_back({ "Least available", sizeText(free), {}, "With less than " + sizeText(data.low) + ", Windows starts taking memory away from the programs that are using it.", free < data.low ? p.warning : 0 });
        }
        if (data.mostPromised) facts.push_back({ "Most promised", sizeText(data.mostPromised), {}, "To all the programs, in memory or in the page file." });
        for (const VideoMemorySeries& card : data.video)
        {
            const auto used = card.used.within(data.range.t0, data.range.t1), budget = card.budget.within(data.range.t0, data.range.t1), moved = card.movedOut.within(data.range.t0, data.range.t1);
            if (!used) continue;
            const bool over = budget && used->most > budget->least;
            facts.push_back({ "Video memory", sizeText(used->most), budget ? "of " + sizeText(budget->least) : "",
                std::format("The most that {} used in the graphics card{}.", trace.processes[*data.shown].name, budget ? ", and the least that Windows was letting it use" : ""), over ? p.warning : 0 });
            if (moved && moved->most) facts.push_back({ "Did not fit", sizeText(moved->most), {}, "Video memory that was moved to normal memory, which is much slower for the graphics card.", p.warning });
        }
        if (!facts.empty()) factStrip("facts", facts);
    }

    void drawCosts(ViewContext& context, const MemoryKey& key)
    {
        const Trace& trace = context.trace();
        const std::vector<MemoryCost>* costs = costs_.get(context.document(), key, UsesNames::Yes, [key](const AnalysisContext& c, std::stop_token stop) {
            const TimeRange limits = eventLimits(c.trace(), key.range);
            MemoryScope scope{ .t0 = limits.t0, .t1 = limits.t1 };
            if (key.process) scope.processes = { *key.process };
            return memoryCosts(c.trace(), c.names(), scope, stop);
        });
        if (!costs)
        {
            if (costs_.error().empty()) emptyState("Calculating…", "Adding up what each function asked for.");
            else emptyState("Calculation failed", costs_.error());
            return;
        }
        if (costs->empty())
        {
            emptyState("Nobody asked for memory here", "In this selection, no program asked Windows for more memory.");
            return;
        }
        enum { Function, Program, Kept, Asked, Requests, Count };
        if (!beginTable("costs", Count, 900)) return;
        setupColumn("Function", 0);
        setupColumn("Program", 180);
        setupColumn("Not given back", 150, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("Asked for", 100, kNumeric);
        setupColumn("Requests", 90, kNumeric);
        tableHeaders({
            { Function, "The first one that is not of Windows. It is the one that ran out of room, not always the one that uses it most." },
            { Kept, "Of what it asked for, what it still had at the end of the selection." },
            { Asked, "The large blocks that it asked Windows for. The small pieces of each object come out of them and do not count." } });
        const auto& sorted = costOrder_.sort(costs->size(), costs_.generation(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const MemoryCost &x = (*costs)[a], &y = (*costs)[b];
            switch (column)
            {
            case Function: return x.function <=> y.function;
            case Program: return trace.processes[x.process].name <=> trace.processes[y.process].name;
            case Asked: return x.bytes <=> y.bytes;
            case Requests: return x.requests <=> y.requests;
            default: return x.kept <=> y.kept;
            }
        });
        auto cells = [&](const MemoryCost& cost) {
            const Process& process = trace.processes[cost.process];
            return std::vector<std::string>{ cost.function.empty() ? "Unknown" : cost.function, processLabelWithPid(process), cost.kept ? sizeText(cost.kept) : "", sizeText(cost.bytes), formatCount(cost.requests) };
        };
        copyCosts_.table(context, sorted, [&](uint32_t row) { return cells((*costs)[row]); });
        uint64_t most = 1;
        for (const MemoryCost& cost : *costs) most = std::max(most, cost.kept);
        ImGuiListClipper clipper;
        clipper.Begin((int)sorted.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const uint32_t row = sorted[(size_t)i];
                const MemoryCost& cost = (*costs)[row];
                const std::vector<std::string> texts = cells(cost);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                selectableRow(row, false);
                if (!cost.function.empty()) codeRowLinks(context, cost.function);
                tooltip("The first one that is not of Windows. It is the one that ran out of room, not always the one that uses it most:\nthe small pieces of each object come out of the large ones that are asked for here.");
                cellText(texts[Function]);
                ImGui::TableNextColumn();
                cellText(texts[Program]);
                ImGui::TableNextColumn();
                if (cost.kept) cellBar((double)cost.kept / (double)most, palette().otherProcess, texts[Kept], "999 bytes");
                tooltip("What it still had at the end of the selection.");
                for (int column = Asked; column < Count; ++column)
                {
                    ImGui::TableNextColumn();
                    cellNumber(texts[(size_t)column]);
                }
            }
        endTable();
    }

    enum Column { Name, InRam, Own, Promised, Grew, MostInRam, MostPromised, Video, MostVideo, MovedOut, ColumnCount };

    void drawPrograms(ViewContext& context, const MemoryData& data)
    {
        const Trace& trace = context.trace();
        const std::vector<ProgramMemory>& programs = data.programs;
        if (!beginTable("table", ColumnCount, 1400)) return;
        setupColumn("Program", 0);
        setupColumn("In memory", 150, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("Only its own", 100, kNumeric);
        setupColumn("Promised", 90, kNumeric);
        setupColumn("Change", 90, kNumeric);
        setupColumn("Most in memory", 118, kNumeric);
        setupColumn("Most promised", 110, kNumeric);
        setupColumn("Video memory", 150, kNumeric);
        setupColumn("Most video", 90, kNumeric);
        setupColumn("Did not fit", 88, kNumeric);
        tableHeaders({
            { InRam, "At the end of the selection, counting what it shares with others." },
            { Own, "Of what is in memory, what no other program shares." },
            { Promised, "What Windows has guaranteed it, in memory or in the page file." },
            { Grew, "Of what it was promised, from the start of the selection to its end." },
            { MostInRam, "The most that it had in memory during the selection." },
            { MostPromised, "The most that it was promised during the selection." },
            { Video, "In the graphics card, at the end of the selection." },
            { MostVideo, "The most that it had in the graphics card during the selection." },
            { MovedOut, "Video memory that was moved to normal memory because the graphics card was full." } });

        const auto& sorted = order_.sort(programs.size(), data_.generation(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const ProgramMemory &x = programs[a], &y = programs[b];
            switch (column)
            {
            case Name: return trace.processes[x.process].name <=> trace.processes[y.process].name;
            case Own: return x.own <=> y.own;
            case Promised: return x.promised <=> y.promised;
            case Grew: return x.grew <=> y.grew;
            case MostInRam: return x.mostInRam <=> y.mostInRam;
            case MostPromised: return x.mostPromised <=> y.mostPromised;
            case Video: return x.video <=> y.video;
            case MostVideo: return x.mostVideo <=> y.mostVideo;
            case MovedOut: return x.mostMovedOut <=> y.mostMovedOut;
            default: return x.inRam <=> y.inRam;
            }
        });
        copy_.table(context, sorted, [&](uint32_t row) { return cellsOf(trace, programs[row]); });
        uint64_t most = 1, mostVideo = 1;           // the largest values, for the length of the bars
        for (const ProgramMemory& program : programs) most = std::max(most, program.inRam), mostVideo = std::max(mostVideo, program.video);
        ImGuiListClipper clipper;
        clipper.Begin((int)sorted.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) drawRow(context, programs[sorted[(size_t)i]], most, mostVideo);
        endTable();
    }

    // The texts of a row, by Column.
    static std::vector<std::string> cellsOf(const Trace& trace, const ProgramMemory& program)
    {
        const Process& process = trace.processes[program.process];
        auto size = [](uint64_t bytes) { return bytes ? sizeText(bytes) : std::string(); };
        return { processLabelWithPid(process), size(program.inRam), size(program.own), size(program.promised), signedSize(program.grew), size(program.mostInRam), size(program.mostPromised),
            size(program.video), size(program.mostVideo), size(program.mostMovedOut) };
    }

    static void drawRow(ViewContext& context, const ProgramMemory& program, uint64_t most, uint64_t mostVideo)
    {
        const bool selected = context.selection().process == program.process;
        const std::vector<std::string> cells = cellsOf(context.trace(), program);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (selectableRow(program.process, selected))
            context.select([process = program.process, selected](Selection& s) {
                s.thread.reset();
                s.process = selected ? std::nullopt : std::optional(process);
            });
        tooltip(selected ? "Click to go back to the game." : "Click to see it over time in the Timeline.");
        cellText(cells[Name]);
        for (int column = InRam; column < ColumnCount; ++column)
        {
            ImGui::TableNextColumn();
            const std::string& cell = cells[(size_t)column];
            if (column == InRam && program.inRam) cellBar((double)program.inRam / (double)most, palette().otherProcess, cell, "999 bytes");
            else if (column == Video && program.video) cellBar((double)program.video / (double)mostVideo, palette().gpu, cell, "999 bytes");
            else cellNumber(cell);
            switch (column)
            {
            case InRam:    tooltip("At the end of the selection, counting what it shares with others."); break;
            case Own:      tooltip("Of what is in memory, what no other program shares."); break;
            case Promised: tooltip("What Windows has guaranteed it, in memory or in the page file."); break;
            case Grew:     tooltip("Of what it was promised, from the start of the selection to its end."); break;
            case Video:    tooltip("In the graphics card, at the end of the selection."); break;
            case MovedOut: tooltip("Video memory that was moved to normal memory because the graphics card was full."); break;
            default:       break;
            }
        }
    }

    ScopeHeader header_;
    Query<MemoryKey, MemoryData> data_;
    Query<MemoryKey, std::vector<MemoryCost>> costs_;
    RowOrder order_, costOrder_;
    TableCopy copy_, copyCosts_;
    bool whoAsked_ = false;
};

const RegisterView registration{ { "memory", "Memory", DockArea::Bottom, 47, "How much memory and video memory each program uses" }, makeView<MemoryView> };
}
}
