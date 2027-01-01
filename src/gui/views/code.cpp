#include "gui/file_dialog.h"
#include "gui/views/calltree_data.h"
#include "gui/views/code_data.h"
#include "gui/views/code_link.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <format>

// The Code view: which lines and instructions of the selected function take the time, with the source
// on the left and the instructions on the right.
namespace kprof::gui
{
namespace
{
constexpr float kCodeSize = 15;
constexpr float kOutside = 0.55f;           // opacity of the code around the function
constexpr float kLaneWidth = 6;             // px at 96 DPI, between two arrows
constexpr const char* kSkidHelp = "When a sample is taken, the processor notes which instruction comes next, so the time of a slow instruction shows up on the one after it. "
    "Look at the instruction above the hottest one, or at the jumps that lead to it.";

// A column of figures for each instruction and each line. To show another metric, add an entry here.
struct Figure
{
    const char* title;
    const char* help;
    uint32_t CodeCost::*value;
    bool bar;
};
constexpr Figure kFigures[] = {
    { "Self %", "Share of the function's time spent right here. The warmer the row, the larger.", &CodeCost::self, true },
    { "Total %", "Same, plus the time spent in what is called from here.", &CodeCost::total, false },
};

struct Pick
{
    uint32_t instruction = kNoIndex;        // position in the function
    uint32_t line = 0;                      // of the file on screen; 0 if it is not a line
    bool empty() const { return instruction == kNoIndex && !line; }
    bool operator==(const Pick&) const = default;
};

class CodeView final : public View
{
public:
    void draw(ViewContext& context) override
    {
        const Selection& selection = context.selection();
        if (copyOf_ != selection.function) { copyOf_ = selection.function; copy_.reset(); }
        const CodeKey key{ scopeOf(selection), selection.function.value_or(""), copy_, context.services().sourceFolders };
        const CodeData* data = code_.get(context.document(), key, UsesNames::Yes, [key](const AnalysisContext& c, std::stop_token stop) { return buildCode(c, key, stop); });
        if (data) update(*data);

        header_.draw(context, describe(context, data, key), notices(data), code_.stale(), [&] { drawControls(data); });
        if (!data)
        {
            if (code_.error().empty()) emptyState("Reading the code…", selection.function ? shortName(*selection.function) : "Looking for the function that takes the most.");
            else emptyState("Calculation failed", code_.error());
            return;
        }
        if (!data->function.empty()) drawTitle(context, *data);
        if (!data->code.code)
        {
            emptyState("No code to show", data->code.error);
            return;
        }
        drawPanels(context, *data);
    }

private:
    static std::string describe(ViewContext& context, const CodeData* data, const CodeKey& key)
    {
        std::string out = describeScope(context.trace(), data ? data->scope : key.scope);
        return data ? out + " · " + formatCount(data->code.samples) + (data->code.samples == 1 ? " sample" : " samples") : out;
    }

    static std::vector<Notice> notices(const CodeData* data)
    {
        std::vector<Notice> out;
        if (!data || !data->code.code) return out;
        const AnnotatedCode& code = data->code;
        if (data->chosenHere)
            out.push_back({ "The one that uses the CPU most", "No function was selected, so this is the most expensive one here with code to show. To see another, double-click it in Functions, or right-click it in the call tree, the "
                "flame graph or the timeline and choose \"Show code\". Ctrl+P finds any by name.", false });
        if (!code.cost.total)
            out.push_back({ "No samples of it here", "In the selected process, thread and time the function never showed up in a sample, so there are no figures next to its code.", false });
        else if (auto few = fewSamplesNotice(code.cost.total)) out.push_back(std::move(*few));
        if (code.misplaced)
            out.push_back({ "Part of the samples do not match", std::format("{} samples fell in the middle of an instruction. Something changes this code while it runs, as anti-cheats and overlays do, and what is shown is the code in the file.", formatCount(code.misplaced)) });
        if (code.code->truncated) out.push_back({ "The end is missing", "The function is so large that only its first megabyte is shown." });
        return out;
    }

    void update(const CodeData& data)
    {
        if (shownFor_ == code_.generation()) return;
        shownFor_ = code_.generation();
        // If it is still the same function only the figures changed, so the position is kept.
        const Frame start = data.code.code ? data.code.code->start : 0;
        if (start == start_ && start)
        {
            followFile(data);
            return;
        }
        start_ = start;
        showFile(data, 0);
        pinned_ = hovered_ = nextHovered_ = {};
        rank_ = 0;
        if (!data.hottest.empty()) pin(data, { data.hottest[0], 0 });
        else if (!data.files.empty()) revealLine_ = data.files[0].first;
    }

    void showFile(const CodeData& data, size_t position)
    {
        file_ = position;
        fileShown_ = position < data.files.size() ? data.files[position].index : kNoIndex;
    }

    // The list of files depends on the selection, because they are sorted by samples, so the current file has to be found again.
    void followFile(const CodeData& data)
    {
        const auto same = std::ranges::find(data.files, fileShown_, &CodeFile::index);
        if (same != data.files.end())
        {
            file_ = (size_t)(same - data.files.begin());
            // The text of the file has just been found, so go to the relevant line.
            if (withoutText_ && same->text && !pinned_.empty()) pin(data, pinned_);
            return;
        }
        // These lines belonged to the previous file.
        pinned_.line = hovered_.line = nextHovered_.line = 0;
        showFile(data, 0);
        if (!data.files.empty()) revealLine_ = data.files[0].first;
    }

    void pin(const CodeData& data, Pick pick)
    {
        pinned_ = pick;
        const FunctionCode& code = *data.code.code;
        if (pick.instruction != kNoIndex)
        {
            revealInstruction_ = pick.instruction;
            if (data.files.empty()) return;
            const uint32_t place = code.placeIn(pick.instruction, data.files[file_].index);
            if (place != kNoIndex) revealLine_ = code.places[place].line;
            return;
        }
        revealLine_ = pick.line;
        // The hottest instruction of the line, or its first one if none has samples.
        uint32_t best = kNoIndex;
        for (uint32_t i = 0; i < code.instructions.size(); ++i)
            if (comesFrom(code, i, data.files[file_].index, pick.line) && (best == kNoIndex || data.code.instructions[i].total > data.code.instructions[best].total)) best = i;
        if (best != kNoIndex) revealInstruction_ = best;
    }

    void drawControls(const CodeData* data)
    {
        if (!data || !data->code.code) return;
        const size_t count = data->hottest.size();
        ImGui::BeginDisabled(!count);
        auto go = [&](size_t to) { rank_ = to; pin(*data, { data->hottest[to], 0 }); };
        if (iconButton("##previous", Icon::Previous, "Back to the previous one in order of samples.") && count) go((rank_ + count - 1) % count);
        ImGui::SameLine(0, 0);
        if (flatButton("Hottest") && count) go(0);
        tooltip("Goes to the instruction where the most samples landed.");
        ImGui::SameLine(0, 0);
        if (iconButton("##next", Icon::Next, "Goes to the next instruction in order of samples.") && count) go((rank_ + 1) % count);
        ImGui::EndDisabled();
    }

    void drawFileChoice(const CodeData& data)
    {
        if (beginChoice("##file", data.files[file_].name))
        {
            for (size_t i = 0; i < data.files.size(); ++i)
            {
                ImGui::PushID((int)i);
                if (ImGui::Selectable("##file", i == file_, ImGuiSelectableFlags_AllowOverlap)) { showFile(data, i); revealLine_ = data.files[i].first; }
                ImGui::SameLine(0, 0);
                text(data.files[i].name);
                ImGui::SameLine(0, px(12));
                mutedText(formatPercent(data.files[i].cost.self, data.code.cost.total));
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        const CodeFile& file = data.files[file_];
        tooltip((file.text ? narrowPath(file.text->path) : data.code.code->files[file.index].path) + "\n\nSource files that this function's code comes from, with the share of its time: the compiler also pastes in functions from other files.");
    }

    // The function and its module and, below, its share of the time and a link to its callers.
    void drawTitle(ViewContext& context, const CodeData& data)
    {
        const AnnotatedCode& code = data.code;
        const FunctionName name = splitName(data.function);
        ImGui::Dummy({ 0, px(2) });
        ImGui::PushFont(fonts().strong, kSubtitleSize);
        kindSwatch(data.kind);
        const std::string label = shortName(data.function);
        const float limit = std::max(ImGui::GetContentRegionAvail().x * 0.6f, px(120)), width = std::min(ImGui::CalcTextSize(label.c_str()).x + 1, limit), line = ImGui::GetTextLineHeight();
        clippedText(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), width, palette().text, label);
        ImGui::Dummy({ width, line });
        ImGui::PopFont();
        tooltip(name.name);
        // Aligns the baselines: the space under the text grows with the size of the font.
        const float down = std::round((line - ImGui::GetTextLineHeight()) * 0.8f);
        ImGui::SameLine(0, px(10));
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + down);
        mutedText(name.module);
        if (code.code) tooltip(code.code->moduleDescription.empty() ? "The file says nothing about itself." : code.code->moduleDescription);
        if (code.copies.size() > 1 || (!code.copies.empty() && !code.copies[0].holder.empty())) drawCopies(data, down);

        if (code.code)
        {
            const Trace& trace = context.trace();
            ImGui::BeginGroup();
            auto figure = [&](const char* what, uint32_t samples) {
                mutedText(what);
                ImGui::SameLine(0, px(6));
                heading(formatWeight(trace, TreeTime::Cpu, samples));
                ImGui::SameLine(0, px(6));
                text(formatPercent(samples, (double)code.samples));
            };
            figure("Self", code.cost.self);
            ImGui::SameLine(0, px(20));
            figure("Total", code.cost.total);
            ImGui::EndGroup();
            tooltip("CPU time in this function, counting what the compiler pasted into it, and in total also in what it calls. The shares are of everything in the selection.");
            ImGui::SameLine(0, px(20));
        }
        if (link("Who calls it"))
        {
            context.select([function = data.function](Selection& s) { s.function = function; });
            context.reveal(kFunctionsView);
        }
        tooltip("Opens Functions, with who calls this one and what it calls.");
        if (code.code && !code.code->named)
        {
            ImGui::SameLine(0, px(20));
            const std::string& module = code.code->moduleDescription;
            ImGui::PushStyleColor(ImGuiCol_Text, palette().muted);
            cellText("No symbols, so it is named after its address" + (module.empty() ? "" : " · " + module));
            ImGui::PopStyleColor();
            tooltip("Whoever made this module does not publish the names of its functions. The code is still the real one, and what it calls in Windows does have a name.");
        }
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(6));
    }

    void drawCopies(const CodeData& data, float down)
    {
        const std::vector<CodeCopy>& copies = data.code.copies;
        auto labelOf = [&](const CodeCopy& copy) {
            return copy.holder.empty() ? std::format("at {:X}", frameRva(copy.start)) : "inside " + shortName(copy.holder);
        };
        ImGui::SameLine(0, px(16));
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + down);
        if (copies.size() == 1) mutedText(labelOf(copies[0]));
        else
        {
            if (beginChoice("##copy", labelOf(copies[data.code.copy]), 260))
            {
                for (size_t i = 0; i < copies.size(); ++i)
                {
                    ImGui::PushID((int)i);
                    if (ImGui::Selectable("##copy", i == data.code.copy, ImGuiSelectableFlags_AllowOverlap)) copy_ = copies[i].start;
                    ImGui::SameLine(0, 0);
                    text(labelOf(copies[i]));
                    ImGui::SameLine(0, px(12));
                    mutedText(formatCount(copies[i].cost.self) + " samples");
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        tooltip("Where the code of this function is. The compiler pastes short functions into those that call them (inlining), and two different functions can share a name.");
    }

    void drawPanels(ViewContext& context, const CodeData& data)
    {
        if (hovered_ != nextHovered_) context.animate();
        hovered_ = std::exchange(nextHovered_, {});
        const ImVec2 space = ImGui::GetContentRegionAvail();
        if (data.files.empty())
        {
            drawAssembly(context, data);
            return;
        }
        // One above the other if the view is narrow and tall. Side by side, the source gets less width if its text is missing.
        const bool below = space.x < px(900) && space.y > px(420);
        const float gap = px(24);
        const ImVec2 size = below ? ImVec2{ 0, space.y * 0.45f } : ImVec2{ std::floor(data.files[file_].text ? space.x * 0.5f : std::min(std::max(space.x * 0.3f, px(350)), space.x * 0.4f)), 0 };
        if (ImGui::BeginChild("source", size, ImGuiChildFlags_NavFlattened | (below ? ImGuiChildFlags_ResizeY : ImGuiChildFlags_ResizeX))) drawSource(context, data);
        ImGui::EndChild();
        // The line between the two parts is also what is dragged to resize them.
        const ImVec2 end = ImGui::GetItemRectMax(), from = ImGui::GetWindowPos();
        ImDrawList* list = ImGui::GetWindowDrawList();
        if (below)
        {
            list->AddRectFilled({ from.x, end.y + px(4) }, { from.x + ImGui::GetWindowWidth(), end.y + px(4) + 1 }, palette().grid);
            ImGui::Dummy({ 0, px(4) });
        }
        else
        {
            const float middle = std::floor(end.x + gap / 2);
            list->AddRectFilled({ middle, ImGui::GetItemRectMin().y }, { middle + 1, end.y }, palette().grid);
            ImGui::SameLine(0, gap);
        }
        if (ImGui::BeginChild("assembly", {}, ImGuiChildFlags_NavFlattened)) drawAssembly(context, data);
        ImGui::EndChild();
    }

    // ---- Source ----------------------------------------------------------------

    void drawSource(ViewContext& context, const CodeData& data)
    {
        ImGui::AlignTextToFramePadding();
        if (data.files.size() > 1) drawFileChoice(data);
        const CodeFile& file = data.files[file_];
        const std::string& original = data.code.code->files[file.index].path;
        if (data.files.size() == 1)
        {
            heading(file.name);
            tooltip(file.text ? narrowPath(file.text->path) : original);
        }
        if (file.text && file.text->match == SourceText::Match::Different)
        {
            ImGui::SameLine(0, px(12));
            warningText("Changed since it was compiled");
            tooltip("This file is not the one the program was built from: the figures may be next to the wrong lines.");
        }
        if (file.text && file.text->match == SourceText::Match::Unknown)
        {
            ImGui::SameLine(0, px(12));
            mutedText("May not be the same version");
            tooltip("The symbols do not say what the file was like when the program was built, so it cannot be checked.");
        }
        if (!file.text)
        {
            ImGui::SameLine(0, px(12));
            mutedText(context.services().sourceFolders.empty() ? "Not on this PC" : "Not in your folders");
            tooltip("The compiler read it from:\n" + original);
            ImGui::SameLine(0, px(12));
            if (ImGui::Button("Choose folder…")) askForSources(context);
            tooltip("Where you keep the source of this program. It is found by the end of its path, and remembered for the next time.");
        }
        withoutText_ = !file.text;
        if (file.text) drawLines(context, data, file, *file.text);
        else drawLineSummary(context, data, file);
    }

    static std::string narrowPath(const std::wstring& path)
    {
        const std::u8string text = std::filesystem::path(path).u8string();
        return { text.begin(), text.end() };
    }

    static void askForSources(ViewContext& context)
    {
        context.afterFrame([add = context.services().addSourceFolder](HWND owner) {
            if (auto folder = askForFolder(owner, L"Folder with the source files")) add(*folder);
        });
    }

    bool beginCodeTable(const char* id, int extraColumns, float roomForAll)
    {
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_NoPadOuterX | ImGuiTableFlags_SizingFixedFit
            | ImGuiTableFlags_NoSavedSettings;
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, { ImGui::GetStyle().CellPadding.x, px(2) });
        if (!ImGui::BeginTable(id, (int)std::size(kFigures) + extraColumns, kFlags)) { ImGui::PopStyleVar(); return false; }
        ImGui::TableSetupScrollFreeze(0, 1);
        // In a narrow panel only the first figure is shown, to leave space for the code.
        const bool narrow = ImGui::GetContentRegionAvail().x < px(roomForAll);
        for (const Figure& figure : kFigures) setupColumn(figure.title, figure.bar ? (narrow ? 92.0f : 104.0f) : 64.0f, kNumeric | ImGuiTableColumnFlags_NoResize | (narrow && !figure.bar ? ImGuiTableColumnFlags_Disabled : 0));
        return true;
    }

    static void endCodeTable()
    {
        endTable();
        ImGui::PopStyleVar();
    }

    // The headers, with tooltips that explain each figure.
    static void drawHeaders(bool instructions)
    {
        tableHeaders();
        for (size_t i = 0; i < std::size(kFigures); ++i)
            if (ImGui::TableGetHoveredColumn() == (int)i && ImGui::GetMousePos().y < ImGui::GetCursorScreenPos().y && ImGui::IsWindowHovered() && ImGui::BeginTooltip())
            {
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34);
                text(kFigures[i].help);
                if (instructions) mutedText(kSkidHelp);
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
    }

    static void drawFigures(const CodeData& data, const CodeCost* cost)
    {
        heatRow(cost && data.code.cost.total ? (double)cost->self / data.code.cost.total : 0);
        for (const Figure& figure : kFigures)
        {
            ImGui::TableNextColumn();
            const uint32_t value = cost ? cost->*figure.value : 0;
            if (!value) continue;
            const double part = (double)value / data.code.cost.total;
            const std::string share = formatPercent(value, data.code.cost.total);
            if (figure.bar) { cellBar(part, palette().heat, share); continue; }
            ImGui::PushStyleColor(ImGuiCol_Text, palette().muted);
            cellNumber(share);
            ImGui::PopStyleColor();
        }
    }

    // A line of code in its colors. If it does not fit it is cut, and the tooltip has all of it.
    static void codeText(std::string_view line, std::span<const CodePiece> colors, float alpha = 1)
    {
        const char* begin = line.data();
        const ImVec2 at = ImGui::GetCursorScreenPos(), size = ImGui::CalcTextSize(begin, begin + line.size());
        const float width = std::max(ImGui::GetContentRegionAvail().x, 0.0f);
        const bool cut = size.x > width;
        constexpr std::string_view kMore = "…";
        const float end = at.x + (cut ? std::max(width - ImGui::CalcTextSize(kMore.data(), kMore.data() + kMore.size()).x, 0.0f) : width);
        const ImVec4 visible{ at.x, at.y, end, at.y + size.y };
        ImDrawList* list = ImGui::GetWindowDrawList();
        float x = at.x;
        auto paint = [&](size_t from, size_t to, CodeColor color)
        {
            if (to <= from || x >= end) return;
            list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), { x, at.y }, withAlpha(codeColor(color), alpha), begin + from, begin + to, 0, cut ? &visible : nullptr);
            x += ImGui::CalcTextSize(begin + from, begin + to).x;
        };
        size_t done = 0;
        for (const CodePiece& piece : colors)
        {
            paint(done, piece.begin, CodeColor::Plain);
            paint(piece.begin, piece.end, piece.color);
            done = piece.end;
        }
        paint(done, line.size(), CodeColor::Plain);
        if (cut) list->AddText({ end, at.y }, withAlpha(palette().muted, alpha), kMore.data(), kMore.data() + kMore.size());
        ImGui::Dummy({ std::min(size.x, width), ImGui::GetTextLineHeight() });
        if (cut) tooltip(line);
    }

    // What is under the mouse, or else the last thing clicked.
    Pick active() const { return hovered_.empty() ? pinned_ : hovered_; }

    bool lineLinked(const CodeData& data, const CodeFile& file, uint32_t line) const
    {
        const Pick pick = active();
        return pick.line ? pick.line == line : pick.instruction != kNoIndex && comesFrom(*data.code.code, pick.instruction, file.index, line);
    }

    bool instructionLinked(const CodeData& data, uint32_t instruction) const
    {
        const Pick pick = active();
        return pick.instruction == instruction || (pick.line && comesFrom(*data.code.code, instruction, data.files[file_].index, pick.line));
    }

    void drawLines(ViewContext& context, const CodeData& data, const CodeFile& file, const SourceText& source)
    {
        if (!beginCodeTable("lines", 2, 680)) return;
        setupColumn("Line", 44, kNumeric | ImGuiTableColumnFlags_NoResize);
        setupColumn("Source", 0);
        drawHeaders(false);
        ImGui::PushFont(fonts().code, kCodeSize);
        ImGuiListClipper clipper;
        clipper.Begin((int)source.lines.size());
        const int reveal = revealLine_ && revealLine_ <= source.lines.size() ? (int)revealLine_ - 1 : -1;
        if (reveal >= 0) clipper.IncludeItemByIndex(reveal);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const uint32_t line = (uint32_t)i + 1;
                ImGui::TableNextRow();
                const LineCost* cost = data.code.lineCost(file.index, line);
                drawFigures(data, cost ? &cost->cost : nullptr);
                if (cost) describeCost(context, data, cost->cost);
                ImGui::TableNextColumn();
                // The rest of the file is shown dimmed, for context.
                const bool inside = line >= file.first && line <= file.last;
                const float alpha = inside || cost ? 1 : kOutside;
                ImGui::PushStyleColor(ImGuiCol_Text, withAlpha(palette().muted, alpha));
                cellNumber(std::to_string(line));
                ImGui::PopStyleColor();
                ImGui::TableNextColumn();
                pickRow(data, { kNoIndex, line }, lineLinked(data, file, line), i);
                codeText(source.lines[(size_t)i], file.colors[(size_t)i], alpha);
                if (i == reveal) ImGui::SetScrollHereY(0.4f);
            }
        if (reveal >= 0) context.animate();
        revealLine_ = 0;
        ImGui::PopFont();
        endCodeTable();
    }

    // When the source is missing, lists the line numbers and their figures.
    void drawLineSummary(ViewContext& context, const CodeData& data, const CodeFile& file)
    {
        if (!beginCodeTable("summary", 1, 240)) return;
        setupColumn("Line", 0);
        drawHeaders(false);
        ImGui::PushFont(fonts().code, kCodeSize);
        int row = 0;
        for (const LineCost& line : data.code.lines)
        {
            if (line.file != file.index) continue;
            ImGui::TableNextRow();
            drawFigures(data, &line.cost);
            describeCost(context, data, line.cost);
            ImGui::TableNextColumn();
            pickRow(data, { kNoIndex, line.line }, lineLinked(data, file, line.line), row++);
            cellText(std::to_string(line.line));
        }
        ImGui::PopFont();
        endCodeTable();
        revealLine_ = 0;
    }

    // Makes the row react to the mouse, and highlights it if it is linked to what is pointed at.
    void pickRow(const CodeData& data, Pick pick, bool linked, int id)
    {
        if (linked) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, withAlpha(palette().accent, pick == active() ? kChosenRow : kChosenRow * 0.6f));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, withAlpha(palette().accent, 0.12f));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, withAlpha(palette().accent, 0.24f));
        ImGui::PushID(id);
        const bool pressed = ImGui::Selectable("##row", false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick);
        ImGui::PopID();
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) nextHovered_ = pick;
        ImGui::SameLine(0, 0);
        if (pressed && !ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            pin(data, pick);
            // The clicked row is already visible, so only the other side has to scroll.
            if (pick.line) revealLine_ = 0;
            else revealInstruction_ = kNoIndex;
        }
    }

    static void describeCost(ViewContext& context, const CodeData& data, const CodeCost& cost)
    {
        if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
        tooltip(std::format("{} samples right here ({} of the CPU time) and {} with what it calls", formatCount(cost.self), formatWeight(context.trace(), TreeTime::Cpu, cost.self), formatCount(cost.total))
            + std::format("\n{} of the function · {} of the selection", formatPercent(cost.self, data.code.cost.total), formatPercent(cost.self, (double)data.code.samples)));
    }

    // ---- Instructions ----------------------------------------------------------

    void drawAssembly(ViewContext& context, const CodeData& data)
    {
        const FunctionCode& code = *data.code.code;
        const uint8_t lanes = lanesOf(data);
        if (!data.files.empty())
        {
            // As tall as the file selector next to it, so that both tables start at the same height.
            ImGui::AlignTextToFramePadding();
            heading("Instructions");
            ImGui::SameLine(0, px(12));
            mutedText(formatCount(code.instructions.size()));
        }
        // The line numbers are left out in a narrow panel, because the source next to it already shows them.
        const bool withLines = !data.files.empty() && ImGui::GetContentRegionAvail().x > px(700);
        if (!beginCodeTable("instructions", withLines ? 4 : 3, 600)) return;
        ImGui::PushFont(fonts().code, kCodeSize);
        const float digits = ImGui::CalcTextSize(std::format("{:X}", code.instructions.back().rva).c_str()).x;
        ImGui::PopFont();
        ImGui::TableSetupColumn("Address", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, std::max(digits, ImGui::CalcTextSize("Address").x) + px(4));
        ImGui::TableSetupColumn("##jumps", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, px(kLaneWidth) * (float)(lanes + 2));
        setupColumn("Instruction", 0);
        if (withLines) setupColumn("Line", 165);
        drawHeaders(true);

        ImGui::PushFont(fonts().code, kCodeSize);
        const int addressColumn = (int)std::size(kFigures);
        Rows rows;
        ImGuiListClipper clipper;
        clipper.Begin((int)code.instructions.size());
        const int reveal = revealInstruction_ < code.instructions.size() ? (int)revealInstruction_ : -1;
        if (reveal >= 0) clipper.IncludeItemByIndex(reveal);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                ImGui::TableNextRow();
                drawInstruction(context, data, (uint32_t)i, addressColumn, rows);
                if (withLines) drawPlace(data, (uint32_t)i);
                if (i == reveal) ImGui::SetScrollHereY(0.4f);
            }
        drawJumps(data, rows, addressColumn + 1);
        if (reveal >= 0) context.animate();
        revealInstruction_ = kNoIndex;
        ImGui::PopFont();
        endCodeTable();
    }

    static uint8_t lanesOf(const CodeData& data)
    {
        uint8_t lanes = 0;
        for (const CodeJump& jump : data.jumps)
            if (jump.lane != kNoLane) lanes = std::max(lanes, (uint8_t)(jump.lane + 1));
        return lanes;
    }

    // The position of the visible rows, for drawing the arrows. All rows have the same height.
    struct Rows
    {
        uint32_t first = kNoIndex, last = 0;
        float top = 0, height = 0;
        float yOf(uint32_t row) const { return top + ((float)row - (float)first + 0.5f) * height; }
    };

    void drawInstruction(ViewContext& context, const CodeData& data, uint32_t index, int addressColumn, Rows& rows)
    {
        const FunctionCode& code = *data.code.code;
        const Instruction& instruction = code.instructions[index];
        const CodeCost& cost = data.code.instructions[index];
        drawFigures(data, &cost);
        ImGui::TableSetColumnIndex(addressColumn);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float height = ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.y * 2;
        // The clipper may draw the row to reveal apart from the visible ones.
        if (rows.first == kNoIndex || index != rows.last + 1) rows.first = index, rows.top = at.y - ImGui::GetStyle().CellPadding.y, rows.height = height;
        rows.last = index;
        if (index && instruction.rva != code.instructions[index - 1].rva + code.instructions[index - 1].length)
        {
            const ImVec2 left = ImGui::GetWindowPos();
            ImGui::TablePushBackgroundChannel();
            ImGui::GetWindowDrawList()->AddLine({ left.x, at.y - ImGui::GetStyle().CellPadding.y }, { left.x + ImGui::GetWindowWidth(), at.y - ImGui::GetStyle().CellPadding.y }, palette().muted);
            ImGui::TablePopBackgroundChannel();
        }
        ImGui::PushStyleColor(ImGuiCol_Text, palette().muted);
        cellNumber(std::format("{:X}", instruction.rva));
        ImGui::PopStyleColor();

        ImGui::TableSetColumnIndex(addressColumn + 2);
        pickRow(data, { index, 0 }, instructionLinked(data, index), (int)index);
        const bool hovered = nextHovered_.instruction == index, focused = focusedByKeys();
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) follow(context, data, instruction);
        if (asksForMenu()) { menuFor_ = index; ImGui::OpenPopup("instruction"); }
        if (menuFor_ == index) drawMenu(context, data, instruction);
        drawText(data, instruction);
        if ((focused || (hovered && ImGui::IsMouseHoveringRect({ ImGui::GetWindowPos().x, at.y }, { at.x, at.y + height }, false))) && cost.total) describeInstruction(context, data, index);
    }

    static void drawText(const CodeData& data, const Instruction& instruction)
    {
        const std::string_view all = instruction.text;
        const std::string_view operation = all.substr(0, all.find(' ')), rest = all.substr(operation.size());
        coloredText(codeColor(instruction.flow == Flow::Call ? CodeColor::Call : instruction.flow == Flow::Next ? CodeColor::Plain : CodeColor::Jump), operation);
        // The operands line up in a column, as in any listing.
        const float column = ImGui::CalcTextSize("cmovne").x, used = ImGui::CalcTextSize(operation.data(), operation.data() + operation.size()).x;
        ImGui::SameLine(0, std::max(column - used, 0.0f));
        codeText(rest, colorOperands(rest));
        if (instruction.calls.empty()) return;
        const std::string_view module = splitName(instruction.calls).module;
        if (module == splitName(data.function).module) return;
        // Only if the whole name fits, because half a name says nothing.
        const float taken = ImGui::GetItemRectMax().x - ImGui::GetCursorScreenPos().x, wide = ImGui::CalcTextSize(module.data(), module.data() + module.size()).x;
        if (taken + px(12) + wide > ImGui::GetContentRegionAvail().x) return;
        ImGui::SameLine(0, px(12));
        mutedText(module);
    }

    // For a call, goes to the code of the function called; for a jump, to its target.
    void follow(ViewContext& context, const CodeData& data, const Instruction& instruction)
    {
        if (!instruction.calls.empty()) { showCode(context, instruction.calls); return; }
        const uint32_t target = instruction.target == kNoIndex ? kNoIndex : data.code.code->indexOf(instruction.target);
        if (target != kNoIndex) pin(data, { target, 0 });
    }

    void drawMenu(ViewContext& context, const CodeData& data, const Instruction& instruction)
    {
        ImGui::PushFont(fonts().body, kBodySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(8), px(8) });
        if (ImGui::BeginPopup("instruction"))
        {
            if (ImGui::MenuItem("Show the code it calls", "Double click", false, !instruction.calls.empty())) follow(context, data, instruction);
            if (ImGui::MenuItem("Go to where it jumps", "Double click", false, instruction.calls.empty() && instruction.target != kNoIndex)) follow(context, data, instruction);
            ImGui::Separator();
            if (ImGui::MenuItem("Copy instruction")) ImGui::SetClipboardText(instruction.text.c_str());
            if (ImGui::MenuItem("Copy all the code")) ImGui::SetClipboardText(listing(data).c_str());
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
        ImGui::PopFont();
    }

    static std::string listing(const CodeData& data)
    {
        std::string out = data.function + "\n";
        for (size_t i = 0; i < data.code.instructions.size(); ++i)
        {
            const CodeCost& cost = data.code.instructions[i];
            const Instruction& instruction = data.code.code->instructions[i];
            out += std::format("{:>8} {:>10X}  {}\n", cost.self ? formatPercent(cost.self, data.code.cost.total) : "", instruction.rva, instruction.text);
        }
        return out;
    }

    void describeInstruction(ViewContext& context, const CodeData& data, uint32_t index)
    {
        const FunctionCode& code = *data.code.code;
        const CodeCost& cost = data.code.instructions[index];
        if (!ImGui::BeginTooltip()) return;
        ImGui::PushFont(fonts().body, kBodySize);
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34);
        text(std::format("{} samples right here ({})", formatCount(cost.self), formatWeight(context.trace(), TreeTime::Cpu, cost.self)));
        if (cost.total != cost.self) text(std::format("{} samples in what it calls or what interrupted it ({})", formatCount(cost.total - cost.self), formatWeight(context.trace(), TreeTime::Cpu, cost.total - cost.self)));
        mutedText(std::format("{} of the function · {} of the selection", formatPercent(cost.total, data.code.cost.total), formatPercent(cost.total, (double)data.code.samples)));
        if (cost.self)
        {
            ImGui::Separator();
            mutedText(kSkidHelp);
            const bool follows = index && (code.instructions[index - 1].flow == Flow::Next || code.instructions[index - 1].flow == Flow::Branch || code.instructions[index - 1].flow == Flow::Call);
            if (follows) text("Right before it runs:  " + code.instructions[index - 1].text);
            if (data.kind == CodeKind::Kernel || data.kind == CodeKind::Driver)
                mutedText("In drivers and the kernel, code that runs with interrupts off cannot be sampled: its time shows up where they are turned back on.");
        }
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ImGui::EndTooltip();
    }

    // The source line that it comes from, written once for consecutive instructions of the same line.
    void drawPlace(const CodeData& data, uint32_t index)
    {
        ImGui::TableNextColumn();
        const FunctionCode& code = *data.code.code;
        const uint32_t place = code.instructions[index].place;
        if (place >= code.places.size() || (index && code.instructions[index - 1].place == place)) return;
        const SourcePlace& p = code.places[place];
        if (p.file >= code.files.size()) return;
        const std::string& path = code.files[p.file].path;
        ImGui::PushStyleColor(ImGuiCol_Text, palette().muted);
        cellText(path.substr(path.find_last_of("\\/") + 1) + ":" + std::to_string(p.line));
        ImGui::PopStyleColor();
        if (p.inlined < code.inlined.size()) tooltip("Pasted in by the compiler from " + code.inlined[p.inlined]);
    }

    void drawJumps(const CodeData& data, const Rows& rows, int column)
    {
        // The clipper has already closed the last row, so the position comes from the column and not from a cell.
        const ImGuiTableColumn& place = ImGui::GetCurrentTable()->Columns[column];
        if (rows.first == kNoIndex || !place.IsVisibleX) return;
        ImGui::TablePushColumnChannel(column);
        const float step = px(kLaneWidth), right = place.WorkMaxX;
        const ImGuiWindow* window = ImGui::GetCurrentWindowRead();
        ImDrawList* list = ImGui::GetWindowDrawList();
        list->PushClipRect({ right - step * (kJumpLanes + 2), window->InnerRect.Min.y + ImGui::GetFrameHeight() }, { right + 1, window->InnerRect.Max.y }, true);
        const uint32_t pointed = active().instruction;
        for (const bool front : { false, true })
            for (const CodeJump& jump : data.jumps)
            {
                const bool strong = jump.from == pointed || jump.to == pointed;
                if (strong != front || (jump.lane == kNoLane && !strong)) continue;
                if (jump.first() > rows.last || jump.last() < rows.first) continue;
                const uint8_t lane = jump.lane == kNoLane ? lanesOf(data) : jump.lane;
                const float x = std::floor(right - step * (float)(lane + 1)) + 0.5f, from = std::floor(rows.yOf(jump.from)) + 0.5f, to = std::floor(rows.yOf(jump.to)) + 0.5f;
                const ImU32 color = strong ? palette().accent : withAlpha(palette().muted, 0.55f);
                const float thickness = strong ? px(1.5f) : 1.0f, head = px(3);
                list->AddLine({ right - px(1), from }, { x, from }, color, thickness);
                list->AddLine({ x, from }, { x, to }, color, thickness);
                list->AddLine({ x, to }, { right - head, to }, color, thickness);
                list->AddTriangleFilled({ right, to }, { right - head, to - head }, { right - head, to + head }, color);
            }
        list->PopClipRect();
        ImGui::TablePopColumnChannel();
    }

    ScopeHeader header_;
    Query<CodeKey, CodeData> code_;
    std::optional<std::string> copyOf_;         // function that copy_ is for
    std::optional<Frame> copy_;                 // the one chosen among the functions with the same name

    uint64_t shownFor_ = 0;
    Frame start_ = 0;                           // of the function on screen
    size_t file_ = 0;                           // in CodeData::files
    uint32_t fileShown_ = kNoIndex;             // the same file, as an index of FunctionCode::files
    size_t rank_ = 0;                           // in CodeData::hottest
    Pick hovered_, nextHovered_, pinned_;       // under the mouse in the last frame, under it in this one, and clicked
    uint32_t revealInstruction_ = kNoIndex, revealLine_ = 0;    // to scroll to
    bool withoutText_ = false;                                  // the file shown is not on this PC
    uint32_t menuFor_ = kNoIndex;
};

const RegisterView registration{ { kCodeView, "Code", DockArea::Main, 45, "Each line of a function and what it costs" }, makeView<CodeView> };
}
}
