#include "gui/views/flame_compare.h"
#include "analysis/profile_diff_text.h"
#include "analysis/program_choice.h"
#include "base/text.h"
#include "gui/views/calltree_data.h"
#include "gui/views/code_link.h"
#include "session/capture_library.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr float kRoomForBoth = 940;             // px at 96 DPI; the graph and the list fit side by side
constexpr size_t kNoticesInLine = 2;

std::string nameOf(const std::filesystem::path& file) { return narrow(file.stem().wstring()); }
bool sameFile(const std::filesystem::path& a, const std::filesystem::path& b)
{
    return equalsNoCase(narrow(a.lexically_normal().wstring()), narrow(b.lexically_normal().wstring()));
}

const char* unitName(DiffUnit unit) { return unit == DiffUnit::PerFrame ? " per frame" : " of the CPU time"; }

ImU32 changeColor(const DiffChange& change)
{
    return !change.proven ? palette().waiting : change.difference() > 0 ? palette().costsMore : palette().costsLess;
}

// The opacity of a block, according to how large the change is relative to its size.
float changeStrength(const DiffChange& change)
{
    return change.proven ? 0.42f + 0.58f * (float)std::pow(std::min(std::abs(change.strength()), 1.0), 0.75) : 0.3f;
}

ProfileScope profileScope(const Trace& trace, const Scope& scope)
{
    const TimeRange range = eventLimits(trace, scope.range);
    return { scope.process, scope.thread, scope.cpu, { range.t0, range.t1 } };
}
}

// ---- The other capture -------------------------------------------------------

void FlameComparison::start(ViewContext& context, const std::filesystem::path& file)
{
    if (sameFile(file, context.document().file()))
    {
        outcome_ = Notice{ "That is the capture that is open", "Choose another one to compare it with." };
        return;
    }
    const NamingOptions naming = context.services().naming();
    other_ = std::make_unique<OtherCapture>(file, DocumentOptions{ .symbolCache = naming.symbolCache, .allowDownload = naming.allowDownload, .symbolPath = naming.symbolPath, .workers = 1, .onChange = context.services().wake });
    ++otherId_;
    outcome_.reset();
    context.animate();
}

void FlameComparison::stop()
{
    other_.reset();
    swapped_ = false;
    outcome_.reset();
}

void FlameComparison::poll()
{
    if (other_) other_->poll();
}

bool FlameComparison::settled() const
{
    if (!other_ || other_->stage() == OtherCapture::Stage::Failed) return true;
    return ready() && !mine_.running() && !diff_.running();
}

void FlameComparison::update(ViewContext& context)
{
    if (!std::exchange(started_, true) && !context.services().compareWith.empty()) start(context, context.services().compareWith);
    if (!wanted_.empty()) start(context, std::exchange(wanted_, {}));
    if (!other_ || !other_->profile()) return;
    // Waits for all the names, because the missing ones would look like differences.
    Document& document = context.document();
    if (!document.symbols().busy)
        mine_.get(document, 0, UsesNames::Yes, [](const AnalysisContext& c, std::stop_token stop) { return std::make_shared<const StackProfile>(profileStacks(c.trace(), c.names(), stop)); });
    if (!mine_.value()) return;
    const Key key{ scopeOf(context.selection()), unit_, swapped_, mine_.generation(), otherId_ };
    diff_.get(document, key, UsesNames::No, [key, mine = *mine_.value(), other = other_->profile()](const AnalysisContext& c, std::stop_token stop) { return compare(c.trace(), key, mine, other, stop); });
}

void FlameComparison::drawChooser(ViewContext& context)
{
    if (flatButton("Compare with…")) ImGui::OpenPopup("captures");
    tooltip("Shows this capture against another one in a single graph: what costs more now, and what costs less.");
    drawChoices(context);
}

void FlameComparison::drawChoices(ViewContext& context)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(10), px(10) });
    ImGui::SetNextWindowSizeConstraints({ px(360), 0 }, { px(560), px(460) });
    if (ImGui::BeginPopup("captures"))
    {
        if (!game_)
        {
            const ProgramChoice& programs = context.document().programs();
            game_ = programs.game() ? context.trace().processes[programs.game()->process].name : "";
        }
        std::vector<const CaptureFile*> alike, rest;
        for (const CaptureFile& file : context.services().captures->files())
            if (!sameFile(file.path, context.document().file()) && (!other_ || !sameFile(file.path, other_->file())))
                (!game_->empty() && equalsNoCase(file.note.game, *game_) ? alike : rest).push_back(&file);
        std::filesystem::path chosen;
        auto list = [&](const std::string& title, const std::vector<const CaptureFile*>& files) {
            if (files.empty()) return;
            smallText(palette().muted, title);
            for (const CaptureFile* file : files)
            {
                std::string about = file->note.game;
                if (file->note.seconds > 0) about += std::format("{}{:.0f} s", about.empty() ? "" : " · ", std::max(file->note.seconds, 1.0));
                const float width = ImGui::GetContentRegionAvail().x, note = ImGui::CalcTextSize(about.c_str()).x;
                ImGui::PushID(file);
                const ImVec2 at = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##file", false, 0, { std::max(width, px(340)), 0 })) chosen = file->path;
                ImGui::PopID();
                const float room = std::max(width, px(340));
                clippedText(ImGui::GetWindowDrawList(), at, room - note - px(16), palette().text, nameOf(file->path));
                clippedText(ImGui::GetWindowDrawList(), { at.x + room - note, at.y }, note + 1, palette().muted, about);
            }
            ImGui::Dummy({ 0, px(4) });
        };
        list(game_->empty() ? "" : "Of " + *game_, alike);
        list(alike.empty() ? "Your captures" : "The others", rest);
        if (alike.empty() && rest.empty()) mutedText("There are no more captures in your folder.");
        ImGui::Separator();
        if (ImGui::MenuItem("Choose a file…"))
        {
            context.afterFrame([this](HWND owner) {
                if (const auto file = askForTrace(owner, L"Compare with")) wanted_ = *file;
            });
        }
        if (!chosen.empty()) start(context, chosen);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void FlameComparison::drawProgress(ViewContext& context)
{
    if (!other_)
    {
        if (outcome_) warningText(outcome_->text), tooltip(outcome_->detail);
        return;
    }
    const std::string name = nameOf(other_->file());
    ImGui::AlignTextToFramePadding();
    if (other_->stage() == OtherCapture::Stage::Failed)
    {
        warningText(name + " could not be compared: " + other_->error());
        ImGui::SameLine(0, px(12));
        if (ImGui::Button("Close")) stop();
        return;
    }
    const char* doing = "comparing…";
    double progress = other_->progress();
    if (other_->stage() == OtherCapture::Stage::Reading) doing = "reading it…";
    else if (other_->stage() == OtherCapture::Stage::Naming) doing = "looking for the names of its functions…";
    else if (other_->stage() == OtherCapture::Stage::Ready && context.document().symbols().busy)
    {
        const SymbolStatus& symbols = context.document().symbols();
        doing = "waiting for the names of the functions of this capture…";
        progress = symbols.total ? (double)symbols.resolved / symbols.total : -1;
    }
    else if (!diff_.error().empty()) doing = diff_.error().c_str();
    text("Comparing with " + name + ": " + doing);
    if (progress >= 0)
    {
        ImGui::SameLine(0, px(12));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos({ at.x, at.y + (ImGui::GetFrameHeight() - px(6)) / 2 });
        ImGui::ProgressBar((float)std::min(progress, 1.0), { px(140), px(6) }, "");
        ImGui::SameLine();
        ImGui::SetCursorScreenPos({ at.x + px(140), at.y });
        ImGui::Dummy({ 0, 0 });
    }
    ImGui::SameLine(0, px(12));
    if (ImGui::Button("Cancel")) stop();
}

// ---- The comparison ----------------------------------------------------------

std::vector<uint64_t> FlameComparison::pathsOf(const ProfileDiff& diff)
{
    std::vector<uint64_t> hashes, path(diff.nodes.size());
    for (const std::string& name : diff.names) hashes.push_back(nameHash(name));
    for (uint32_t i = 1; i < diff.nodes.size(); ++i)
        path[i] = i == diff.nowNode ? 1 : i == diff.goneNode ? 2 : childPath(path[diff.nodes[i].parent], hashes[diff.nodes[i].function]);
    return path;
}

FlameComparison::Data FlameComparison::compare(const Trace& trace, Key key, Profile mine, Profile other, std::stop_token stop)
{
    Data data{ .scope = key.scope, .other = key.other };
    const ProfileScope scope = profileScope(trace, key.scope);
    const ScopeMatch match = matchScope(*mine, scope, *other);
    if (!match.problem.empty())
    {
        data.diff.problem = match.problem;
        return data;
    }
    const StackProfile &before = key.swapped ? *mine : *other, &now = key.swapped ? *other : *mine;
    const ProfileScope &beforeScope = key.swapped ? scope : match.scope, &nowScope = key.swapped ? match.scope : scope;
    if (key.unit == DiffUnit::PerFrame) data.whyShare = whyNotPerFrame(before, beforeScope, now, nowScope);
    data.diff = compareProfiles(before, beforeScope, now, nowScope, data.whyShare.empty() ? key.unit : DiffUnit::Share, stop);
    if (stop.stop_requested() || !data.diff.problem.empty()) return data;

    const ProfileDiff& diff = data.diff;
    data.path = pathsOf(diff);
    const CodeKinds kinds(trace);
    for (const std::string& name : diff.names)
    {
        data.kinds.push_back(name.empty() ? CodeKind::Unknown : kinds.of(name));
        data.labels.push_back(shortName(name));
    }
    // A group stands for many functions, and its name says nothing without the module.
    for (size_t i = 0; i < diff.names.size(); ++i)
        if (diff.groups[i]) data.labels[i] = std::string(splitName(diff.names[i]).module) + " " + data.labels[i];
    const std::string change = diff.unit == DiffUnit::PerFrame && diff.whole.proven ? " (" + diffAmount(diff.unit, diff.whole.difference()) + ")" : "";
    if (diff.nowNode != kNoIndex) data.labels[diff.nodes[diff.nowNode].function] = "Now: " + diffValue(diff.unit, diff.whole.now) + unitName(diff.unit) + change;
    if (diff.goneNode != kNoIndex)
        data.labels[diff.nodes[diff.goneNode].function] = "No longer there: " + diffValue(diff.unit, (double)diff.nodes[diff.goneNode].total / ProfileDiff::kWidth) + unitName(diff.unit) + " that only “before” had";
    data.changed[0] = changedFunctions(diff, &DiffFunction::own);
    data.changed[1] = changedFunctions(diff, &DiffFunction::total);

    if (!data.whyShare.empty()) data.notices.push_back({ "Shares instead of time per frame", data.whyShare });
    if (!match.note.empty()) data.notices.push_back({ "Which one it is compared with", match.note });
    if (before.startedAt && now.startedAt && before.startedAt > now.startedAt)
        data.notices.push_back({ "“Before” is the newer one", "It was recorded after the one used as “now”. Swap them if you want to see what changed from the older one to the newer one.", false });
    for (DiffNote& note : diffNotes(before, now, diff)) data.notices.push_back({ std::move(note.text), std::move(note.detail), note.warning });
    std::ranges::stable_sort(data.notices, std::ranges::greater{}, &Notice::warning);
    return data;
}

// ---- Drawing -----------------------------------------------------------------

std::string FlameComparison::openName(const ViewContext& context) const { return nameOf(context.document().file()); }

FlameContent FlameComparison::content(const Data& data) const
{
    return { diff_.generation(), data.diff.nodes, data.path, data.diff.names, data.labels, data.kinds, diff_.stale() };
}

std::vector<Notice> FlameComparison::notices(const Data& data) const
{
    std::vector<Notice> out = data.notices;
    // More notices than these would push everything else out of the line.
    if (out.size() > kNoticesInLine)
    {
        Notice all{ std::format("{} things to keep in mind", out.size()), {}, std::ranges::any_of(out, &Notice::warning) };
        for (const Notice& notice : out) all.detail += (all.detail.empty() ? "" : "\n\n") + notice.text + "\n" + notice.detail;
        out = { std::move(all) };
    }
    if (outcome_) out.push_back(*outcome_);
    return out;
}

void FlameComparison::draw(ViewContext& context, std::string& search)
{
    const Data& data = *diff_.value();
    const ProfileDiff& diff = data.diff;
    if (diff.problem.empty()) canvas_.update(content(data), search);

    std::string about = describeScope(context.trace(), data.scope);
    if (diff.problem.empty())
    {
        const DiffSide &mine = swapped_ ? diff.before : diff.now, &other = swapped_ ? diff.now : diff.before;
        const bool frames = diff.unit == DiffUnit::PerFrame, narrowed = data.scope.range != TimeRange{ context.trace().start, context.trace().end };
        about += std::format(" · {} {} against {}{}", formatCount(frames ? mine.frames : mine.samples), frames ? "frames" : "samples", formatCount(frames ? other.frames : other.samples), narrowed ? " in the whole of the other capture" : "");
    }
    header_.draw(context, about, notices(data), diff_.stale(), [&] { drawControls(context, data, search); });
    if (!other_) return context.animate();
    drawSummary(context, data);
    if (!other_) return context.animate();
    if (!diff.problem.empty()) return emptyState("Nothing to compare here", diff.problem);
    if (canvas_.zoom()) canvas_.drawBreadcrumb(context, content(data), ImGui::GetContentRegionAvail().x);

    const float available = ImGui::GetContentRegionAvail().x;
    if (available < px(kRoomForBoth)) return listOnly_ ? drawList(context, data) : drawGraph(context, data, search);
    const float list = std::clamp(available * 0.38f, px(440), px(680));
    if (ImGui::BeginChild("both", { available - list - px(12), 0 }, ImGuiChildFlags_NavFlattened)) drawGraph(context, data, search);
    ImGui::EndChild();
    ImGui::SameLine(0, px(12));
    if (ImGui::BeginChild("list", {}, ImGuiChildFlags_NavFlattened)) drawList(context, data);
    ImGui::EndChild();
}

void FlameComparison::drawControls(ViewContext& context, const Data& data, std::string& search)
{
    const ProfileDiff& diff = data.diff;
    if (!search.empty() && diff.problem.empty())
    {
        const size_t found = canvas_.matchedFunctions();
        ImGui::AlignTextToFramePadding();
        mutedText(!found ? "No matches" : std::format("{} {}", formatCount(found), found == 1 ? "function" : "functions"));
        ImGui::SameLine(0, px(12));
    }
    searchBox("##search", "Highlight functions or modules", search, px(230));
    ImGui::SameLine(0, px(12));
    if (ImGui::GetWindowWidth() < px(kRoomForBoth))
    {
        listOnly_ = segmented("shown", listOnly_, { { "Graph", "Every call, by its width." }, { "List", "What changed most, function by function." } }) == 1;
        ImGui::SameLine(0, px(12));
    }
    const bool cannot = !data.whyShare.empty();
    ImGui::BeginDisabled(cannot);
    const int unit = segmented("unit", cannot ? 1 : (int)unit_, {
        { "ms per frame", "CPU time that each frame of the game takes, adding up all the threads. Fair even if one capture is longer or has more FPS.\nLoads and pauses are left out." },
        { "Share", "Part of the CPU time that each function takes. If something grows, the rest shrinks, even if it takes as long as before." } });
    ImGui::EndDisabled();
    if (!cannot) unit_ = (DiffUnit)unit;
    if (cannot && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", data.whyShare.c_str());
    ImGui::SameLine(0, px(4));
    ImGui::BeginDisabled(!diff.problem.empty());
    if (flatButton("Export…")) ImGui::OpenPopup("export");
    ImGui::EndDisabled();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(8), px(8) });
    if (ImGui::BeginPopup("export"))
    {
        if (ImGui::MenuItem("Stacks with both figures (.folded)…")) exportText(context, { L"Folded stacks (*.folded)", L"*.folded" }, L"difference.folded", differentialStacks(diff), outcome_);
        tooltip("For the tools that draw differential flame graphs.");
        if (ImGui::MenuItem("List of functions (.csv)…")) exportText(context, { L"Table (*.csv)", L"*.csv" }, L"difference.csv", diffCsv(diff), outcome_);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

// Returns its width.
float FlameComparison::drawLegend() const
{
    ImGui::BeginGroup();
    auto item = [](ImU32 color, const char* label, const char* help) {
        ImGui::BeginGroup();
        legendItem(color, label);
        ImGui::EndGroup();
        tooltip(help);
    };
    const char* strong = "The stronger the color, the larger the change for the size of the block. The figure beside the name says how much.";
    item(palette().costsMore, "Costs more now (+)", strong);
    ImGui::SameLine(0, px(16));
    item(palette().costsLess, "Costs less now (-)", strong);
    ImGui::SameLine(0, px(16));
    item(palette().waiting, "No clear change", "Either it did not change, or so little that it may be chance: no two captures are the same, not even of the same thing.");
    ImGui::EndGroup();
    return ImGui::GetItemRectSize().x;
}

// Which capture is which, what the colors mean, and how far this can be trusted.
void FlameComparison::drawSummary(ViewContext& context, const Data& data)
{
    // The legend is drawn first, because ImGui aligns what follows a button with its text.
    const ImVec2 at = ImGui::GetCursorPos();
    const float available = ImGui::GetContentRegionAvail().x;
    const bool explained = data.diff.problem.empty(), together = sidesWidth_ + legendWidth_ + px(16) <= available;
    if (explained)
    {
        ImGui::SetCursorPos({ together ? at.x + available - legendWidth_ : at.x, at.y + ImGui::GetStyle().FramePadding.y });
        if (const float width = drawLegend(); std::abs(width - legendWidth_) > 0.5f) legendWidth_ = width, context.animate();
        if (together) ImGui::SetCursorPos(at);
    }
    ImGui::BeginGroup();
    const bool stopped = drawSides(context);
    ImGui::EndGroup();
    if (const float width = ImGui::GetItemRectSize().x; std::abs(width - sidesWidth_) > 0.5f) sidesWidth_ = width, context.animate();
    if (stopped) return stop();

    smallText(palette().muted, "A game never does exactly the same twice: this shows where to look.");
    tooltip(kOneCaptureText);
    if (data.diff.goneNode == kNoIndex || canvas_.zoom()) return;
    ImGui::SameLine(0, px(16));
    smallText(palette().muted, "At the right of the graph, what only “before” had.");
}

// The names of the two captures. Returns whether the user ended the comparison.
bool FlameComparison::drawSides(ViewContext& context)
{
    const std::string open = openName(context), other = nameOf(other_->file());
    auto openText = [&] { ImGui::AlignTextToFramePadding(); text(open); };
    auto otherButton = [&] {
        if (menuButton((other + "###other").c_str())) ImGui::OpenPopup("captures");
        tooltip("Compare with another capture.");
        drawChoices(context);
    };
    ImGui::AlignTextToFramePadding();
    mutedText("Before");
    ImGui::SameLine();
    if (swapped_) openText(); else otherButton();
    ImGui::SameLine(0, px(16));
    ImGui::AlignTextToFramePadding();
    mutedText("Now");
    ImGui::SameLine();
    if (swapped_) otherButton(); else openText();
    toolbarGap();
    if (flatButton("Swap")) swapped_ = !swapped_, context.animate();
    tooltip("Exchanges before and now.");
    ImGui::SameLine(0, 0);
    return flatButton("Stop comparing");
}

FlameLook FlameComparison::look(const Data& data) const
{
    const ProfileDiff& diff = data.diff;
    auto block = [&data, &diff](uint32_t node, FlameMatch match) {
        FlameLook::Block out;
        const DiffChange& change = diff.totals[node];
        if (node == diff.nowNode || node == diff.goneNode) return FlameLook::Block{ palette().grid, 1, palette().text, {} };
        const bool context = diff.onlyContext[node];
        out.color = context ? palette().waiting : changeColor(change);
        out.strength = context ? 0.15f : changeStrength(change);
        if (match == FlameMatch::Other) out.strength *= 0.3f;
        out.text = context || match == FlameMatch::Other ? palette().muted : 0;
        if (change.proven && !context) out.note = diffAmount(diff.unit, change.difference());
        return out;
    };
    auto interest = [&diff, own = !withCalls_](uint32_t node) {
        const DiffChange& change = own ? diff.owns[node] : diff.totals[node];
        return (diff.onlyContext[node] ? 0 : std::abs(change.difference())) + 1e-9 * (double)diff.nodes[node].total;
    };
    return { block, [this, &data](const FlameCell& cell) { describeCell(data, cell); }, interest };
}

void FlameComparison::drawGraph(ViewContext& context, const Data& data, const std::string& search)
{
    canvas_.update(content(data), search);
    canvas_.draw(context, content(data), look(data));
}

void FlameComparison::describeCell(const Data& data, const FlameCell& cell) const
{
    const ProfileDiff& diff = data.diff;
    if (cell.folded)
    {
        heading(cell.folded == 1 ? "1 call too narrow to draw" : std::format("{} calls too narrow to draw", formatCount(cell.folded)));
        text(diffValue(diff.unit, (double)cell.weight / ProfileDiff::kWidth) + unitName(diff.unit) + " together");
        mutedText("Zoom into the block above to see them.");
        return;
    }
    const uint32_t function = diff.nodes[cell.node].function;
    ImGui::PushTextWrapPos(px(520));
    if (cell.node == diff.nowNode || cell.node == diff.goneNode)
    {
        heading(cell.node == diff.nowNode ? "What runs now" : "What is no longer there");
        ImGui::TextUnformatted(cell.node == diff.nowNode ? "Every block below is as wide as the time it takes now. Its color says how it compares with before."
            : "What only “before” ran, or has all but stopped running, as wide as the time it took. The faint blocks are still there: they only say where the others were called from.");
        if (cell.node == diff.nowNode) mutedText(diffHeadline(diff) + ".");
        else if (diff.goneUnproven > 0) mutedText("Another " + diffValue(diff.unit, diff.goneUnproven) + unitName(diff.unit) + " in small pieces was only seen before, but that may be chance.");
        ImGui::PopTextWrapPos();
        return;
    }
    const FunctionName name = splitName(diff.names[function]);
    heading(name.name);
    kindSwatch(data.kinds[function]);
    mutedText(name.module.empty() ? std::string(kindLabel(data.kinds[function])) : std::string(name.module) + (data.kinds[function] == CodeKind::Unknown ? "" : std::string(" · ") + kindLabel(data.kinds[function])));
    if (diff.onlyContext[cell.node]) mutedText("Still there. It is only here to say who called what is gone.");
    if (ImGui::BeginTable("figures", 5, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings))
    {
        ImGui::TableNextRow();
        for (const char* title : { "Before", "Now", "Change", "", diff.unit == DiffUnit::PerFrame ? "CPU per frame" : "share of the CPU time" }) ImGui::TableNextColumn(), mutedText(title);
        auto line = [&](const char* label, const DiffChange& change) {
            ImGui::TableNextRow();
            for (const std::string& value : { diffValue(diff.unit, change.before), diffValue(diff.unit, change.now), diffAmount(diff.unit, change.difference()), diffPercent(change) }) ImGui::TableNextColumn(), cellNumber(value);
            ImGui::TableNextColumn();
            mutedText(label);
        };
        const DiffChange &total = diff.totals[cell.node], &own = diff.owns[cell.node];
        line("in this call and what it called", total);
        if (own.before || own.now) line("in its own code", own);
        const auto everywhere = std::ranges::find(diff.functions, function, &DiffFunction::function);
        if (everywhere != diff.functions.end() && (everywhere->total.now > total.now * 1.0001 || everywhere->total.before > total.before * 1.0001)) line("adding up every place it is called from", everywhere->total);
        ImGui::EndTable();
    }
    if (const std::string doubt = notProvenText(diff.unit, diff.totals[cell.node]); !doubt.empty()) mutedText(doubt);
    if (diff.groups[function]) mutedText("Several functions together: they have no name in one of the captures, so they cannot be told apart.");
    ImGui::PopTextWrapPos();
}

void FlameComparison::drawList(ViewContext& context, const Data& data)
{
    const ProfileDiff& diff = data.diff;
    ImGui::AlignTextToFramePadding();
    heading("What changed most");
    ImGui::SameLine(0, px(16));
    withCalls_ = segmented("part", withCalls_, { { "Own code", "Only the time in the code of each function." }, { "With what it calls", "Also the time of what each function calls: a function that is new, whole." } }) == 1;
    const std::vector<uint32_t>& rows = data.changed[withCalls_];
    if (rows.empty())
        return emptyState("Nothing changed beyond chance", diff.unit == DiffUnit::PerFrame && diff.whole.needed > 0
            ? "With these two captures, a change of about " + diffAmount(diff.unit, diff.whole.needed).substr(1) + " per frame or more in the total would have been seen."
            : "Longer captures show smaller changes.");

    double largest = 0;
    std::string widest;
    auto changeOf = [&](uint32_t row) -> const DiffChange& { return withCalls_ ? diff.functions[row].total : diff.functions[row].own; };
    for (uint32_t row : rows)
    {
        largest = std::max(largest, std::abs(changeOf(row).difference()));
        if (std::string value = diffAmount(diff.unit, changeOf(row).difference()); value.size() > widest.size()) widest = std::move(value);
    }
    const bool bars = ImGui::GetContentRegionAvail().x >= px(480);
    if (!beginTable("changes", 4, 340)) return;
    setupColumn("Function", 0, ImGuiTableColumnFlags_NoSort);
    constexpr ImGuiTableColumnFlags kFigure = ImGuiTableColumnFlags_NoSort | kNumeric;
    setupColumn("Before", 66, kFigure);
    setupColumn("Now", 66, kFigure);
    setupColumn("Change", bars ? 146.0f : 72.0f, kFigure);
    tableHeaders();
    const std::optional<std::string>& selected = context.selection().function;
    ImGuiListClipper clipper;
    clipper.Begin((int)rows.size());
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
        {
            const DiffFunction& f = diff.functions[rows[i]];
            const DiffChange& change = changeOf(rows[i]);
            const std::string& name = diff.names[f.function];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (selectableRow(rows[i], selected == name))
            {
                context.select([name](Selection& s) { s.function = name; });
                canvas_.goTo(content(data), look(data), f.function);
                context.animate();
            }
            codeRowLinks(context, name);
            drawFunctionName(data.labels[f.function], diff.groups[f.function] ? std::string_view() : splitName(name).module);
            ImGui::TableNextColumn();
            cellNumber(diffValue(diff.unit, change.before));
            ImGui::TableNextColumn();
            cellNumber(diffValue(diff.unit, change.now));
            ImGui::TableNextColumn();
            cellBar(largest > 0 ? std::abs(change.difference()) / largest : 0, changeColor(change), diffAmount(diff.unit, change.difference()), widest);
            tooltip(diffPercent(change));
        }
    endTable();
}
}
