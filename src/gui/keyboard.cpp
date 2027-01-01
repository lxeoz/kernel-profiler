#include "gui/keyboard.h"
#include "gui/theme.h"

#include <imgui_internal.h>
#include <algorithm>
#include <string_view>
#include <vector>

namespace kprof::gui
{
namespace
{
constexpr ImGuiNavMoveFlags kTabbing = ImGuiNavMoveFlags_IsTabbing | ImGuiNavMoveFlags_Activate;

bool hasKeysOfItsOwn(const ImGuiWindow* window) { return window->Flags & ImGuiWindowFlags_NoNavInputs; }

// The table or graph that has the focus, or nullptr.
ImGuiWindow* blockWithFocus()
{
    ImGuiWindow* focused = ImGui::GetCurrentContext()->NavWindow;
    ImGuiWindow* block = focused ? focused->RootWindowForNav : nullptr;
    return block && block != block->RootWindow && block->ChildId ? block : nullptr;
}

ImGuiWindow* blockOfItem(ImGuiID item)
{
    for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows)
        if (item && window->ChildId == item && window->WasActive && !(window->ChildFlags & ImGuiChildFlags_NavFlattened)) return window;
    return nullptr;
}

// Makes Tab continue from the block as if the block were a single control of its parent.
void leave(const ImGuiWindow& block, int direction)
{
    ImGuiContext& g = *ImGui::GetCurrentContext();
    ImGuiWindow* around = block.ParentWindow;
    ImGui::SetNavWindow(around);
    ImGui::SetNavID(block.ChildId, ImGuiNavLayer_Main, around->NavRootFocusScopeId, ImGui::WindowRectAbsToRel(around, block.Rect()));
    ImGui::NavMoveRequestSubmit(ImGuiDir_None, direction < 0 ? ImGuiDir_Up : ImGuiDir_Down, kTabbing, ImGuiScrollFlags_KeepVisibleEdgeX | ImGuiScrollFlags_KeepVisibleEdgeY);
    g.NavTabbingDir = direction;
    g.NavTabbingCounter = -1;
}

bool isMenuBar(const ImGuiWindow* window) { return std::string_view(window->Name) == "##MainMenuBar"; }

// The stops of F6: the menu bar, the notices and the visible views, from top to bottom.
std::vector<ImGuiWindow*> parts()
{
    std::vector<ImGuiWindow*> out;
    for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows)
    {
        if (window != window->RootWindow || !window->WasActive || window->Hidden || window->DockNodeAsHost || (window->DockIsActive && !window->DockTabIsVisible)) continue;
        if (window->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoNavInputs)) continue;
        if (isMenuBar(window) || window->DC.NavLayersActiveMask & (1 << ImGuiNavLayer_Main)) out.push_back(window);
    }
    std::ranges::sort(out, [](const ImGuiWindow* a, const ImGuiWindow* b) { return a->Pos.y != b->Pos.y ? a->Pos.y < b->Pos.y : a->Pos.x < b->Pos.x; });
    return out;
}

void focusPart(ImGuiWindow* window)
{
    ImGuiContext& g = *ImGui::GetCurrentContext();
    ImGui::ClearActiveID();
    ImGui::FocusWindow(window, ImGuiFocusRequestFlags_RestoreFocusedChild);
    if (isMenuBar(window)) g.NavLayer = ImGuiNavLayer_Menu;
    if (isMenuBar(window) || !g.NavId) ImGui::NavInitWindow(g.NavWindow, true);
    ImGui::SetNavCursorVisibleAfterMove();
}

void focusMenus()
{
    if (ImGuiWindow* bar = ImGui::FindWindowByName("##MainMenuBar"); bar && bar->WasActive) focusPart(bar);
}

// A page can end in text without any control, which moving from control to control would never show.
void scrollPage(int direction)
{
    ImGuiContext& g = *ImGui::GetCurrentContext();
    if (!g.NavWindow || hasKeysOfItsOwn(g.NavWindow) || blockWithFocus() || g.ActiveId || g.IO.KeyMods) return;
    const ImGuiWindow* root = g.NavWindow->RootWindowForNav;
    if ((root->Flags & ImGuiWindowFlags_Popup) && !(root->Flags & ImGuiWindowFlags_Modal)) return;
    ImGuiWindow* page = nullptr;
    for (ImGuiWindow* window : g.Windows)
        if (window->WasActive && window->RootWindowForNav == root && window->ScrollMax.y > 0 && (!page || window->Size.x * window->Size.y > page->Size.x * page->Size.y)) page = window;
    if (!page) return;
    ImGui::NavMoveRequestCancel();
    ImGui::SetScrollY(page, page->Scroll.y + (float)direction * std::max(page->InnerRect.GetHeight() - ImGui::GetTextLineHeightWithSpacing(), 1.0f));
}
}

void KeyboardFocus::beginFrame()
{
    ImGuiContext& g = *ImGui::GetCurrentContext();
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) byKeys_ = false;

    // This Escape has already closed a list or a menu, so the dialog that contains it must not use it too.
    if (g.OpenPopupStack.Size < popups_ && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::SetKeyOwner(ImGuiKey_Escape, ImHashStr("##closed"), ImGuiInputFlags_LockThisFrame);

    // After a click in the menu bar, the keys still go to the view that had them.
    if (g.NavWindow && isMenuBar(g.NavWindow) && !g.NavCursorVisible && !g.ActiveId && g.OpenPopupStack.empty() && !g.NavAnyRequest) g.NavLayer = ImGuiNavLayer_Main;

    // When several windows appear at once, the focused one may end up with the focus scope of another, and then no key would
    // find anything in it.
    if (!alive_ && g.NavWindow && g.NavFocusScopeId != g.NavWindow->NavRootFocusScopeId) ImGui::SetNavFocusScope(g.NavWindow->NavRootFocusScopeId);
    if (std::exchange(entered_, false) && !alive_ && g.NavWindow && !hasKeysOfItsOwn(g.NavWindow)) ImGui::NavInitWindow(g.NavWindow, true);
    if (std::exchange(tabbing_, false))
        if (ImGuiWindow* block = blockOfItem(g.NavId))
        {
            ImGui::FocusWindow(block);
            ImGui::NavInitWindow(block, false);
            ImGui::SetNavCursorVisibleAfterMove();
            entered_ = byKeys_ = true;
        }
    if (ImGui::IsKeyPressed(ImGuiKey_Tab) && !g.IO.KeyCtrl && !g.IO.KeyAlt) tab();
    if (g.OpenPopupStack.empty()) changePart();
    // These keys scroll the page, unless the view uses them for something else, as the timeline does.
    constexpr ImGuiInputFlags kRepeat = ImGuiInputFlags_Repeat;
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown, kRepeat, ImGuiKeyOwner_NoOwner)) scrollPage(1);
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp, kRepeat, ImGuiKeyOwner_NoOwner)) scrollPage(-1);
}

void KeyboardFocus::tab()
{
    ImGuiContext& g = *ImGui::GetCurrentContext();
    tabbing_ = true;
    if (!g.NavWindow)
    {
        ImGui::FocusTopMostWindowUnderOne(nullptr, nullptr, nullptr, ImGuiFocusRequestFlags_RestoreFocusedChild);
        if (g.NavWindow) focusPart(g.NavWindow);
        return;
    }
    if (const ImGuiWindow* block = blockWithFocus(); block && g.NavLayer == ImGuiNavLayer_Main)
    {
        // The first Tab after a click only shows where the focus is, unless there is no item to show it on.
        const bool nothingInside = hasKeysOfItsOwn(block) || !block->DC.NavLayersActiveMask;
        if (nothingInside || g.NavTabbingDir != 0) return leave(*block, g.IO.KeyShift ? -1 : 1);
    }
    // The item that had the focus is gone. Searching for the one after it would find nothing, so it starts from the first.
    if (g.NavMoveSubmitted && g.NavTabbingDir > 0 && (!g.NavId || !alive_)) g.NavTabbingDir = 0;
}

void KeyboardFocus::changePart()
{
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    if ((ImGui::IsKeyPressed(ImGuiKey_F10, false) && !g.IO.KeyMods) || altAlone()) return focusMenus();
    if (!ImGui::IsKeyPressed(ImGuiKey_F6) || (g.IO.KeyMods & ~ImGuiMod_Shift)) return;
    const std::vector<ImGuiWindow*> all = parts();
    if (all.empty()) return;
    const auto at = std::ranges::find(all, g.NavWindow ? g.NavWindow->RootWindow : nullptr);
    const size_t count = all.size(), from = at == all.end() ? (g.IO.KeyShift ? 0 : count - 1) : (size_t)(at - all.begin());
    focusPart(all[(from + (g.IO.KeyShift ? count - 1 : 1)) % count]);
}

// Dear ImGui sends Alt to the menu layer of the current window, such as its tabs, and never to the menu bar of the program.
bool KeyboardFocus::altAlone() const
{
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    return altKey_ && ImGui::IsKeyReleased((ImGuiKey)altKey_) && !g.IO.KeyMods && g.IO.InputQueueCharacters.empty() && g.LastKeyboardKeyPressTime != g.Time;
}

void KeyboardFocus::endFrame()
{
    ImGuiContext& g = *ImGui::GetCurrentContext();
    alive_ = g.NavIdIsAlive;
    // If the first focused item is in a child window, ImGui does not remember it there, and it would be lost when a menu or a dialog closes.
    if (alive_ && g.NavWindow) g.NavWindow->NavLastIds[g.NavLayer] = g.NavId;
    popups_ = g.OpenPopupStack.Size;
    const ImGuiWindow* block = blockWithFocus();
    altKey_ = g.NavWindowingToggleLayer && !g.ActiveId ? g.NavWindowingToggleKey : 0;

    // Dear ImGui does not draw the focus on a window that handles its own keys.
    if (!byKeys_ || !block || !hasKeysOfItsOwn(block) || !block->WasActive) return;
    const ImRect edge = block->OuterRectClipped;
    block->DrawList->PushClipRect(edge.Min, edge.Max);
    block->DrawList->AddRect({ edge.Min.x + 1, edge.Min.y + 1 }, { edge.Max.x - 1, edge.Max.y - 1 }, palette().accent, px(kFieldRounding), px(2));
    block->DrawList->PopClipRect();
}
}
