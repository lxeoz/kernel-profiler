#include "gui/views/copy_button.h"
#include "gui/views/program_picker.h"
#include "gui/views/stutters_details.h"
#include "gui/views/view_parts.h"
#include "gui/widgets.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <tuple>

// The Stutters view: why each slow frame was late. First the verdict on the whole capture, then what cost time, as in
// Overview, then the slow frames, and for the selected one the explanation with its evidence.
namespace kprof::gui
{
namespace
{
constexpr size_t kTopCauses = 5;
constexpr float kWide = 860;                // px at 96 DPI; from this width on, the explanation goes beside the list
constexpr float kReadable = 820;             // px at 96 DPI; longer lines are hard to follow

// Whether the previous row is completely visible, and not partly under the fixed header.
bool fullyVisible()
{
    const ImRect& view = ImGui::GetCurrentWindow()->InnerClipRect;
    const float top = ImGui::GetItemRectMin().y, bottom = ImGui::GetItemRectMax().y;
    return top >= view.Min.y + (bottom - top) && bottom <= view.Max.y;
}

class StuttersView final : public View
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
        scrollToFrame_ |= picker_.follow(context);
        if (picker_.drawNoGame(context)) return;

        const PickedProgram chain = picker_.chosen();
        const SharedReport* shared = report_.get(context.document(), chain.process, UsesNames::Yes,
            [process = chain.process](const AnalysisContext& c, std::stop_token stop) { return stutterReport(c, process, stop); });
        if (!shared || report_.stale())
        {
            drawChooser(context);
            if (!report_.error().empty() && !report_.running()) emptyState("The diagnosis failed", report_.error());
            else emptyState("Looking for slow frames…", "Following what every slow frame was waiting for.");
            return;
        }
        const SharedReport report = *shared;    // a copy, because the pointer is only valid until the next get
        for (uint32_t process : report->culprits) context.document().requestSymbols(process);

        const auto& sequences = report->blame.sequences;
        const size_t sequence = (size_t)(std::ranges::find(sequences, chain.swapChain, [](const SequenceBlame& s) { return s.sequence.swapChain; }) - sequences.begin());
        if (sequence == sequences.size()) return;
        filter_ = filterOf(context, report->sequences[sequence], chain.process);
        sortFrames(sequences[sequence], report->sequences[sequence]);

        std::optional<uint32_t> frame = shownFrame(context, sequences[sequence]);
        moveWithKeyboard(context, sequences[sequence]);
        const float width = ImGui::GetContentRegionAvail().x;
        // Without slow frames there is nothing to choose, so nothing goes beside it.
        const bool wide = width >= px(kWide) && (frame || !order_.rows.empty());
        if (wide)
        {
            const float gap = px(24), most = px(kReadable) + ImGui::GetStyle().WindowPadding.x * 2;     // maximum width of the explanation; the rest goes to the list
            const float list = std::clamp(std::max(width * 0.4f, width - gap - most), px(400), px(900));
            if (beginPage("summary", list)) drawSummary(context, *report, sequence, true, true);
            ImGui::EndChild();
            ImGui::SameLine(0, gap - rowReach());
            beginPanel("frame", { std::min(ImGui::GetContentRegionAvail().x, most), ImGui::GetContentRegionAvail().y });
            // When there is space for it and no frame is selected, the first of the list is explained as an example.
            if (!frame) frame = sequences[sequence].slow[order_.rows[0]].window.frame;
            drawFrame(context, report, sequence, *frame);
            endPanel();
        }
        else if (!frame) drawSummary(context, *report, sequence, true, width >= px(kWide));
        else
        {
            // In a narrow view the explanation takes the place of the causes, and the list stays below.
            const float height = ImGui::GetContentRegionAvail().y;
            if (ImGui::BeginChild("summary", { 0, std::max(px(170), height * 0.3f) }, ImGuiChildFlags_NavFlattened)) drawSummary(context, *report, sequence, false, false);
            ImGui::EndChild();
            ImGui::Dummy({ 0, 0 });
            hairline();
            if (beginPage("frame")) drawFrame(context, report, sequence, *frame);
            ImGui::EndChild();
        }
    }

private:
    void drawChooser(ViewContext& context)
    {
        picker_.draw(context);
    }

    // ---- Verdict and causes

    // complete: with the verdict and the causes. alone: it takes the whole width, and not a column of it.
    void drawSummary(ViewContext& context, const StutterReport& report, size_t index, bool complete, bool alone)
    {
        const SequenceBlame& blame = report.blame.sequences[index];
        const SequenceReport& sequence = report.sequences[index];
        const StutterVerdict& verdict = sequence.verdict;
        drawChooser(context);
        if (complete)
        {
            ImGui::Dummy({ 0, px(2) });
            if (!picker_.noGame().empty()) warningBanner("no game", picker_.noGame() + " What follows is about the one chosen above.", false);
            const float right = ImGui::GetCursorPosX() + std::min(ImGui::GetContentRegionAvail().x, px(kReadable));
            ImGui::PushTextWrapPos(right);
            ImGui::PushFont(fonts().strong, alone ? kTitleSize : kSubtitleSize);
            text(verdict.title);
            ImGui::PopFont();
            text(verdict.summary);
            if (!verdict.confidence.empty()) mutedText(verdict.confidence);
            ImGui::PopTextWrapPos();
            for (size_t i = 0; i < verdict.notes.size(); ++i)
            {
                ImGui::PushID((int)i);
                warningBanner("note", verdict.notes[i], false);
                ImGui::PopID();
            }
            drawNamesNote(context, sequence.names);
            if (blame.slow.empty()) return;
            ImGui::Dummy({ 0, px(10) });
            drawCauses(context, blame, sequence);
            ImGui::Dummy({ 0, px(10) });
        }
        if (blame.slow.empty()) return;
        drawFrames(context, blame, sequence, complete);
    }

    void drawCauses(ViewContext& context, const SequenceBlame& blame, const SequenceReport& sequence)
    {
        const Trace& trace = context.trace();
        const std::vector<Finding>& costs = sequence.costs;
        const auto partsOf = [&](size_t cost) {
            std::vector<uint32_t> parts;
            for (uint32_t i = 0; i < sequence.causes.size(); ++i) if (sequence.causes[i].cost == cost) parts.push_back(i);
            return parts;
        };
        const std::vector<uint32_t> small = partsOf(CauseRow::kTooSmall);
        if (costs.empty())
        {
            heading("Causes, by time lost");
            mutedText("None of them took enough time to stand out in Overview.");
            drawParts(context, blame, sequence, small, {});
            return;
        }
        heading("What cost the time");
        double most = 0;
        // In a narrow view the bars are left out, because the texts say the same.
        const float width = ImGui::GetContentRegionAvail().x;
        const bool bars = width >= px(320);
        float column = bars ? std::clamp(width * 0.2f, px(80), px(140)) : 0;
        for (const Finding& cost : costs) most = std::max(most, cost.lostMs), column = std::max(column, ImGui::CalcTextSize(timeOf(cost).c_str()).x);
        for (size_t i = 0; i < costs.size(); ++i)
        {
            const bool open = filter_ && filter_->finding == costs[i].key;
            drawCost(context, blame, costs[i], i, bars ? most : 0, column, open);
            if (!open) continue;
            if (const std::vector<uint32_t> parts = partsOf(i); !parts.empty())
            {
                ImGui::Indent(px(16));
                wrapped(palette().muted, "What it puts together, each with its part of the time lost: also what was too little to make a frame late, which does not count above.", kSmallSize);
                drawParts(context, blame, sequence, parts, costs[i].key);
                ImGui::Unindent(px(16));
                ImGui::Dummy({ 0, px(4) });
            }
        }
        if (small.empty()) return;
        // The unexplained part is always shown, however small it is.
        const bool unexplained = std::ranges::any_of(small, [&](uint32_t i) { return sequence.causes[i].id == CauseId{}; });
        const size_t count = small.size() - unexplained;
        std::string label = count ? std::format("{} smaller {}", formatCount(count), count == 1 ? "cause" : "causes") : "";
        if (unexplained) label += std::format("{}{} not explained", count ? ", and " : "", timeText(trace, blame.unexplained));
        if (!disclosure("small", label, palette().muted)) return;
        ImGui::Indent(px(16));
        wrapped(palette().muted, "Too little to be told alone, or only a part of frames that were late for something else.", kSmallSize);
        drawParts(context, blame, sequence, small, {});
        ImGui::Unindent(px(16));
    }

    // The list of causes as they were measured. finding: the group they belong to; empty if none.
    void drawParts(ViewContext& context, const SequenceBlame& blame, const SequenceReport& sequence, const std::vector<uint32_t>& parts, const std::string& finding)
    {
        if (parts.empty()) return;
        bool& all = finding.empty() ? allSmall_ : allParts_;
        const size_t shown = all ? parts.size() : std::min(kTopCauses, parts.size());
        for (size_t i = 0; i < parts.size(); ++i)
        {
            const CauseRow& cause = sequence.causes[parts[i]];
            if (i >= shown && cause.id != CauseId{}) continue;
            const bool selected = filter_ && filter_->cause == cause.id;
            if (!drawCause(context.trace(), cause, parts[i], sequence.causes[parts[0]].excess, selected)) continue;
            std::optional<SlowFilter> next = SlowFilter{ .process = blame.sequence.process, .finding = finding };
            if (!selected) next->cause = cause.id;
            else if (finding.empty()) next.reset();
            filterBy(context, std::move(next));
        }
        if (parts.size() <= kTopCauses) return;
        ImGui::PushID(finding.c_str());
        const std::string label = all ? "Show only the main ones" : std::format("Show all {}", parts.size());
        if (link(label.c_str())) all = !all;
        ImGui::PopID();
    }

    static std::string timeOf(const Finding& cost) { return cost.lost.empty() ? cost.everyFrame + " per frame" : cost.lost; }

    // The same row as in Overview. A click filters the list to its slow frames and opens the causes that it groups.
    // most: ms of the longest bar; 0 = without bars.
    void drawCost(ViewContext& context, const SequenceBlame& blame, const Finding& cost, size_t id, double most, float column, bool open)
    {
        const Palette& p = palette();
        const float line = ImGui::GetTextLineHeight(), pad = px(6), between = px(2), width = ImGui::GetContentRegionAvail().x, out = rowReach();
        const float wrap = std::max(width - column - px(16), px(80));
        ImGui::PushFont(fonts().strong, 0);
        const float title = ImGui::CalcTextSize(cost.title.data(), cost.title.data() + cost.title.size(), false, wrap).y;
        ImGui::PopFont();
        const float height = pad * 2 + title + between + line;
        const bool listed = !cost.slowFrames.empty();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushID((int)id);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0, 0 });
        if (actionArea("cost", { width, height }) && listed)
            filterBy(context, open ? std::nullopt : std::optional(SlowFilter{ .process = blame.sequence.process, .finding = cost.key }));
        ImGui::PopStyleVar();
        const bool over = ImGui::IsItemHovered();
        const std::string_view doubt = doubtLabel(cost);
        tooltip(cost.cost + (doubt.empty() ? "" : std::format("\n{}. {}", confidenceMeaning(cost.confidence), cost.doubt))
            + (!listed ? "\nNo slow frame is due to it." : open ? "\nClick to list all the slow frames again." : "\nClick to list only its slow frames, and to see what it puts together."));
        ImGui::PopID();

        ImDrawList* list = ImGui::GetWindowDrawList();
        if (open || over) list->AddRectFilled({ at.x - out, at.y }, { at.x + width + out, at.y + height }, open ? withAlpha(p.accent, over ? 0.32f : 0.24f) : withAlpha(p.field, 0.7f), px(kFieldRounding));
        const std::string value = timeOf(cost);
        const float right = at.x + width;
        list->AddText(fonts().strong, ImGui::GetFontSize(), { at.x, at.y + pad }, p.text, cost.title.data(), cost.title.data() + cost.title.size(), wrap);
        list->AddText({ right - ImGui::CalcTextSize(value.c_str()).x, at.y + pad }, p.text, value.c_str());

        const float y = at.y + pad + title + between, half = px(3), middle = std::round(y + line / 2);
        if (most > 0) list->AddRectFilled({ right - column, middle - half }, { right, middle + half }, withAlpha(p.field, open || over ? 1 : 0.7f), px(2));
        if (most > 0) list->AddRectFilled({ right - column, middle - half }, { right - column + std::max(px(2), (float)(cost.lostMs / most) * column), middle + half }, cost.cause ? causeColor(*cost.cause) : p.unexplained, px(2));
        std::string note;
        const auto add = [&](const std::string& more) { note += (note.empty() ? "" : " · ") + more; };
        if (!cost.lost.empty())
        {
            add(std::format("{} {}", formatCount(cost.frames), cost.frames == 1 ? "slow frame" : "slow frames"));
            add(shareText(cost.share, 1) + " of the time lost");
            if (!cost.everyFrame.empty()) add(cost.everyFrame + " of every frame");
            if (cost.leading && cost.leading < cost.frames) add(std::format("main cause of {}", formatCount(cost.leading)));
        }
        else add("a little of every frame");
        const float tag = doubt.empty() ? 0 : doubtTagWidth(doubt) + px(8);
        if (tag > 0) drawDoubtTag(list, { at.x, y }, doubt);
        clippedText(list, { at.x + tag, y }, std::max((most > 0 ? wrap : width) - tag, 1.0f), p.muted, note);
    }

    // Returns whether it was clicked.
    static bool drawCause(const Trace& trace, const CauseRow& cause, uint32_t id, int64_t largest, bool selected)
    {
        const Palette& p = palette();
        const float line = ImGui::GetTextLineHeight(), pad = px(5), bar = px(6), between = px(3), width = ImGui::GetContentRegionAvail().x, out = rowReach();
        const float height = pad * 2 + line * 2 + bar + between * 2;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushID((int)id);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0, 0 });
        const bool clicked = actionArea("cause", { width, height });
        ImGui::PopStyleVar();
        const bool over = ImGui::IsItemHovered();
        tooltip(cause.title + (cause.culprit.empty() ? "" : "\n" + cause.culprit) + "\n" + cause.meaning + (cause.evidence.empty() ? "" : "\n" + cause.evidence)
            + (cause.doubt.empty() ? "" : std::format("\n{}: {}", cause.doubt, cause.doubtHelp)) + (selected ? "\nClick to list all the slow frames again." : "\nClick to list only its slow frames."));
        ImGui::PopID();

        ImDrawList* list = ImGui::GetWindowDrawList();
        if (selected || over)
            list->AddRectFilled({ at.x - out, at.y }, { at.x + width + out, at.y + height }, selected ? withAlpha(p.accent, over ? 0.32f : 0.24f) : withAlpha(p.field, 0.7f), px(kFieldRounding));
        const std::string value = timeText(trace, cause.excess);
        const float left = at.x, right = at.x + width, valueWidth = ImGui::CalcTextSize(value.c_str()).x;
        float y = at.y + pad;
        list->AddText({ right - valueWidth, y }, p.text, value.c_str());
        clippedText(list, { left, y }, right - valueWidth - px(10) - left, p.text, cause.title);

        y = std::round(y + line + between);
        list->AddRectFilled({ left, y }, { right, y + bar }, withAlpha(p.field, selected || over ? 1 : 0.7f), px(2));
        if (largest > 0) list->AddRectFilled({ left, y }, { left + std::max(px(2), (float)((double)cause.excess / (double)largest) * width), y + bar }, causeColor(causeGroup(cause.id.category, cause.id.what)), px(2));

        // The program responsible, unless it is the presenting thread, followed by the number of frames, so the line is never empty.
        y += bar + between;
        std::string note = cause.id == CauseId{} ? std::format("in {} {}", formatCount(cause.frames), cause.frames == 1 ? "frame" : "frames") : cause.leading ? std::format("main cause of {}", formatCount(cause.leading)) : std::format("part of {}", formatCount(cause.frames));
        if (!cause.rhythm.empty()) note += ", " + cause.rhythm;
        if (!cause.who.empty()) note = " · " + note;
        const float tag = cause.doubt.empty() ? 0 : doubtTagWidth(cause.doubt) + px(8);
        if (tag > 0) drawDoubtTag(list, { left, y }, cause.doubt);
        const float who = cause.who.empty() ? 0 : std::max(std::min(ImGui::CalcTextSize(cause.who.c_str()).x + 1, width - tag - ImGui::CalcTextSize(note.c_str()).x), 0.0f);
        clippedText(list, { left + tag, y }, who, p.muted, cause.who);
        list->AddText({ left + tag + who, y }, p.muted, note.c_str());
        return clicked;
    }

    // ---- List of frames

    // The filter is part of the selection, so that another view can ask for the slow frames of a cause.
    static void filterBy(ViewContext& context, std::optional<SlowFilter> filter)
    {
        context.select([filter = std::move(filter)](Selection& s) { s.slow = filter; });
    }

    // The filter of the selection, if it is about this program and its cause still exists. A cause can change when the
    // names of functions arrive.
    static std::optional<SlowFilter> filterOf(const ViewContext& context, const SequenceReport& sequence, uint32_t process)
    {
        std::optional<SlowFilter> filter = context.selection().slow;
        if (!filter || filter->process != process) return {};
        if (!std::ranges::contains(sequence.costs, filter->finding, &Finding::key)) filter->finding.clear();
        if (filter->cause && !std::ranges::contains(sequence.causes, *filter->cause, &CauseRow::id)) filter->cause.reset();
        return filter->finding.empty() && !filter->cause ? std::nullopt : filter;
    }

    static bool matches(const CauseId& wanted, const SlowFrame& slow, const FrameRow& row, bool leads)
    {
        // A frame with several causes has no main one either, but most of it is explained.
        if (wanted == CauseId{}) return leads ? slow.category == CauseCategory::Unknown && isMostlyUnexplained(slow) : slow.unexplained.excess > 0;
        if (leads) return row.cause == wanted;
        return std::ranges::any_of(slow.causes, [&](const FrameCause& c) { return !c.induced && idOf(c) == wanted; });
    }

    // Sorted before drawing the table, because the keyboard moves through the rows.
    void sortFrames(const SequenceBlame& blame, const SequenceReport& sequence)
    {
        const std::tuple version(report_.generation(), picker_.index(), filter_, column_, descending_);
        if (order_.version == version) return;
        scrollToFrame_ |= std::get<2>(order_.version) != filter_;
        order_.version = version;
        order_.rows.clear();
        const CauseRow* cause = filter_ && filter_->cause ? &*std::ranges::find(sequence.causes, *filter_->cause, &CauseRow::id) : nullptr;
        const Finding* cost = filter_ && !cause ? &*std::ranges::find(sequence.costs, filter_->finding, &Finding::key) : nullptr;
        order_.leads = !cause || cause->leading;
        order_.title = cause ? cause->title : cost ? cost->title : "";
        order_.detail = cost && cost->leading && cost->leading < cost->frames
            ? std::format("\nIt is the main cause of {} of them. In the rest it took an important part of the delay, and the main cause is another.", formatCount(cost->leading)) : "";
        for (uint32_t i = 0; i < blame.slow.size(); ++i)
            if (cause ? matches(cause->id, blame.slow[i], sequence.frames[i], order_.leads) : !cost || std::ranges::contains(cost->slowFrames, blame.slow[i].window.frame)) order_.rows.push_back(i);

        std::ranges::stable_sort(order_.rows, [&](uint32_t a, uint32_t b) {
            const SlowFrame &x = blame.slow[a], &y = blame.slow[b];
            std::partial_ordering order = std::partial_ordering::equivalent;
            switch (column_)
            {
            case Took: order = x.window.t1 - x.window.t0 <=> y.window.t1 - y.window.t0; break;
            case Late: order = x.excess <=> y.excess; break;
            case Cause: order = std::tie(sequence.frames[a].title, sequence.frames[a].who) <=> std::tie(sequence.frames[b].title, sequence.frames[b].who); break;
            case Culprit: order = sequence.frames[a].who <=> sequence.frames[b].who; break;
            default: order = x.window.t0 <=> y.window.t0; break;
            }
            return descending_ ? order > 0 : order < 0;
        });
    }

    static void selectFrame(ViewContext& context, const SlowFrame& slow) { selectWholeFrame(context, slow.window); }

    void drawFrames(ViewContext& context, const SequenceBlame& blame, const SequenceReport& sequence, bool complete)
    {
        const Trace& trace = context.trace();
        const char* copy = "Copy table";
        const std::string showAll = std::format("Show all {}", formatCount(blame.slow.size()));
        const float all = filter_ ? ImGui::CalcTextSize(showAll.c_str()).x + px(16) : 0, links = all + ImGui::CalcTextSize(copy).x, right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        if (!filter_) heading("Slow frames");
        else
        {
            const size_t count = order_.rows.size();
            heading(!filter_->cause ? std::format("{} of {} slow frames", formatCount(count), formatCount(blame.slow.size()))
                : std::format("{} {} {}", formatCount(count), count == 1 ? "frame" : "frames", order_.leads ? "mainly due to:" : "partly due to:"));
            ImGui::SameLine();
            const float space = std::max(right - links - px(16) - ImGui::GetCursorPosX(), 1.0f);
            clippedText(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), space, palette().text, order_.title);
            ImGui::Dummy({ space, ImGui::GetTextLineHeight() });
            tooltip(order_.title + order_.detail);
        }
        ImGui::SameLine(right - links);
        if (filter_)
        {
            if (link(showAll.c_str())) filterBy(context, std::nullopt);
            tooltip("All the slow frames again, whatever their cause.");
            ImGui::SameLine(0, px(16));
        }
        if (copyLink(context, copy, "These slow frames in this order, to paste in a spreadsheet")) copyText(context, framesTable(trace, blame, sequence, order_.rows));

        const float width = ImGui::GetContentRegionAvail().x;
        // The cause is the most important column, so in a narrow view the duration of the frame goes to the tooltip.
        const bool roomy = width >= px(600), tight = width < px(480);
        // Space for a few rows at least; with less, the whole panel scrolls. Above an explanation it takes what there is.
        const ImVec2 size{ 0, std::max(px(complete ? 210.0f : 80.0f), ImGui::GetContentRegionAvail().y) };
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_SizingFixedFit;
        if (!ImGui::BeginTable(roomy ? "wide" : "narrow", roomy ? 5 : 4, kFlags, size)) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        setupColumn("At", 60, kNumeric);
        setupColumn("Took", 62, kNumeric | (tight ? ImGuiTableColumnFlags_Disabled : 0));
        setupColumn("Late by", 68, kNumeric | ImGuiTableColumnFlags_DefaultSort);
        setupColumn("Main cause", roomy ? 190.0f : 0);
        if (roomy) setupColumn("Who or what", 0);
        tableHeaders({
            { At, "When the frame began, from the start of the capture." },
            { Took, "From the end of the frame before to the end of this one." },
            { Late, "How much longer it took than the normal frames around it." },
            { Cause, "What took the largest part of the extra time." },
            { Culprit, "The program, thread or driver of the main cause. Empty if there is none, or if it is not known." } });
        if (const ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsCount)
        {
            column_ = specs->Specs[0].ColumnIndex;
            descending_ = specs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
            sortFrames(blame, sequence);
        }

        const auto selected = std::ranges::find_if(order_.rows, [&](uint32_t i) { return blame.slow[i].window.frame == context.selection().frame; });
        ImGuiListClipper clipper;
        clipper.Begin((int)order_.rows.size());
        if (selected != order_.rows.end() && scrollToFrame_) clipper.IncludeItemByIndex((int)(selected - order_.rows.begin()));
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const uint32_t row = order_.rows[(size_t)i];
                const SlowFrame& slow = blame.slow[row];
                const FrameRow& text = sequence.frames[row];
                const bool current = context.selection().frame == slow.window.frame;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (selectableRow(row, current)) selectFrame(context, slow);
                if (current && std::exchange(scrollToFrame_, false) && !fullyVisible()) ImGui::SetScrollHereY(0.5f);
                cellNumber(std::format("{:.3f} s", trace.ms(slow.window.t0 - trace.start) / 1000));
                ImGui::TableNextColumn();
                const std::string took = timeText(trace, slow.window.t1 - slow.window.t0);
                cellNumber(took);
                ImGui::TableNextColumn();
                cellNumber("+" + timeText(trace, slow.excess));
                ImGui::TableNextColumn();
                const std::string cause = mainCauseLabel(slow, text, !roomy);
                colorSwatch(causeColor(causeGroup(text.cause.category, text.cause.what)));
                const float space = ImGui::GetContentRegionAvail().x;
                clippedText(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), space, palette().text, cause);
                ImGui::Dummy({ space, ImGui::GetTextLineHeight() });
                tooltip(text.help + (tight ? "\nThe frame took " + took + "." : ""));
                if (roomy)
                {
                    ImGui::TableNextColumn();
                    cellText(text.who);
                }
            }
        ImGui::EndTable();
    }

    // ---- Selected frame

    std::optional<uint32_t> shownFrame(const ViewContext& context, const SequenceBlame& blame) const
    {
        const auto& frame = context.selection().frame;
        return frame && std::ranges::binary_search(blame.sequence.frames, *frame, {}, &FrameWindow::frame) ? frame : std::nullopt;
    }

    void moveWithKeyboard(ViewContext& context, const SequenceBlame& blame)
    {
        // In the order of the list. F8 goes by time and belongs to the window, so that it also works from the other views.
        const bool next = ImGui::Shortcut(ImGuiKey_DownArrow, ImGuiInputFlags_Repeat), previous = ImGui::Shortcut(ImGuiKey_UpArrow, ImGuiInputFlags_Repeat);
        if (next != previous) move(context, blame, context.selection().frame, next ? 1 : -1);
    }

    void move(ViewContext& context, const SequenceBlame& blame, std::optional<uint32_t> from, int step)
    {
        const auto& rows = order_.rows;
        if (rows.empty()) return;
        auto at = std::ranges::find_if(rows, [&](uint32_t i) { return blame.slow[i].window.frame == from; });
        ptrdiff_t target = at == rows.end() ? (step > 0 ? 0 : (ptrdiff_t)rows.size() - 1) : at - rows.begin() + step;
        if (target < 0 || target >= (ptrdiff_t)rows.size()) return;
        selectFrame(context, blame.slow[rows[(size_t)target]]);
    }

    // An arrow and, if there is space, its name.
    static bool stepButton(const char* label, Icon icon, bool enabled, bool named, const char* help)
    {
        if (!named) return iconButton(icon == Icon::Previous ? "##previous" : "##next", icon, help, enabled);
        const float pad = ImGui::GetStyle().FramePadding.x, arrow = px(18), text = ImGui::CalcTextSize(label).x;
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, { icon == Icon::Previous ? 1.0f : 0.0f, 0.5f });
        const bool pressed = flatButton(label, enabled, { pad * 2 + arrow + text, 0 });
        ImGui::PopStyleVar();
        const ImVec2 from = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
        tooltip(help);
        drawIcon(ImGui::GetWindowDrawList(), { icon == Icon::Previous ? from.x + pad + px(4) : to.x - pad - px(4), (from.y + to.y) / 2 }, icon, withAlpha(palette().text, enabled ? 1 : 0.45f));
        return pressed;
    }

    void drawFrame(ViewContext& context, const SharedReport& report, size_t index, uint32_t frame)
    {
        const Trace& trace = context.trace();
        const SequenceBlame& blame = report->blame.sequences[index];
        const auto slow = std::ranges::lower_bound(blame.slow, frame, {}, [](const SlowFrame& s) { return s.window.frame; });
        const bool isSlow = slow != blame.slow.end() && slow->window.frame == frame;
        const auto position = std::ranges::find(order_.rows, (uint32_t)(slow - blame.slow.begin()));
        const bool listed = isSlow && position != order_.rows.end();

        if (!order_.rows.empty())
        {
            const bool named = ImGui::GetContentRegionAvail().x >= px(520);
            beginFlatButtons();
            if (stepButton("Previous", Icon::Previous, !listed || position != order_.rows.begin(), named, "Previous in the list (Up arrow)\nShift+F8 goes to the previous one by time, from any view.")) move(context, blame, frame, -1);
            ImGui::SameLine(0, px(2));
            if (stepButton("Next", Icon::Next, !listed || position + 1 != order_.rows.end(), named, "Next in the list (Down arrow)\nF8 goes to the next one by time, from any view.")) move(context, blame, frame, 1);
            ImGui::SameLine();
        }
        ImGui::AlignTextToFramePadding();
        const bool chosen = context.selection().frame == frame;
        if (!chosen) mutedText("First of the list, as an example");
        else if (listed) mutedText(std::format("{} of {} · frame {}", formatCount((uint64_t)(position - order_.rows.begin()) + 1), formatCount(order_.rows.size()), formatCount(frame)));
        else mutedText("Frame " + formatCount(frame));
        if (chosen)
        {
            const float close = ImGui::GetFrameHeight();
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - close));
            if (iconButton("##close", Icon::Close, "Back to the whole capture"))
                context.select([all = TimeRange{ trace.start, trace.end }](Selection& s) { s.frame.reset(); s.range = all; s.thread.reset(); s.cpu.reset(); s.function.reset(); });
        }

        if (isSlow)
        {
            if (!trace.piece && link("Send it to the developer…")) context.services().sendToDeveloper(frame);
            details_.draw(context, report, index, (size_t)(slow - blame.slow.begin()));
            return;
        }
        const FrameWindow& window = *std::ranges::lower_bound(blame.sequence.frames, frame, {}, &FrameWindow::frame);
        ImGui::PushFont(fonts().strong, kSubtitleSize);
        paragraph(window.verdict == FrameVerdict::Normal ? "This frame was not slow" : window.verdict == FrameVerdict::Pause ? "This is a pause, not a stutter"
            : window.verdict == FrameVerdict::Idle ? "There was nothing to draw" : window.verdict == FrameVerdict::Away ? "Another program was in front of the game" : "This frame could not be judged",
            palette().text);
        ImGui::PopFont();
        const std::string took = timeText(trace, window.t1 - window.t0);
        if (window.verdict == FrameVerdict::Normal) paragraph(std::format("It took {}, and the frames around it {}.", took, timeText(trace, window.median)), palette().text);
        else if (window.verdict == FrameVerdict::Pause) paragraph(std::format("No new frame came for {}: loading, a menu or a hidden window.", took), palette().text);
        else if (window.verdict == FrameVerdict::Idle) paragraph(std::format("This program only draws when something changes, and nothing did for {}.", took), palette().text);
        else if (window.verdict == FrameVerdict::Away) paragraph(std::format("It took {}. Many games slow down on purpose while they are not in front, so it is not counted.", took), palette().text);
        else paragraph(window.t1 ? "There are too few frames around it to compare with." : "The capture does not contain it whole.", palette().text);
    }

    enum Column { At, Took, Late, Cause, Culprit };
    struct Order
    {
        std::tuple<uint64_t, size_t, std::optional<SlowFilter>, int, bool> version{ UINT64_MAX, 0, std::nullopt, 0, false };
        std::vector<uint32_t> rows;             // in SequenceBlame::slow
        bool leads = true;                      // when filtered by a cause: whether only the frames where it is the main one
        std::string title, detail;              // description of the filter
    };

    ProgramPicker picker_;
    Query<uint32_t, SharedReport> report_;
    std::optional<SlowFilter> filter_;          // the filter in use, already checked against the report
    int column_ = Late;                         // worst first
    bool descending_ = true;
    Order order_;
    bool allParts_ = false, allSmall_ = false, scrollToFrame_ = false;
    StutterDetails details_;
};

const RegisterView registration{ { "stutters", "Stutters", DockArea::Side, 10 }, makeView<StuttersView> };
}
}
