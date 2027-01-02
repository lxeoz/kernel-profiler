#include "gui/shortcuts_window.h"
#include "gui/widgets.h"

#include <algorithm>
#include <utility>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr char kTitle[] = "Keyboard and mouse";
constexpr float kKeysWidth = 150, kColumnWidth = 440;

struct Entry { const char* keys; const char* what; };

constexpr Entry kGeneral[] = {
    { "Ctrl+O", "Open a capture" },
    { "Ctrl+P", "Find a view, function, thread, process or module" },
    { "Ctrl+F", "Search in the view" },
    { "Alt+Left, Alt+Right", "Previous and next selection" },
    { "F8, Shift+F8", "Next and previous slow frame, by time" },
    { "F11", "Show only this view, or all of them again" },
    { "Double-click a tab", "The same" },
    { "Ctrl+W, middle click", "Close this view, or the tab clicked" },
    { "F1", "This list" },
};
constexpr Entry kMoving[] = {
    { "Tab, Shift+Tab", "Next and previous control" },
    { "Arrow keys", "Inside a table, a list or a chart. The headers are above the first row" },
    { "Enter, Space", "Press the control with the focus" },
    { "Menu, Shift+F10", "What the right button opens" },
    { "Page Up, Page Down", "Scroll" },
    { "F6, Shift+F6", "Next and previous part of the window" },
    { "Alt, F10", "The menus" },
    { "Esc", "Close what is open, or leave a table" },
};
constexpr Entry kTimeline[] = {
    { "Wheel", "Zoom at the pointer" },
    { "Drag", "Move" },
    { "Shift+drag, right-drag", "Select a range" },
    { "Double-click", "Select and fit" },
    { "Arrow keys or A, D", "Move" },
    { "+ and −, or W, S", "Zoom" },
    { "F", "Fit the selection" },
    { "R", "Select what is in view" },
    { "T", "Quiet threads too, or not" },
    { "N, P", "Next and previous slow frame" },
    { "Home", "Whole capture" },
    { "Esc", "Remove the range, then whole capture" },
};
constexpr Entry kStutters[] = {
    { "Up, Down", "Previous and next slow frame of the list, in its order" },
};
constexpr Entry kFrames[] = {
    { "Left, Right", "Go from frame to frame" },
    { "R", "Select what is in view" },
};
constexpr Entry kFlameGraph[] = {
    { "Double-click, Enter", "Zoom in on a block" },
    { "Backspace", "One step out" },
    { "Esc", "All the code" },
    { "Arrow keys", "Go from block to block" },
    { "Space", "Select the function" },
};
constexpr Entry kCallTree[] = {
    { "H", "Open the hottest path from here" },
    { "* on the keypad", "Open everything under this call" },
};

void row(const char* keys, const char* what)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    text(keys);
    ImGui::TableNextColumn();
    ImGui::PushTextWrapPos(0);
    mutedText(what);
    ImGui::PopTextWrapPos();
}

template <class Body> void groupOf(const char* title, Body body)
{
    heading(title);
    if (ImGui::BeginTable(title, 2, ImGuiTableFlags_NoPadOuterX))
    {
        ImGui::TableSetupColumn("keys", ImGuiTableColumnFlags_WidthFixed, px(kKeysWidth));
        ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
        body();
        ImGui::EndTable();
    }
    ImGui::Dummy({ 0, px(10) });
}

void group(const char* title, std::span<const Entry> entries)
{
    groupOf(title, [&] { for (const Entry& entry : entries) row(entry.keys, entry.what); });
}
}

void ShortcutsWindow::draw(std::span<const std::string> views, const remote::RecordingSettings& recording)
{
    if (std::exchange(opening_, false)) ImGui::OpenPopup(kTitle);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float gap = px(32), padding = ImGui::GetStyle().WindowPadding.x * 2 + ImGui::GetStyle().ScrollbarSize, most = viewport->WorkSize.x - px(40);
    const bool beside = most >= px(kColumnWidth) * 2 + gap + padding;
    const float width = std::min(beside ? px(kColumnWidth) * 2 + gap + padding : px(kColumnWidth) + padding, most);
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Always, { 0.5f, 0.5f });
    ImGui::SetNextWindowSizeConstraints({ width, 0 }, { width, viewport->WorkSize.y - px(24) });
    bool open = true;
    if (!beginDialog(kTitle, &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) return;
    const float column = beside ? px(kColumnWidth) : 0;

    beginSection("left", column);
    group("Anywhere", kGeneral);
    group("Without a mouse", kMoving);
    groupOf("Go to a view", [&] { for (size_t i = 0; i < views.size(); ++i) row(std::format("Ctrl+{}", i + 1).c_str(), views[i].c_str()); });
    endSection();
    if (beside) ImGui::SameLine(0, gap);
    beginSection("right", column);
    // These only work once the user has given permission, because kprof.exe is what listens to them.
    groupOf("Inside a game, while the recorder is ready", [&] {
        auto hotkey = [](const remote::Hotkey& key, const char* what) { row(key.valid() ? describe(key).c_str() : "Not set", what); };
        hotkey(recording.record, "Start and stop recording");
        hotkey(recording.save, "Save the last seconds, while watching for stutters");
        hotkey(recording.mark, "Mark the moment");
    });
    group("Timeline", kTimeline);
    group("Stutters", kStutters);
    group("Frames, on its first chart", kFrames);
    group("Flame graph", kFlameGraph);
    group("Call tree", kCallTree);
    endSection();

    endDialog();
}
}
