#include "gui/settings_window.h"
#include "base/text.h"
#include "gui/recorder.h"
#include "gui/widgets.h"
#include "session/symbol_storage.h"

#include <algorithm>
#include <cstdio>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr char kTitle[] = "Settings";

// px at 96 DPI. The labels of every section have the same width, so the fields line up.
constexpr float kWidth = 524, kLabelWidth = 164;

bool beginForm(const char* id)
{
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit)) return false;
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, px(kLabelWidth));
    ImGui::TableSetupColumn("field", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

void row(const char* label)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    text(label);
    ImGui::TableNextColumn();
}

void section(const char* title)
{
    ImGui::Dummy({ 0, px(10) });
    heading(title);
}

// Checkboxes for the modifiers and a list of keys. Returns whether the hotkey changed.
bool editHotkey(const char* id, const char* label, remote::Hotkey& hotkey, remote::HotkeyState state)
{
    bool changed = false;
    remote::Hotkey edited = hotkey;
    ImGui::PushID(id);
    row(label);
    changed |= checkbox("Ctrl", edited.ctrl);
    ImGui::SameLine();
    changed |= checkbox("Shift", edited.shift);
    ImGui::SameLine();
    changed |= checkbox("Alt", edited.alt);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (beginField("##key", edited.key.empty() ? "None" : edited.key.c_str()))
    {
        if (ImGui::Selectable("None", edited.key.empty())) edited.key.clear(), changed = true;
        for (const std::string& name : remote::hotkeyNames())
            if (ImGui::Selectable(name.c_str(), edited.key == name)) edited.key = name, changed = true;
        ImGui::EndCombo();
    }
    if (state == remote::HotkeyState::Taken) coloredText(palette().warning, "⚠ Another program already uses it.");
    if (changed && !edited.key.empty() && !edited.valid())
    {
        // A key without modifiers would be taken from every other program, so Ctrl is added.
        edited.ctrl = true;
    }
    ImGui::PopID();
    if (changed) hotkey = edited;
    return changed;
}

std::string emptiedText(const SymbolStorage::Status& status)
{
    if (status.busy) return "The names of a capture are being loaded. Try again when that ends.";
    if (!status.emptied) return {};
    const auto& [freed, kept] = *status.emptied;
    if (!kept.files) return std::format("{} freed.", formatBytes(freed.bytes));
    return kept.files == 1 ? std::format("{} freed. One file was left because it is in use.", formatBytes(freed.bytes))
        : std::format("{} freed. {} files were left because they are in use.", formatBytes(freed.bytes), kept.files);
}

// How much space the downloaded symbols take, and a button to delete them.
void downloadedSymbols(SymbolStorage& symbols)
{
    using enum SymbolStorage::Work;
    const SymbolStorage::Status status = symbols.status();
    ImGui::AlignTextToFramePadding();
    if (status.work == Emptying) mutedText("Deleting the downloaded names…");
    else if (!status.use) mutedText("Measuring what the downloaded names take…");
    else if (!status.use->files) mutedText("There are no downloaded names on this PC.");
    else
    {
        text(std::format("The downloaded names take up {}.", formatBytes(status.use->bytes)));
        ImGui::SameLine();
        ImGui::BeginDisabled(status.work != None);
        if (ImGui::Button("Delete them")) symbols.empty();
        ImGui::EndDisabled();
        tooltip("Each one is downloaded again when a capture needs it, if downloading is on. The ones that an open capture is using stay.");
    }
    if (const std::string done = emptiedText(status); !done.empty()) smallText(palette().muted, done);
}
}

SettingsWindow::Changes SettingsWindow::draw(Settings& settings, const RecorderStatus& status, bool recording, SymbolStorage& symbols)
{
    Changes changes;
    if (std::exchange(opening_, false))
    {
        snprintf(symbols_, sizeof(symbols_), "%s", narrow(settings.symbolPath).c_str());
        symbols.measure();
        ImGui::OpenPopup(kTitle);
    }
    if (!beginCenteredDialog(kTitle, px(kWidth))) return changes;

    remote::RecordingSettings& r = settings.recording;
    if (recording) mutedText("Hotkeys and captures can be changed when the recording ends.");
    heading("Hotkeys");
    ImGui::BeginDisabled(recording);
    if (beginForm("hotkeys"))
    {
        changes.any |= editHotkey("record", "Start and stop", r.record, status.record);
        changes.any |= editHotkey("save", "Save the last seconds", r.save, status.save);
        changes.any |= editHotkey("mark", "Mark the moment", r.mark, status.mark);
        ImGui::EndTable();
    }
    auto same = [](const remote::Hotkey& a, const remote::Hotkey& b) { return !a.key.empty() && a == b; };
    if (same(r.record, r.save) || same(r.record, r.mark) || same(r.save, r.mark)) coloredText(palette().warning, "⚠ Two of them are the same: only one will work.");
    changes.any |= checkbox("Ask for permission when the program opens", settings.readyAtStart);
    tooltip("The hotkeys only work after Windows has given permission. With this they work from the beginning.");
    changes.any |= checkbox("Short sounds while recording", settings.sounds);
    tooltip("One each for: it starts, it ends, a capture is saved, a moment is marked and something fails. This window makes them, so they are not heard with kprof in a console.");

    section("Captures");
    if (beginForm("captures"))
    {
        row("Folder");
        ImGui::AlignTextToFramePadding();
        wrapped(palette().muted, narrow(settings.capturesFolder().wstring()));
        if (ImGui::Button("Choose another folder…")) changes.chooseFolder = true;
        if (!settings.captures.empty())
        {
            ImGui::SameLine();
            if (ImGui::Button("Use the usual one")) settings.captures.clear(), changes.any = true;
        }
        row("They may take up, in GB");
        int limit = (int)r.folderGb;
        ImGui::SetNextItemWidth(px(90));
        bool limited = ImGui::InputInt("##limit", &limit, 0);
        // The buttons repeat while held down, and go faster with Ctrl.
        const int step = ImGui::GetIO().KeyCtrl ? 50 : 10;
        ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
        ImGui::SameLine(0, px(4));
        if (iconButton("##less", Icon::Minus, "10 GB less, or 50 with Ctrl", limit > 0)) limit -= step, limited = true;
        ImGui::SameLine(0, px(2));
        if (iconButton("##more", Icon::Plus, "10 GB more, or 50 with Ctrl")) limit += step, limited = true;
        ImGui::PopItemFlag();
        if (limited) r.folderGb = (uint32_t)std::clamp(limit, 0, 1'000'000), changes.any = true;
        wrapped(palette().muted, r.folderGb ? "Recording stops there. Nothing is deleted by itself." : "0 = no limit, but it always leaves free space on the disk.", kSmallSize);
        ImGui::EndTable();
    }
    ImGui::EndDisabled();

    section("Names of functions");
    changes.any |= checkbox("Download the ones of Windows from Microsoft", settings.downloadSymbols);
    tooltip("Only requests symbols for Microsoft's own binaries. Applies to captures you open from now on.");
    downloadedSymbols(symbols);
    text("More folders with .pdb files, separated by semicolons");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##symbols", "D:\\MyGame\\Symbols", symbols_, sizeof(symbols_));
    if (ImGui::IsItemDeactivatedAfterEdit()) settings.symbolPath = widen(symbols_), changes.any = true;

    ImGui::Dummy({ 0, px(10) });
    if (beginForm("interface"))
    {
        ImGui::PushFont(fonts().strong, 0);
        row("Size of the interface");
        ImGui::PopFont();
        constexpr std::pair<float, const char*> kScales[] = { { 0.f, "Same as Windows" }, { 1.f, "100%" }, { 1.25f, "125%" }, { 1.5f, "150%" }, { 1.75f, "175%" }, { 2.f, "200%" }, { 2.5f, "250%" }, { 3.f, "300%" } };
        const auto scale = std::ranges::find(kScales, settings.scale, &std::pair<float, const char*>::first);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        if (beginField("##scale", scale == std::end(kScales) ? std::format("{:.0f}%", settings.scale * 100).c_str() : scale->second))
        {
            for (const auto& [value, label] : kScales)
                if (ImGui::Selectable(label, value == settings.scale)) settings.scale = value, changes.any = changes.scale = true;
            ImGui::EndCombo();
        }
        ImGui::EndTable();
    }

    ImGui::Dummy({ 0, px(10) });
    if (primaryButton("Done") || (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive())) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return changes;
}
}
