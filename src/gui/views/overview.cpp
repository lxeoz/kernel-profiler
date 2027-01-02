#include "analysis/diagnosis_text.h"
#include "analysis/pc_use.h"
#include "analysis/process_label.h"
#include "analysis/program_choice.h"
#include "analysis/system_notes.h"
#include "gui/views/copy_button.h"
#include "gui/view.h"
#include "gui/views/findings_list.h"
#include "gui/views/overview_data.h"
#include "gui/views/program_picker.h"
#include "gui/views/view_parts.h"
#include "gui/widgets.h"

#include <algorithm>
#include <optional>
#include <span>
#include <vector>

// The Overview view: what stands out, for a user who opens a capture to find out what is wrong. First the
// answer, its figures and what cost time. Below, what was recorded, on which PC and which programs used the CPU.
namespace kprof::gui
{
namespace
{
constexpr float kProcessesWidth = 760;      // px at 96 DPI; with less, the table scrolls sideways

class OverviewView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        // The page is longer than the window, so everything goes one below the other and the tables have a fixed height.
        if (beginPage("page")) drawPage(context);
        ImGui::EndChild();
    }

private:
    // Extra space between two parts.
    static void gap() { ImGui::Dummy({ 0, px(16) }); }

    void drawPage(ViewContext& context)
    {
        picker_.attach(context.document());
        if (picker_.hasChoice())
        {
            picker_.drawPicked(context);
            ImGui::Dummy({ 0, px(2) });
        }
        const std::optional<Document::ProgramPick> picked = context.document().pickedProgram();
        const OverviewData* data = data_.get(context.document(), picked, UsesNames::Yes, [picked](const AnalysisContext& c, std::stop_token stop) { return studyOverview(c, picked, stop); });
        if (data_.stale()) data = nullptr;          // it is about the program chosen before
        bool programs = false;
        if (data)
        {
            if (data->process != kNoIndex) context.document().requestSymbols(data->process);
            const std::vector<Fact> figures = keyFigures(*data);
            drawAnswer(context, data->findings, figures);
            drawNamesNote(context, data->names);
            if (!figures.empty())
            {
                ImGui::Dummy({ 0, px(4) });
                factStrip("frames", figures);
                ImGui::Dummy({ 0, 0 });
                drawChart(context, *data);
            }
            const bool hurts = data->findings.count(FindingTone::Hurts) > 0;
            if (hurts || std::ranges::any_of(data->findings.list, [](const Finding& f) { return f.tone == FindingTone::Capture && isListed(f); }))
            {
                gap();
                if (hurts) heading("What cost the time");
                programs = drawFindings(context, data->findings);
            }
            if (data->process == kNoIndex)
            {
                ImGui::Dummy({ 0, px(4) });
                wrapped(palette().muted, framesRecorded(context.trace()) == FramesRecorded::No ? "To find out why a game stutters, choose \"Everything\" in the Capture menu and record while you play for half a minute or more."
                    : "To find out why a game stutters, start the game first, record while you play for half a minute or more, and then stop.");
            }
            if (data->findings.count(FindingTone::Note))
            {
                gap();
                heading("Good to know");
                programs |= drawNotes(context, data->findings);
            }
        }
        else
        {
            const bool failed = !data_.error().empty() && !data_.running();
            ImGui::PushFont(fonts().strong, kTitleSize);
            text(failed ? "What stands out could not be worked out" : "Looking for what stands out…");
            ImGui::PopFont();
            mutedText(failed ? data_.error() : "Following what each frame was waiting for.");
        }

        gap();
        heading("The recording");
        drawFacts(context.trace(), context.usage());
        if (context.usage().estimated) mutedText(kEstimatedUsage);
        gap();
        if (programs) ImGui::SetScrollHereY(0);
        drawTables(context, data);
        ImGui::Dummy({ 0, px(8) });
    }

    static void drawAnswer(ViewContext& context, const Findings& findings, std::span<const Fact> figures)
    {
        const char *label = "Copy summary", *share = "Share as an image…";
        const bool measured = !figures.empty() && context.services().shareImage;
        const float width = ImGui::GetContentRegionAvail().x, between = px(20), copy = ImGui::CalcTextSize(label).x, button = copy + (measured ? between + ImGui::CalcTextSize(share).x : 0);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        drawHeadline(findings, width - button - px(24));
        const ImVec2 after = ImGui::GetCursorScreenPos();
        // Aligned with the title, which has a larger font.
        ImGui::SetCursorScreenPos({ at.x + width - button, at.y + px(9) });
        if (copyLink(context, label, "What stands out, the key figures and what cost the time, as plain text to paste in a chat"))
            copyText(context, summaryText(findings, figures));
        if (measured)
        {
            // At a fixed position, whether the other button says "Copied" or not.
            ImGui::SetCursorScreenPos({ at.x + width - button + copy + between, at.y + px(9) });
            if (link(share)) context.services().shareImage();
            tooltip("The result in a picture, to paste in Discord, Reddit or any chat. You see it before it is copied.");
        }
        ImGui::SetCursorScreenPos(after);
    }

    void drawChart(ViewContext& context, const OverviewData& data)
    {
        beginPanel("chart");
        const float width = ImGui::GetContentRegionAvail().x, gapX = px(20);
        const float links = ImGui::CalcTextSize("All the figures").x + (data.slowFrames ? gapX + ImGui::CalcTextSize("Every slow frame").x : 0);
        const bool beside = width - links >= px(560);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (data.chart.slow.empty()) mutedText("No slow frames");
        else causeFilter(data.chart.byCause, lit_, beside ? width - links - px(24) : width);
        if (beside)
        {
            const ImVec2 after = ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos({ at.x + width - links, at.y + px(data.chart.slow.empty() ? 0.0f : 4.0f) });
            drawFrameLinks(context, data, gapX);
            ImGui::SetCursorScreenPos(after);
        }
        drawGameChart(context, data.chart, lit_);
        if (!beside) drawFrameLinks(context, data, gapX);
        endPanel();
    }

    static void drawFrameLinks(ViewContext& context, const OverviewData& data, float between)
    {
        auto open = [&](const char* label, const char* view, const char* help) {
            if (link(label))
            {
                context.select([process = data.process](Selection& s) { s.process = process; s.thread.reset(); s.slow.reset(); });
                context.reveal(view);
            }
            tooltip(help);
        };
        open("All the figures", "frames", "Opens Frames, with the figures of all of them.");
        if (!data.slowFrames) return;
        ImGui::SameLine(0, between);
        open("Every slow frame", "stutters", "Opens Stutters, with the causes and the list of slow frames.");
    }

    // Side by side if the names fit without being cut; otherwise one below the other.
    void drawTables(ViewContext& context, const OverviewData* data)
    {
        const float width = ImGui::GetContentRegionAvail().x, line = ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.y * 2;
        // As tall as its content, up to most of the window. Longer lists scroll.
        const float most = std::max(px(260), ImGui::GetWindowHeight() * 0.75f), top = ImGui::GetTextLineHeightWithSpacing();
        const float height = std::min(most, top + line * (float)(context.usage().processes.size() + 1) + px(4));
        const bool environment = !context.trace().environment.empty(), beside = width >= px(kProcessesWidth + 332);
        const float between = px(32), side = std::min(width - between - px(kProcessesWidth), px(400));
        if (ImGui::BeginChild("processes", { environment && beside ? width - side - between : 0, beside ? most : height }, ImGuiChildFlags_NavFlattened)) drawProcesses(context);
        ImGui::EndChild();
        if (!environment) return;
        if (beside) ImGui::SameLine(0, between);
        else gap();
        if (ImGui::BeginChild("environment", { 0, beside ? most : 0 }, ImGuiChildFlags_NavFlattened | (beside ? 0 : ImGuiChildFlags_AutoResizeY))) drawEnvironment(data ? data->settings : pcSettings(context.trace(), kNoIndex));
        ImGui::EndChild();
    }

    // The facts of the recording, in muted text, because they are only looked up when needed.
    static void drawFacts(const Trace& trace, const CpuUsage& usage)
    {
        std::vector<Fact> facts{ { "Duration", formatDuration(trace, trace.end - trace.start) },
            { "CPUs", std::to_string(trace.cpus), {}, "As Windows counts them (logical CPUs): a core that does two things at once counts as two." },
            { "CPU busy", formatPercent((double)(usage.capacity - usage.idle), (double)usage.capacity), {}, "Share of time not idle, across all CPUs." },
            { "CPU readings", formatCount(trace.samples.size()), {}, std::format("How many times the recording looked at what code a CPU was running (samples). In {} of them it also noted which functions had led there (the call stack).",
                formatPercent((double)usage.samplesWithStack, (double)trace.samples.size())) } };
        if (!trace.graphics.frames.empty()) facts.push_back({ "Frames", formatCount(trace.graphics.frames.size()), {}, "Of all the programs." });
        const SystemSummary system = summarizeSystem(trace);
        if (system.leastAvailable) facts.push_back({ "Least free memory", sizeText(*system.leastAvailable), {}, "The lowest while recording: free, or used only for copies of files that Windows can drop at once." });
        if (system.mostParked) facts.push_back({ "CPUs set aside", std::to_string(*system.mostParked), {}, "The most that Windows had set aside at once to save power (parked CPUs). They take a moment to get back to work." });
        const float inside = px(6), right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        for (size_t i = 0; i < facts.size(); ++i)
        {
            const Fact& fact = facts[i];
            if (i) ImGui::SameLine(0, px(24));
            if (i && ImGui::GetCursorPosX() + ImGui::CalcTextSize(fact.label.c_str()).x + inside + ImGui::CalcTextSize(fact.value.c_str()).x > right) ImGui::NewLine();
            ImGui::BeginGroup();
            if (!fact.help.empty()) hintUnderline(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), ImGui::CalcTextSize(fact.label.c_str()));
            mutedText(fact.label);
            ImGui::SameLine(0, inside);
            text(fact.value);
            ImGui::EndGroup();
            if (!fact.help.empty()) explained(fact.help);
        }
    }

    void drawProcesses(ViewContext& context)
    {
        const Trace& trace = context.trace();
        const auto& processes = context.usage().processes;
        heading("Processes");
        enum Column { Name, Pid, Cpu, Share, Samples, Threads, ColumnCount };
        if (!beginTable("table", ColumnCount, kProcessesWidth)) return;
        setupColumn("Process", 0);
        setupColumn("PID", 70, kNumeric);
        setupColumn("CPU", 110, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("CPU %", 140, kNumeric);
        setupColumn("CPU readings", 100, kNumeric);
        setupColumn("Threads", 60, kNumeric);
        tableHeaders({
            { Cpu, "How long it was running, added up over all the CPUs." },
            { Share, "Of the time that all the CPUs had to give." },
            { Samples, "How many times the recording looked at a CPU and found it running. The times of its functions come from them." },
            { Threads, "The ones that ran while recording." } });

        const auto& rows = order_.sort(processes.size(), context.document().id(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const ProcessUsage &x = processes[a], &y = processes[b];
            const Process &p = trace.processes[x.process], &q = trace.processes[y.process];
            switch (column)
            {
            case Name: return p.name <=> q.name;
            case Pid: return p.pid <=> q.pid;
            case Samples: return x.samples.size() <=> y.samples.size();
            case Threads: return x.threads.size() <=> y.threads.size();
            default: return x.running <=> y.running;
            }
        });

        ImGuiListClipper clipper;
        clipper.Begin((int)rows.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const ProcessUsage& usage = processes[rows[(size_t)i]];
                const Process& process = trace.processes[usage.process];
                const bool selected = context.selection().process == usage.process;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (selectableRow(usage.process, selected))
                    context.select([index = usage.process, selected](Selection& s) {
                        s.process = selected ? std::nullopt : std::optional(index);     // a second click clears it
                        s.thread.reset();
                    });
                cellText(processLabel(process));
                ImGui::TableNextColumn();
                cellNumber(std::to_string(process.pid));
                ImGui::TableNextColumn();
                cellNumber(formatMs(trace.ms(usage.running)));
                ImGui::TableNextColumn();
                double share = context.usage().capacity ? (double)usage.running / (double)context.usage().capacity : 0;
                cellBar(share, palette().heat, formatPercent(share, 1));
                ImGui::TableNextColumn();
                cellNumber(formatCount(usage.samples.size()));
                ImGui::TableNextColumn();
                cellNumber(std::to_string(usage.threads.size()));
            }
        endTable();
    }

    static void drawEnvironment(const std::vector<std::pair<std::string, std::string>>& settings)
    {
        heading("PC when recorded");
        if (!ImGui::BeginTable("facts", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY | ImGuiTableFlags_NoPadOuterX)) return;
        ImGui::TableSetupColumn("key", ImGuiTableColumnFlags_WidthStretch, 0.45f);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.55f);
        for (const auto& [key, value] : settings)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushTextWrapPos(0);
            mutedText(settingTitle(key));
            ImGui::PopTextWrapPos();
            ImGui::TableNextColumn();
            ImGui::PushTextWrapPos(0);
            text(value);
            ImGui::PopTextWrapPos();
        }
        ImGui::EndTable();
    }

    RowOrder order_;
    ProgramPicker picker_;
    Query<std::optional<Document::ProgramPick>, OverviewData> data_;
    std::optional<CauseGroup> lit_;         // the only cause whose slow frames are highlighted in the chart
};

const RegisterView registration{ { "overview", "Overview", DockArea::Main, 10 }, makeView<OverviewView> };
}
}
