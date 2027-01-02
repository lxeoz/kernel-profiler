#include "analysis/network_text.h"
#include "analysis/process_label.h"
#include "analysis/system_notes.h"
#include "gui/views/copy_button.h"
#include "gui/views/functions_scope.h"
#include "gui/views/network_chart.h"

#include <algorithm>
#include <format>

// The Network view: how much each program sent and received, and when.
namespace kprof::gui
{
namespace
{
class NetworkView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        const Trace& trace = context.trace();
        if (!trace.network.recorded)
        {
            const NotRecorded why = networkNotRecorded(trace);
            emptyState(why.title, why.detail);
            return;
        }
        const Selection& selection = context.selection();
        const NetworkKey key{ selection.range, selection.process, local_ };
        const NetworkData* data = data_.get(context.document(), key, UsesNames::No, [key](const AnalysisContext& c, std::stop_token stop) { return networkData(c.trace(), key, stop); });

        std::vector<Notice> notices;
        if (const std::string lost = lostTrafficText(trace); !lost.empty()) notices.push_back({ "Part of it is missing", lost });
        const NetworkKey& shown = data ? data->key : key;
        header_.draw(context, describeScope(trace, { .range = shown.range, .process = shown.process }), notices, data_.stale(), [&] {
            copy_.button(context);
            ImGui::SameLine(0, px(8));
            local_ = segmented("##scope", local_, { { "Network", "What went through the network, to the Internet or to other PCs at home." },
                { "Inside this PC", "What programs of this PC sent to each other. It does not take anything from the network." } }) == 1;
        });
        if (!data)
        {
            if (data_.error().empty()) emptyState("Calculating…", "Adding up what each program sent and received.");
            else emptyState("Calculation failed", data_.error());
        }
        else if (data->programs.empty()) emptyState("No traffic here", local_ ? "The programs of this PC did not send each other anything in this selection." : "No program sent or received anything in this selection.");
        else drawTraffic(context, *data);
    }

private:
    void drawTraffic(ViewContext& context, const NetworkData& data)
    {
        const ImVec2 room = ImGui::GetContentRegionAvail();
        const float paceLine = hasPace(data) ? ImGui::GetFrameHeightWithSpacing() : 0;
        if (!NetworkChart::hasTraffic(data))
        {
            drawNothing(context, data);
            drawPace(context, data);
            ImGui::Dummy({ 0, px(4) });
            drawPrograms(context, data);
            return;
        }
        const bool beside = room.y < px(380) && room.x > px(860);
        if (!beside)
        {
            // The space that a short table does not need goes to the chart.
            const float table = (float)(data.programs.size() + 2) * (ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().CellPadding.y);
            const float least = std::clamp(room.y * 0.45f, px(130), px(260));
            chart_.draw(context, data, std::clamp(room.y - table - paceLine, least, std::max(least, std::min(room.y * 0.6f, px(560)))));
            drawPace(context, data);
            ImGui::Dummy({ 0, px(4) });
            drawPrograms(context, data);
            return;
        }
        // In a low panel they go side by side, because one under the other would leave no space for either.
        const float gap = px(16), chart = std::round(room.x * 0.5f);
        if (ImGui::BeginChild("programs", { room.x - chart - gap, 0 }, ImGuiChildFlags_NavFlattened)) drawPrograms(context, data);
        ImGui::EndChild();
        ImGui::SameLine(0, gap);
        if (ImGui::BeginChild("over time", { 0, 0 }, ImGuiChildFlags_NavFlattened))
        {
            chart_.draw(context, data, std::max(ImGui::GetContentRegionAvail().y - paceLine, px(110)));
            drawPace(context, data);
        }
        ImGui::EndChild();
    }

    // For a selected program without traffic. Two empty charts would only push down the programs that had some.
    void drawNothing(ViewContext& context, const NetworkData& data)
    {
        const Trace& trace = context.trace();
        ImGui::AlignTextToFramePadding();
        // Includes the PID, because another program with the same name may be in the table.
        const Process* process = data.key.process ? &trace.processes[*data.key.process] : nullptr;
        text((process ? std::format("{} ({}): n", process->name, process->pid) : "N") + "othing received or sent in this selection");
        if (process)
        {
            ImGui::SameLine(0, px(16));
            if (link("Show all programs")) context.select([](Selection& s) { s.process.reset(); s.thread.reset(); });
            tooltip("Stop showing only this program, here and in the other views.");
        }
        chart_.draw(context, data, NetworkChart::emptyHeight());
    }

    static bool hasPace(const NetworkData& data) { return data.paced != kNoIndex && (data.pace.steady || data.key.process); }

    static std::string perSecond(double packets) { return packets < 0.1 ? "under 0.1" : std::format("{:.1f}", packets); }

    static void drawPace(ViewContext& context, const NetworkData& data)
    {
        if (!hasPace(data)) return;
        const Trace& trace = context.trace();
        const std::string line = trace.processes[data.paced].name + ": " + paceText(trace, data.pace);
        constexpr const char* kShow = "Show the longest";
        const bool pauses = !data.pace.gaps.empty();
        const float button = pauses ? ImGui::CalcTextSize(kShow).x + 2 * ImGui::GetStyle().FramePadding.x + px(12) : 0;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float width = std::min(ImGui::CalcTextSize(line.c_str()).x + 1, ImGui::GetContentRegionAvail().x - button);
        clippedText(ImGui::GetWindowDrawList(), { at.x, at.y + ImGui::GetStyle().FramePadding.y }, width, pauses ? palette().text : palette().muted, line);
        ImGui::Dummy({ std::max(width, 1.0f), ImGui::GetFrameHeight() });
        tooltip(line + "\n\n" + std::string(gapMeaning()));
        if (!pauses) return;
        ImGui::SameLine(0, px(16));
        ImGui::AlignTextToFramePadding();
        if (link(kShow))
        {
            const NetworkGap& gap = *std::ranges::max_element(data.pace.gaps, {}, [](const NetworkGap& g) { return g.t1 - g.t0; });
            const TimeRange around{ std::max(trace.start, gap.t0 - trace.frequency), std::min(trace.end, gap.t1 + trace.frequency) };
            context.select([around, process = data.paced](Selection& s) {
                s.range = around;
                s.frame.reset();
                if (s.process != process) s.thread.reset();
                s.process = process;
            });
        }
    }

    enum Column { Name, Received, Sent, FastestIn, FastestOut, TcpIn, TcpOut, UdpIn, UdpOut, PacketsIn, PacketsOut, Resent, ColumnCount };

    void drawPrograms(ViewContext& context, const NetworkData& data)
    {
        const Trace& trace = context.trace();
        const std::vector<ProgramTraffic>& programs = data.programs;
        if (!beginTable("table", ColumnCount, 1440)) return;
        setupColumn("Program", 0);
        setupColumn("Received", 140, ImGuiTableColumnFlags_DefaultSort | kNumeric);
        setupColumn("Sent", 140, kNumeric);
        setupColumn("Fastest in", 85, kNumeric);
        setupColumn("Fastest out", 90, kNumeric);
        setupColumn("TCP in", 78, kNumeric);
        setupColumn("TCP out", 78, kNumeric);
        setupColumn("UDP in", 78, kNumeric);
        setupColumn("UDP out", 78, kNumeric);
        setupColumn("UDP packets/s in", 128, kNumeric);
        setupColumn("UDP packets/s out", 135, kNumeric);
        setupColumn("Sent again", 85, kNumeric);
        tableHeaders({
            { FastestIn, "What it received per second, in its busiest second." },
            { FastestOut, "What it sent per second, in its busiest second." },
            { TcpIn, "TCP makes sure that everything arrives, as web pages and downloads need." },
            { TcpOut, "TCP makes sure that everything arrives, as web pages and downloads need." },
            { UdpIn, "UDP sends without checking that it arrives, as most online games do." },
            { UdpOut, "UDP sends without checking that it arrives, as most online games do." },
            { PacketsIn, "On average. Only UDP has packets that can be counted: TCP hands its data over in pieces of any size." },
            { PacketsOut, "On average. Only UDP has packets that can be counted: TCP hands its data over in pieces of any size." },
            { Resent, "TCP data that had to be sent once more because it was not known to have arrived." } });

        const auto& sorted = order_.sort(programs.size(), data_.generation(), [&](int column, uint32_t a, uint32_t b) -> std::partial_ordering {
            const ProgramTraffic &x = programs[a], &y = programs[b];
            switch (column)
            {
            case Name: return trace.processes[x.process].name <=> trace.processes[y.process].name;
            case Sent: return x.sent().bytes <=> y.sent().bytes;
            case FastestIn: return x.fastestReceived <=> y.fastestReceived;
            case FastestOut: return x.fastestSent <=> y.fastestSent;
            case TcpIn: return x.tcpReceived.bytes <=> y.tcpReceived.bytes;
            case TcpOut: return x.tcpSent.bytes <=> y.tcpSent.bytes;
            case UdpIn: return x.udpReceived.bytes <=> y.udpReceived.bytes;
            case UdpOut: return x.udpSent.bytes <=> y.udpSent.bytes;
            case PacketsIn: return x.udpReceived.packets <=> y.udpReceived.packets;
            case PacketsOut: return x.udpSent.packets <=> y.udpSent.packets;
            case Resent: return x.resent.bytes <=> y.resent.bytes;
            default: return x.received().bytes <=> y.received().bytes;
            }
        });
        copy_.table(context, sorted, [&](uint32_t row) { return cellsOf(trace, data, programs[row]); });
        uint64_t most = 0;                      // the largest value, for the length of the bars
        for (const ProgramTraffic& program : programs) most = std::max({ most, program.received().bytes, program.sent().bytes });
        ImGuiListClipper clipper;
        clipper.Begin((int)sorted.size());
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) drawRow(context, data, programs[sorted[(size_t)i]], most);
        endTable();
    }

    // The texts of a row, by Column.
    static std::vector<std::string> cellsOf(const Trace& trace, const NetworkData& data, const ProgramTraffic& program)
    {
        const Process& process = trace.processes[program.process];
        auto size = [](const NetworkAmount& amount) { return amount.bytes ? sizeText(amount.bytes) : std::string(); };
        auto rate = [](double value) { return value > 0 ? rateText(value) : std::string(); };
        auto packets = [&](const NetworkAmount& amount) { return amount.packets && data.seconds > 0 ? perSecond((double)amount.packets / data.seconds) : std::string(); };
        return { processLabelWithPid(process), size(program.received()), size(program.sent()), rate(program.fastestReceived), rate(program.fastestSent),
            size(program.tcpReceived), size(program.tcpSent), size(program.udpReceived), size(program.udpSent), packets(program.udpReceived), packets(program.udpSent), size(program.resent) };
    }

    static void drawRow(ViewContext& context, const NetworkData& data, const ProgramTraffic& program, uint64_t most)
    {
        const bool selected = context.selection().process == program.process;
        const std::vector<std::string> cells = cellsOf(context.trace(), data, program);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (selectableRow(program.process, selected))
            context.select([process = program.process, selected](Selection& s) {
                s.thread.reset();
                s.process = selected ? std::nullopt : std::optional(process);
            });
        tooltip(selected ? "Click to see all the programs in the chart again." : "Click to see only this program in the chart.");
        cellText(cells[Name]);
        for (bool sent : { false, true })
        {
            const uint64_t bytes = (sent ? program.sent() : program.received()).bytes;
            ImGui::TableNextColumn();
            if (bytes) cellBar((double)bytes / (double)most, trafficColor(sent), cells[sent ? Sent : Received], "999 bytes");
        }
        for (int column = FastestIn; column < ColumnCount; ++column)
        {
            ImGui::TableNextColumn();
            cellNumber(cells[(size_t)column]);
            switch (column)
            {
            case FastestIn:
            case FastestOut: tooltip("In its busiest second."); break;
            case PacketsIn:  tooltip("On average. Only UDP has packets that can be counted: TCP hands its data over in pieces of any size."); break;
            case PacketsOut: tooltip("On average."); break;
            case Resent:     tooltip("TCP data that had to be sent once more because it was not known to have arrived."); break;
            default:         break;
            }
        }
    }

    ScopeHeader header_;
    Query<NetworkKey, NetworkData> data_;
    NetworkChart chart_;
    RowOrder order_;
    TableCopy copy_;
    bool local_ = false;
};

const RegisterView registration{ { "network", "Network", DockArea::Bottom, 46, "How much each program sends and receives" }, makeView<NetworkView> };
}
}
