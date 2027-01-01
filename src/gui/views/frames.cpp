#include "analysis/frame_text.h"
#include "gui/views/copy_button.h"
#include "gui/views/frames_charts.h"
#include "gui/views/functions_scope.h"
#include "gui/views/program_picker.h"
#include "gui/views/stutters_details.h"
#include "gui/widgets.h"

#include <algorithm>
#include <format>

// The Frames view: how fast and how even the game ran, how long its frames took to reach the screen and
// what limited it. Stutters explains why a particular frame was late.
namespace kprof::gui
{
namespace
{
constexpr float kWide = 940, kSideColumn = 340, kColumns = 720;      // px at 96 DPI. From kColumns on, the parts of the details fit side by side

struct ProgramKey
{
    uint32_t process = 0;
    uint64_t swapChain = 0;
    bool operator==(const ProgramKey&) const = default;
};
struct StatsKey
{
    SharedFrames data;
    TimeRange range;
    bool operator==(const StatsKey&) const = default;
};

class FramesView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        picker_.attach(context.document());
        if (picker_.empty())
        {
            emptyState("No frames in this capture", picker_.noGame() + " To see them, record with \"Everything\" while the game is running.");
            return;
        }
        picker_.follow(context);
        if (picker_.drawNoGame(context)) return;
        if (ImGui::BeginChild("page", {}, ImGuiChildFlags_NavFlattened)) drawPage(context);
        ImGui::EndChild();
    }

private:
    void drawPage(ViewContext& context)
    {
        const PickedProgram program = picker_.chosen();
        const SharedFrames* shared = data_.get(context.document(), { program.process, program.swapChain }, UsesNames::Yes,
            [program](const AnalysisContext& c, std::stop_token stop) { return framesData(c, program.process, program.swapChain, stop); });
        // The names of its functions are needed to tell sleeping on purpose from other waits.
        context.document().requestSymbols(program.process);
        ImGui::AlignTextToFramePadding();
        picker_.draw(context);
        if (!shared || data_.stale())
        {
            if (!data_.error().empty() && !data_.running()) emptyState("The frames could not be measured", data_.error());
            else emptyState("Measuring the frames…", "Looking at what each one was waiting for.");
            return;
        }
        const SharedFrames data = *shared;      // a copy, because the pointer is only valid until the next get
        if (!data->whole.frames)
        {
            if (!picker_.noGame().empty()) warningBanner("no game", picker_.noGame() + " What follows is about the one chosen above.", false);
            emptyState("Too few frames", "This program did not draw enough for there to be anything to measure.");
            return;
        }

        const TimeRange range = rangeOf(context, *data);
        const TimeRange all{ context.trace().start, context.trace().end };
        const FrameStats* stats = &data->whole;
        bool ready = true;
        if (range != all)
        {
            stats = stats_.get(context.document(), { data, range }, UsesNames::No,
                [data, range](const AnalysisContext& c, std::stop_token) { return frameStats(c.trace(), data->series, range.t0, range.t1); });
            ready = stats && !stats_.stale();
            if (!stats) stats = &data->whole;
        }
        drawRange(context, *data, *stats, range, ready);
        if (!picker_.noGame().empty()) warningBanner("no game", picker_.noGame() + " What follows is about the one chosen above.", false);
        if (stats->frames) factStrip("figures", mainFigures(*stats));
        else paragraph("No frame ended in that range.", palette().text);
        ImGui::Dummy({ 0, px(4) });

        const ImVec2 room = ImGui::GetContentRegionAvail();
        const bool wide = room.x >= px(kWide);
        const float side = px(kSideColumn), gap = px(24);
        if (ImGui::BeginChild("charts", { wide && stats->frames ? room.x - side - gap : 0, 0 }, ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened))
        {
            const float top = ImGui::GetCursorPosY();
            if (stats->frames) drawLimit(*data, *stats);
            charts_.draw(context, data, *stats, wide ? room.y - (ImGui::GetCursorPosY() - top) : 0);
        }
        ImGui::EndChild();
        if (!stats->frames) return;
        if (wide) ImGui::SameLine(0, gap);
        if (beginPanel("details")) drawDetails(context.trace(), *stats);
        endPanel();
    }

    // Selecting a slow frame in Stutters limits the range to it, but the figures of a single frame say nothing, so they are for the whole capture.
    static TimeRange rangeOf(const ViewContext& context, const FramesData& data)
    {
        const Selection& s = context.selection();
        const TimeRange all{ context.trace().start, context.trace().end };
        if (s.range.empty()) return all;
        if (!s.frame) return s.range;
        const FrameFacts* chosen = findFrame(data.series, *s.frame);
        return chosen && s.range == TimeRange{ chosen->window.t0, chosen->window.t1 } ? all : s.range;
    }

    // In the line with the program: the part of the capture that the figures are about, and the button to copy them.
    void drawRange(ViewContext& context, const FramesData& data, const FrameStats& stats, TimeRange range, bool ready)
    {
        constexpr const char *kCopy = "Copy figures", *kWhole = "Whole capture";
        const Trace& trace = context.trace();
        const TimeRange all{ trace.start, trace.end };
        ImGui::SameLine(0, px(20));
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - CopyButton::widthOf(kCopy);
        if (range != all)
        {
            const std::string only = std::format("Only from second {:.2f} to {:.2f}", trace.ms(range.t0 - trace.start) / 1000, trace.ms(range.t1 - trace.start) / 1000);
            const bool fits = ImGui::GetCursorPosX() + ImGui::CalcTextSize(only.c_str()).x + ImGui::CalcTextSize(kWhole).x + px(26) <= right;
            if (!fits)
            {
                ImGui::NewLine();
                ImGui::AlignTextToFramePadding();
            }
            coloredText(palette().accent, only);
            ImGui::SameLine(0, px(10));
            if (link(kWhole)) context.select([all](Selection& s) { s.range = all; });
            ImGui::SameLine();
        }
        ImGui::SetCursorPosX(std::max(right, ImGui::GetCursorPosX()));
        if (!copy_.draw(context, kCopy, "Copy the figures and the details beside the charts as text.", ready && stats.frames)) return;
        const Process& process = trace.processes[data.series.process];
        copy_.copy(context, figuresText(trace, data, stats, std::format("{} ({}) · {}", process.name, process.pid, describeRange(trace, range))));
    }

    static void drawLimit(const FramesData& data, const FrameStats& stats)
    {
        const LimitText limit = limitText(stats, data.series);
        ImGui::PushFont(fonts().strong, kSubtitleSize);
        if (data.series.limitsKnown && !data.series.onDemand && stats.limit.limit != FrameLimit::Unclear) colorSwatch(limitColor(stats.limit.limit));
        paragraph("What limits it: " + limit.title, palette().text);
        ImGui::PopFont();
        paragraph(limit.detail, palette().muted);
        if (const std::string generated = generationText(data.generation); !generated.empty()) warningBanner("generation", generated, false);
        ImGui::Dummy({ 0, px(6) });
    }

    // ---- The other figures

    static void drawRows(const char* id, const std::vector<Fact>& facts)
    {
        if (facts.empty() || !ImGui::BeginTable(id, 2)) return;
        // Without explicit sizes the columns would only be as wide as their texts.
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        for (const Fact& fact : facts)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            hintedText(fact.label, fact.help);
            ImGui::TableNextColumn();
            cellNumber(fact.value);
        }
        ImGui::EndTable();
    }

    static void drawDetails(const Trace& trace, const FrameStats& stats)
    {
        auto times = [&] {
            heading(std::string(kTimesTitle) + ", ms");
            ImGui::Dummy({ 0, px(2) });
            drawDistribution(stats.distribution, stats.frames, px(150));
            if (stats.distribution.beyond) mutedText(std::format("{} more took longer", formatCount(stats.distribution.beyond)));
            drawRows("times", timeFigures(stats));
        };
        auto averages = [&] {
            heading(kAveragesTitle);
            drawRows("averages", averageFigures(stats));
            if (!stats.latency.count) paragraph(kNoLatency, palette().muted);
        };
        auto screen = [&] {
            heading(kScreenTitle);
            for (const std::string& line : screenLines(trace, stats)) paragraph(line, palette().text);
        };
        if (ImGui::GetContentRegionAvail().x < px(kColumns))
        {
            times();
            sectionGap();
            averages();
            sectionGap();
            screen();
            return;
        }
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, { px(14), 0 });
        const bool open = ImGui::BeginTable("parts", 3, ImGuiTableFlags_NoPadOuterX);
        ImGui::PopStyleVar();
        if (!open) return;
        for (const char* part : { "times", "averages", "screen" }) ImGui::TableSetupColumn(part, ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextColumn();
        times();
        ImGui::TableNextColumn();
        averages();
        ImGui::TableNextColumn();
        screen();
        ImGui::EndTable();
    }

    ProgramPicker picker_;
    Query<ProgramKey, SharedFrames> data_;
    Query<StatsKey, FrameStats> stats_;
    FrameCharts charts_;
    CopyButton copy_;
};

const RegisterView registration{ { "frames", "Frames", DockArea::Main, 30, "How fast and how even, and what keeps the game from going faster" }, makeView<FramesView> };
}
}
