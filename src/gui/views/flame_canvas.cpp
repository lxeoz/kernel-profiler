#include "gui/views/flame_canvas.h"
#include "base/text.h"
#include "gui/views/code_link.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <fstream>

namespace kprof::gui
{
namespace
{
constexpr float kMinWidth = 3;                  // px at 96 DPI; narrower blocks are folded into one
constexpr float kMinLabel = 26;                 // no text below this
constexpr float kShortPanel = 420;              // px at 96 DPI; in a panel lower than this, dominant rows become a strip
constexpr float kReadable = 120;                // px at 96 DPI; the block that goTo() goes to is at least this wide
constexpr double kDominant = 0.9;               // a block with this share of the width makes the whole row uninteresting

constexpr float kReadableContrast = 4.5f;

float luminance(ImVec4 c)
{
    auto linear = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * linear(c.x) + 0.7152f * linear(c.y) + 0.0722f * linear(c.z);
}
float contrast(float a, float b) { return (std::max(a, b) + 0.05f) / (std::min(a, b) + 0.05f); }

float rowHeight() { return std::round(ImGui::GetTextLineHeight() + px(3)); }
float stripHeight() { return std::round(px(6)); }

uint32_t functionNamed(const FlameContent& content, std::string_view name)
{
    const auto found = name.empty() ? content.names.end() : std::ranges::find(content.names, name);
    return found == content.names.end() ? kNoIndex : (uint32_t)(found - content.names.begin());
}
}

void FlameCanvas::update(const FlameContent& content, const std::string& search)
{
    const std::span<const CallTreeNode> nodes = content.nodes;
    if (version_ != content.version)
    {
        version_ = content.version;
        // If the zoomed call no longer exists, zooms to its closest ancestor that does.
        zoom_ = 0;
        for (uint64_t path : zoomPath_)
        {
            uint32_t child = nodes[zoom_].firstChild;
            while (child != kNoIndex && content.path[child] != path) child = nodes[child].nextSibling;
            if (child == kNoIndex) break;
            zoom_ = child;
        }
        const auto cursor = cursorPath_ ? std::ranges::find(content.path, cursorPath_) : content.path.end();
        cursor_ = cursor == content.path.end() ? 0 : (uint32_t)(cursor - content.path.begin());
    }
    if (matchesVersion_ == content.version && matchesZoom_ == zoom_ && search_ == search) return;
    matchesVersion_ = content.version;
    matchesZoom_ = zoom_;
    search_ = search;
    findMatches(content);
}

void FlameCanvas::findMatches(const FlameContent& content)
{
    const TextMatcher matcher(search_);
    matches_.assign(content.names.size(), false);
    matched_ = 0;
    matchedFunctions_ = 0;
    if (matcher.empty()) return;
    for (size_t i = 0; i < content.names.size(); ++i) matches_[i] = matcher.matches(content.names[i]);
    // Each branch is counted once, by its outermost match.
    std::vector<bool> present(content.names.size());
    uint32_t counted = 0;
    for (uint32_t i = std::max(zoom_, 1u); i < content.nodes[zoom_].subtreeEnd; ++i)
    {
        const uint32_t function = content.nodes[i].function;
        if (!matches_[function]) continue;
        if (!present[function]) { present[function] = true; ++matchedFunctions_; }
        if (i < counted) continue;
        matched_ += content.nodes[i].total;
        counted = content.nodes[i].subtreeEnd;
    }
}

void FlameCanvas::zoomTo(const FlameContent& content, uint32_t node)
{
    zoom_ = node;
    zoomPath_.clear();
    for (uint32_t i = node; i != 0; i = content.nodes[i].parent) zoomPath_.push_back(content.path[i]);
    std::ranges::reverse(zoomPath_);
}

void FlameCanvas::zoomOut(const FlameContent& content)
{
    if (!zoom_) return;
    // Zooming out goes up to the next fork, because going through single calls one by one shows nothing new.
    const std::span<const CallTreeNode> nodes = content.nodes;
    uint32_t node = nodes[zoom_].parent;
    while (node != 0 && nodes[nodes[node].parent].total == nodes[node].total) node = nodes[node].parent;
    zoomTo(content, node);
}

void FlameCanvas::goTo(const FlameContent& content, const FlameLook& look, uint32_t function)
{
    const std::span<const CallTreeNode> nodes = content.nodes;
    auto interest = [&](uint32_t node) { return look.interest ? look.interest(node) : (double)nodes[node].total; };
    uint32_t best = kNoIndex;
    for (uint32_t i = 1; i < nodes.size(); ++i)
        if (nodes[i].function == function && (best == kNoIndex || interest(i) > interest(best))) best = i;
    if (best == kNoIndex) return;
    setCursor(content, best);
    followed_ = content.names[function];
    scrollToCursor_ = true;

    // Keeps the zoom if the block is readable with it. Otherwise it zooms in as little as possible.
    auto readableFrom = [&](uint32_t from) { return layoutFor_.width * (float)((double)nodes[best].total / (double)nodes[from].total) >= px(kReadable); };
    auto inside = [&](uint32_t node) { return best >= node && best < nodes[node].subtreeEnd; };
    if (inside(zoom_) && readableFrom(zoom_)) return;
    uint32_t from = best;
    while (from != 0 && readableFrom(nodes[from].parent)) from = nodes[from].parent;
    zoomTo(content, from);
}

// The path to the zoomed call. Every step can be clicked.
void FlameCanvas::drawBreadcrumb(ViewContext& context, const FlameContent& content, float room)
{
    const std::span<const CallTreeNode> nodes = content.nodes;
    auto nameOf = [&](uint32_t node) { return node ? std::string_view(content.labels[nodes[node].function]) : std::string_view("All"); };
    const float separator = ImGui::CalcTextSize(" › ").x, limit = px(220);
    auto widthOf = [&](uint32_t node) { std::string_view name = nameOf(node); return std::min(ImGui::CalcTextSize(name.data(), name.data() + name.size()).x, limit) + separator; };

    // The two ends matter most: the way back to the root and the current call. The middle is cut first.
    std::vector<uint32_t> steps{ zoom_ };
    float used = widthOf(0) + separator * 2 + widthOf(zoom_);
    uint32_t node = nodes[zoom_].parent;
    for (; node != 0 && used + widthOf(node) <= room; node = nodes[node].parent)
    {
        used += widthOf(node);
        steps.push_back(node);
    }
    const bool cut = node != 0;
    steps.push_back(0);
    std::ranges::reverse(steps);

    std::optional<uint32_t> target;
    for (size_t i = 0; i < steps.size(); ++i)
    {
        if (i) { ImGui::SameLine(0, 0); mutedText(i == 1 && cut ? " › … › " : " › "); ImGui::SameLine(0, 0); }
        const std::string_view name = nameOf(steps[i]);
        const ImVec2 at = ImGui::GetCursorScreenPos(), full = ImGui::CalcTextSize(name.data(), name.data() + name.size());
        const ImVec2 size{ std::min(full.x, limit), full.y };
        const bool last = i + 1 == steps.size();
        ImGui::PushID((int)i);
        const bool pressed = actionArea("step", size);
        const bool hovered = ImGui::IsItemHovered() && !last;
        clippedText(ImGui::GetWindowDrawList(), at, size.x, last ? palette().text : hovered ? ImGui::GetColorU32(ImGuiCol_TextLink) : palette().muted, name);
        if (full.x > limit) tooltip(name);
        ImGui::PopID();
        if (pressed && !last) target = steps[i];
    }
    if (!target) return;
    zoomTo(content, *target);
    context.animate();
}

void FlameCanvas::layout(const FlameContent& content, const LayoutKey& key)
{
    if (layoutFor_ == key) return;
    if (layoutFor_.version != key.version || layoutFor_.zoom != key.zoom)
    {
        ownByKind_ = {};
        for (uint32_t i = std::max(key.zoom, 1u); i < content.nodes[key.zoom].subtreeEnd; ++i) ownByKind_[(size_t)content.kinds[content.nodes[i].function]] += content.nodes[i].self;
    }
    layoutFor_ = key;
    placeCells(content, key);
    placeRows(content, key);
}

void FlameCanvas::placeCells(const FlameContent& content, const LayoutKey& key)
{
    const std::span<const CallTreeNode> nodes = content.nodes;
    cells_.clear();
    rows_.assign(1, 0);
    const double scale = key.width / (double)nodes[key.zoom].total;

    // Children are sorted from heaviest to lightest, so the ones that are too narrow are together, and a
    // single block stands for all of them. That way the cost of drawing depends on the width and not on the tree.
    auto addChildren = [&](uint32_t parent, double x) {
        for (uint32_t child = nodes[parent].firstChild; child != kNoIndex;)
        {
            FlameCell cell{ child, 0, (float)x, 0, 0 };
            auto narrow = [&] { return (double)nodes[child].total * scale < key.minWidth; };
            if (!narrow()) cell.weight = nodes[child].total, child = nodes[child].nextSibling;
            else for (; child != kNoIndex && narrow(); child = nodes[child].nextSibling) cell.weight += nodes[child].total, ++cell.folded;
            x += (double)cell.weight * scale;
            cell.x1 = (float)x;
            if (!cell.folded || cell.x1 - cell.x0 >= 1) cells_.push_back(cell);
        }
    };
    if (key.zoom) cells_.push_back({ key.zoom, 0, 0, key.width, nodes[key.zoom].total });
    else addChildren(0, 0);
    while (rows_.back() < cells_.size())
    {
        const uint32_t begin = rows_.back(), end = (uint32_t)cells_.size();
        rows_.push_back(end);
        for (uint32_t i = begin; i < end; ++i)
            if (!cells_[i].folded) addChildren(cells_[i].node, cells_[i].x0);
    }
}

// Every thread starts with the same few nested calls. In a short panel they would take half the height
// without saying anything, so they are drawn as a thin strip.
void FlameCanvas::placeRows(const FlameContent& content, const LayoutKey& key)
{
    const uint32_t count = rowCount();
    auto functionOf = [&](uint32_t row) { return content.nodes[cells_[rows_[row]].node].function; };
    auto dominant = [&](uint32_t row) { return row < count && cells_[rows_[row]].x1 >= (float)kDominant * key.width; };
    // A row where the program calls another module, or where the kernel is entered, is interesting. From
    // there on every row keeps its text.
    auto crossing = [&](uint32_t row) {
        const CodeKind from = content.kinds[functionOf(row)], to = content.kinds[functionOf(row + 1)];
        return from != to && (from == CodeKind::Program || to == CodeKind::Kernel);
    };
    bool leading = key.compact;
    tops_.assign(1, 0);
    for (uint32_t row = 0; row < count; ++row)
    {
        leading = leading && dominant(row) && dominant(row + 1) && !crossing(row);
        const bool thin = leading && !(row == 0 && key.zoom) && !content.names[functionOf(row)].empty();
        tops_.push_back(tops_.back() + (thin ? stripHeight() : rowHeight()));
    }
}

uint32_t FlameCanvas::rowAt(float y) const
{
    const auto next = std::ranges::upper_bound(tops_, y);
    return (uint32_t)std::clamp<ptrdiff_t>(next - tops_.begin() - 1, 0, std::max((ptrdiff_t)rowCount() - 1, (ptrdiff_t)0));
}

void FlameCanvas::draw(ViewContext& context, const FlameContent& content, const FlameLook& look)
{
    // ImGui navigation is off inside, because the arrow keys move from call to call.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
    const bool open = ImGui::BeginChild("graph", {}, ImGuiChildFlags_None, ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_AlwaysVerticalScrollbar);
    ImGui::PopStyleVar();
    if (open)
    {
        const float width = ImGui::GetContentRegionAvail().x;
        layout(content, { content.version, zoom_, width, px(kMinWidth), ImGui::GetWindowHeight() < px(kShortPanel) });
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float height = tops_.back();
        ImGui::InvisibleButton("canvas", { std::max(width, 1.0f), std::max(height, ImGui::GetContentRegionAvail().y) }, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_EnableNav);
        const bool hovered = ImGui::IsItemHovered();
        const FlameCell* under = hovered ? cellAt(origin, ImGui::GetIO().MousePos) : nullptr;

        followSelection(context, content, look);
        drawCells(context, content, look, origin, under);
        openMenuWithKeys(content, origin);
        handleMouse(context, content, under);
        handleKeys(context, content, look, origin);
        if (under && !ImGui::IsPopupOpen("cell") && ImGui::BeginTooltip())
        {
            look.describe(*under);
            ImGui::EndTooltip();
        }
    }
    ImGui::EndChild();
}

const FlameCell* FlameCanvas::cellAt(ImVec2 origin, ImVec2 mouse) const
{
    const float y = mouse.y - origin.y, x = mouse.x - origin.x;
    if (y < 0 || y >= tops_.back()) return nullptr;
    const uint32_t row = rowAt(y);
    const auto cells = std::span(cells_).subspan(rows_[row], rows_[row + 1] - rows_[row]);
    auto next = std::ranges::upper_bound(cells, x, {}, &FlameCell::x0);
    if (next == cells.begin()) return nullptr;
    return x < std::prev(next)->x1 ? &*std::prev(next) : nullptr;
}

const FlameCell* FlameCanvas::find(uint32_t node, uint32_t& row) const
{
    if (node == 0 || node == kNoIndex) return nullptr;
    for (uint32_t r = 0; r < rowCount(); ++r)
        for (uint32_t i = rows_[r]; i < rows_[r + 1]; ++i)
            if (cells_[i].node == node && !cells_[i].folded) { row = r; return &cells_[i]; }
    return nullptr;
}

// When a function is selected in another view, scrolls to its most interesting block.
void FlameCanvas::followSelection(ViewContext& context, const FlameContent& content, const FlameLook& look)
{
    if (scrollToCursor_)
    {
        scrollToCursor_ = false;
        if (uint32_t row = 0; find(cursor_, row)) scrollToRow(row);
        context.animate();
    }
    const std::optional<std::string>& function = context.selection().function;
    if (followed_ == function || content.stale) return;
    followed_ = function;
    const uint32_t id = function ? functionNamed(content, *function) : kNoIndex;
    if (id == kNoIndex) return;
    const FlameCell* best = nullptr;
    uint32_t bestRow = 0;
    auto interest = [&](const FlameCell& cell) { return look.interest ? look.interest(cell.node) : (double)cell.weight; };
    for (uint32_t row = 0; row < rowCount(); ++row)
        for (uint32_t i = rows_[row]; i < rows_[row + 1]; ++i)
            if (const FlameCell& cell = cells_[i]; !cell.folded && content.nodes[cell.node].function == id && (!best || interest(cell) > interest(*best))) { best = &cell; bestRow = row; }
    if (!best) return;
    setCursor(content, best->node);
    scrollToRow(bestRow);
    context.animate();
}

void FlameCanvas::setCursor(const FlameContent& content, uint32_t node)
{
    cursor_ = node;
    cursorPath_ = content.path[node];
}

void FlameCanvas::scrollToRow(uint32_t row) const
{
    const float top = tops_[row], view = ImGui::GetWindowHeight();
    if (top < ImGui::GetScrollY() || top + rowHeight() > ImGui::GetScrollY() + view) ImGui::SetScrollY(top - (view - rowHeight()) / 2);
}

void FlameCanvas::drawCells(ViewContext& context, const FlameContent& content, const FlameLook& look, ImVec2 origin, const FlameCell* under) const
{
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float gap = std::max(1.0f, std::floor(px(1)));
    const std::optional<std::string>& selection = context.selection().function;
    const uint32_t selected = selection ? functionNamed(content, *selection) : kNoIndex;
    const float fade = content.stale ? 0.55f : 1;       // dimmed while a newer result is being calculated
    const float padding = px(5), textTop = std::floor((rowHeight() - gap - ImGui::GetTextLineHeight()) / 2);
    const bool focused = ImGui::IsWindowFocused();

    const float clipTop = ImGui::GetWindowPos().y, clipBottom = clipTop + ImGui::GetWindowHeight();
    for (uint32_t row = rowAt(clipTop - origin.y); row < rowCount() && origin.y + tops_[row] < clipBottom; ++row)
    {
        const float top = origin.y + tops_[row], bottom = origin.y + tops_[row + 1] - gap;
        const bool thin = bottom - top < rowHeight() - gap;
        for (uint32_t i = rows_[row]; i < rows_[row + 1]; ++i)
        {
            const FlameCell& cell = cells_[i];
            const ImVec2 from{ origin.x + cell.x0, top }, to{ std::max(origin.x + cell.x1 - gap, origin.x + cell.x0 + 1), bottom };
            if (cell.folded)
            {
                list->AddRectFilled(from, to, withAlpha(palette().waiting, (&cell == under ? 0.6f : 0.3f) * fade));
                continue;
            }
            const uint32_t function = content.nodes[cell.node].function;
            const FlameLook::Block block = look.block(cell.node, search_.empty() ? FlameMatch::NoSearch : matches_[function] ? FlameMatch::Match : FlameMatch::Other);
            const Ink ink = inkOn(block.color, (&cell == under ? std::min(block.strength + 0.2f, 1.0f) : block.strength) * fade);
            const ImU32 letters = block.text ? block.text : ink.text;
            list->AddRectFilled(from, to, withAlpha(block.color, ink.strength));
            if (function == selected) list->AddRect(from, to, palette().text, 0, px(1.5f));
            if (cell.node == cursor_ && focused && keyboard_) list->AddRect(from, to, palette().accent, 0, px(2));
            if (thin || to.x - from.x < px(kMinLabel)) continue;

            const std::string& label = content.labels[function];
            float room = to.x - from.x - padding * 2;
            if (!block.note.empty())
                if (const float name = ImGui::CalcTextSize(label.c_str()).x, note = ImGui::CalcTextSize(block.note.c_str()).x; name + note + px(12) <= room)
                {
                    list->AddText({ to.x - padding - note, from.y + textTop }, letters, block.note.c_str());
                    room = name + 1;
                }
            clippedText(list, { from.x + padding, from.y + textTop }, room, letters, label);
        }
    }
}

// In the middle of the opacity scale of a color, neither light nor dark text is readable. A block that falls
// there gets the nearest opacity where one of them is, which keeps the order from weak to strong.
FlameCanvas::Ink FlameCanvas::inkOn(ImU32 color, float strength) const
{
    auto found = std::ranges::find(inks_, color, [](const auto& entry) { return entry.first; });
    if (found == inks_.end())
    {
        const ImVec4 over = ImGui::ColorConvertU32ToFloat4(color), below = ImGui::ColorConvertU32ToFloat4(palette().surface);
        const float light = luminance(ImGui::ColorConvertU32ToFloat4(palette().text)), dark = luminance(ImGui::ColorConvertU32ToFloat4(palette().chrome));
        std::array<Ink, 101> scale;
        std::array<bool, 101> readable;
        for (size_t i = 0; i < scale.size(); ++i)
        {
            const float share = (float)i / 100;
            const float on = luminance({ over.x * share + below.x * (1 - share), over.y * share + below.y * (1 - share), over.z * share + below.z * (1 - share), 1 });
            scale[i] = { share, contrast(on, light) >= contrast(on, dark) ? palette().text : palette().chrome };
            readable[i] = std::max(contrast(on, light), contrast(on, dark)) >= kReadableContrast;
        }
        std::array<Ink, 101> inks = scale;
        for (int i = 0; i < (int)scale.size(); ++i)
            for (int away = 1; !readable[(size_t)i] && away < (int)scale.size(); ++away)
            {
                const int nearest = i - away >= 0 && readable[(size_t)(i - away)] ? i - away : i + away;
                if (nearest >= (int)scale.size() || !readable[(size_t)nearest]) continue;
                inks[(size_t)i] = scale[(size_t)nearest];
                break;
            }
        found = inks_.insert(inks_.end(), { color, inks });
    }
    return found->second[(size_t)std::clamp((int)(strength * 100 + 0.5f), 0, 100)];
}

// For the Menu key or Shift+F10: opens the menu of the block where the keyboard cursor is.
void FlameCanvas::openMenuWithKeys(const FlameContent& content, ImVec2 origin)
{
    if (ImGui::GetCurrentContext()->NavOpenContextMenuWindowId != ImGui::GetCurrentWindow()->ID) return;
    uint32_t row = 0;
    const FlameCell* cell = find(cursor_, row);
    if (!cell) return;
    menuPath_ = content.path[cell->node];
    menuAt_ = ImVec2{ origin.x + cell->x0 + px(12), origin.y + tops_[row + 1] };
    ImGui::OpenPopup("cell");
}

void FlameCanvas::handleMouse(ViewContext& context, const FlameContent& content, const FlameCell* under)
{
    if (ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0) keyboard_ = false;
    if (under && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        if (!under->folded)
        {
            setCursor(content, under->node);
            select(context, content, under->node);
        }
        context.animate();
    }
    if (under && !under->folded && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        zoomTo(content, under->node);
        ImGui::SetScrollY(0);
        context.animate();
    }
    if (under && !under->folded && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
    {
        menuPath_ = content.path[under->node];
        menuAt_.reset();
        ImGui::OpenPopup("cell");
    }
    if (menuAt_) ImGui::SetNextWindowPos(*menuAt_, ImGuiCond_Appearing);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(8), px(8) });
    if (ImGui::BeginPopup("cell"))
    {
        // Dear ImGui hides the focus in a window that handles its own keys, but a menu opened from it has to show it.
        if (menuAt_ && ImGui::IsWindowAppearing()) ImGui::SetNavCursorVisibleAfterMove();
        auto found = std::ranges::find(content.path, menuPath_);
        if (found == content.path.end()) ImGui::CloseCurrentPopup();
        else drawMenu(context, content, (uint32_t)(found - content.path.begin()));
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void FlameCanvas::drawMenu(ViewContext& context, const FlameContent& content, uint32_t node)
{
    const std::span<const CallTreeNode> nodes = content.nodes;
    const std::string& name = content.names[nodes[node].function];
    auto done = [&] { context.animate(); };
    if (!name.empty())
    {
        showCodeItem(context, name);
        ImGui::Separator();
    }
    if (ImGui::MenuItem("Zoom in here", "Double click")) { zoomTo(content, node); done(); }
    if (ImGui::MenuItem("Zoom out", "Backspace", false, zoom_ != 0)) { zoomOut(content); done(); }
    if (ImGui::MenuItem("Show everything", "Esc", false, zoom_ != 0)) { zoomTo(content, 0); done(); }
    if (name.empty()) return;
    ImGui::Separator();
    if (ImGui::MenuItem("Copy function name")) ImGui::SetClipboardText(name.c_str());
    if (ImGui::MenuItem("Copy call path"))
    {
        std::string path;
        for (uint32_t i = node; i != 0 && !content.names[nodes[i].function].empty(); i = nodes[i].parent) path = content.names[nodes[i].function] + "\n" + path;
        ImGui::SetClipboardText(path.c_str());
    }
}

void FlameCanvas::select(ViewContext& context, const FlameContent& content, uint32_t node)
{
    const std::string& name = content.names[content.nodes[node].function];
    if (name.empty()) return;
    followed_ = name;                           // it is already in view
    context.select([function = name](Selection& s) { s.function = function; });
}

void FlameCanvas::handleKeys(ViewContext& context, const FlameContent& content, const FlameLook& look, ImVec2 origin)
{
    if (!ImGui::IsWindowFocused() || ImGui::GetIO().WantTextInput || ImGui::GetIO().KeyMods != ImGuiMod_None) return;
    // Takes ownership of Escape, which would otherwise also move the focus out of the graph.
    ImGui::SetKeyOwner(ImGuiKey_Escape, ImGui::GetID("canvas"));
    auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key); };
    if (pressed(ImGuiKey_Backspace)) { zoomOut(content); context.animate(); return; }
    if (pressed(ImGuiKey_Escape)) { zoomTo(content, 0); context.animate(); return; }

    const bool up = pressed(ImGuiKey_UpArrow), down = pressed(ImGuiKey_DownArrow), before = pressed(ImGuiKey_LeftArrow), after = pressed(ImGuiKey_RightArrow);
    if (up || down || before || after) keyboard_ = true;
    uint32_t row = 0;
    const FlameCell* cell = find(cursor_, row);
    if (!cell)
    {
        // If there is no cursor yet or it is out of view, it starts at the top.
        if ((!up && !down && !before && !after) || cells_.empty()) return;
        row = 0;
        cell = &cells_[0];
    }
    else if (up && row > 0) cell = find(content.nodes[cell->node].parent, row);
    else if (down)
    {
        if (const FlameCell* child = find(content.nodes[cell->node].firstChild, row)) cell = child;
    }
    else if (before && cell > &cells_[rows_[row]]) --cell;
    else if (after && cell + 1 < cells_.data() + rows_[row + 1] && !cell[1].folded) ++cell;

    if (cell && (up || down || before || after))
    {
        setCursor(content, cell->node);
        scrollToRow(row);
        context.animate();
    }
    if (!cell || cell->folded) return;
    if (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter)) { zoomTo(content, cell->node); ImGui::SetScrollY(0); context.animate(); }
    else if (pressed(ImGuiKey_Space)) select(context, content, cell->node);
    else if (keyboard_)
    {
        // The same tooltip that the mouse would show, next to the block.
        const ImVec2 middle = ImGui::GetMainViewport()->GetCenter();
        const bool right = origin.x + cell->x0 > middle.x, above = origin.y + tops_[row + 1] > middle.y;
        ImGui::SetNextWindowPos({ origin.x + (right ? cell->x1 : cell->x0 + px(12)), origin.y + (above ? tops_[row] - px(6) : tops_[row + 1] + px(6)) },
            ImGuiCond_Always, { right ? 1.0f : 0.0f, above ? 1.0f : 0.0f });
        if (!ImGui::BeginTooltip()) return;
        look.describe(*cell);
        ImGui::EndTooltip();
    }
}

void exportText(ViewContext& context, FileType type, const wchar_t* name, std::string contents, std::optional<Notice>& outcome)
{
    context.afterFrame([type, name, contents = std::move(contents), &outcome](HWND owner) {
        const auto file = askWhereToSave(owner, L"Export", { &type, 1 }, name, type.pattern + 2);       // "*.csv"
        if (!file) return;
        std::ofstream out(*file, std::ios::binary);
        out << contents;
        out.close();
        if (out) outcome = Notice{ "Saved " + fileName(*file), narrow(file->wstring()), false };
        else outcome = Notice{ "The file could not be saved", "Nothing could be written in that folder. Choose another one." };
    });
}
}
