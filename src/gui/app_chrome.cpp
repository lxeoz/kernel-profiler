// The part of App around the views: the bar at the top with its menus, the status bar and the notices.
#include "analysis/process_label.h"
#include "gui/app.h"
#include "analysis/culprit_names.h"
#include "analysis/diagnosis_text.h"
#include "base/text.h"
#include "gui/notice_bar.h"
#include "gui/widgets.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <format>

namespace kprof::gui
{
namespace
{
constexpr float kLeastPath = 48;           // a name cut shorter than this says nothing
constexpr float kRecordSide = 10, kRecordGap = 8;
constexpr float kBarInset = 5;             // above and below the items of the bar that have a background
constexpr float kSearchWidth = 210;
float recordButtonWidth(const char* label) { return ImGui::CalcTextSize(label).x + px(kRecordSide + kRecordGap) + ImGui::GetStyle().FramePadding.x * 2; }

// Background of an item of the bar. The item itself is as tall as the bar, so that it is easy to click.
void barField(ImVec2 at, float width, ImU32 color)
{
    ImGui::GetWindowDrawList()->AddRectFilled({ at.x, at.y + px(kBarInset) }, { at.x + width, at.y + ImGui::GetFrameHeight() - px(kBarInset) }, color, px(kFieldRounding));
}

// A circle to record and a square to stop, as on any recorder.
bool recordButton(const char* label, bool recording, const char* help, bool enabled)
{
    const float side = px(kRecordSide), gap = px(kRecordGap);
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = actionArea("##record", { recordButtonWidth(label), ImGui::GetFrameHeight() });
    const bool over = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    barField(at, recordButtonWidth(label), recording ? withAlpha(palette().critical, over ? 0.32f : 0.2f) : over ? palette().fieldOver : palette().field);
    tooltip(help);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float alpha = enabled ? 1 : style.DisabledAlpha;
    const ImVec2 icon{ at.x + style.FramePadding.x, at.y + (ImGui::GetFrameHeight() - side) / 2 };
    const ImU32 color = withAlpha(palette().critical, alpha);
    if (recording) list->AddRectFilled(icon, { icon.x + side, icon.y + side }, color, px(1));
    else list->AddCircleFilled({ icon.x + side / 2, icon.y + side / 2 }, side / 2, color);
    list->AddText({ icon.x + side + gap, at.y + style.FramePadding.y }, withAlpha(palette().text, alpha), label);
    return pressed && enabled;
}

// Looks like the search box that it opens. Returns whether it was clicked.
bool searchButton()
{
    const Palette& p = palette();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = px(kSearchWidth), height = ImGui::GetFrameHeight(), y = at.y + ImGui::GetStyle().FramePadding.y;
    const bool pressed = actionArea("##search", { width, height });
    const bool over = ImGui::IsItemHovered();
    tooltip("Find a view, function, thread, process or module (Ctrl+P)");
    barField(at, width, over ? p.fieldOver : p.surface);
    ImDrawList* list = ImGui::GetWindowDrawList();
    drawIcon(list, { at.x + px(15), at.y + height / 2 }, Icon::Search, p.muted);
    list->AddText({ at.x + px(29), y }, over ? p.text : p.muted, "Search");
    constexpr const char* kKeys = "Ctrl+P";
    ImGui::PushFont(nullptr, kSmallSize);
    const ImVec2 keys = ImGui::CalcTextSize(kKeys);
    list->AddText({ at.x + width - px(10) - keys.x, at.y + (height - keys.y) / 2 }, p.muted, kKeys);
    ImGui::PopFont();
    return pressed;
}

// One of the limits on what the views show. Clicking it removes the limit. Returns whether it was clicked.
bool pathPart(const char* id, const std::string& label, const char* help, bool first, float right)
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const float gap = px(6), pad = px(9), cross = px(18), room = right - ImGui::GetCursorScreenPos().x - (first ? 0 : gap) - pad * 2 - cross;
    if (room < px(kLeastPath)) return false;
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* list = ImGui::GetWindowDrawList();
    if (!first)
    {
        at.x += gap;
        ImGui::SetCursorScreenPos(at);
    }
    // The label has names from the trace, so it cannot be the ImGui identifier.
    const float width = std::min(ImGui::CalcTextSize(label.data(), label.data() + label.size()).x, room);
    ImGui::PushID(id);
    const float whole = pad * 2 + width + cross;
    const bool pressed = actionArea("##remove", { whole, ImGui::GetFrameHeight() });
    ImGui::PopID();
    const bool over = ImGui::IsItemHovered();
    tooltip(help);
    barField(at, whole, over ? palette().fieldOver : palette().field);
    clippedText(list, { at.x + pad, at.y + style.FramePadding.y }, width + 1, palette().text, label);
    drawIcon(list, { at.x + whole - pad - px(3), at.y + ImGui::GetFrameHeight() / 2 }, Icon::Close, over ? palette().text : palette().muted);
    ImGui::SameLine(0, 0);
    return pressed;
}

std::string keyOf(const RegisteredView& type)
{
    const std::vector<const RegisteredView*> views = viewsByKey();
    const auto at = std::ranges::find(views, &type);
    return at == views.end() ? "" : std::format("Ctrl+{}", at - views.begin() + 1);
}
}

// The menus, the limits of the selection and the record button, in a single line.
void App::drawBar()
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { px(10), px(9) });
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(12), 0 });        // plus half the space between menus
    if (ImGui::BeginMainMenuBar())
    {
        ImGui::PopStyleVar(3);
        drawMenus();
        menusEnd_ = ImGui::GetCursorPosX() + px(20);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { px(10), px(9) });
        const float right = drawRecording();
        drawPath(right);
        ImGui::PopStyleVar();
        ImGui::EndMainMenuBar();
    }
    else ImGui::PopStyleVar(3);
}

void App::drawMenus()
{
    if (ImGui::BeginMenu("File"))
    {
        if (ImGui::MenuItem("Open capture…", "Ctrl+O")) action_ = Action::Open;
        if (ImGui::BeginMenu("Recent", !settings_.recent.empty()))
        {
            for (size_t i = 0; i < settings_.recent.size(); ++i)
            {
                ImGui::PushID((int)i);
                std::string name = fileName(settings_.recent[i]);
                if (ImGui::MenuItem(name.c_str())) pendingOpen_ = settings_.recent[i];
                tooltip(narrow(settings_.recent[i].wstring()));
                ImGui::PopID();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Clear list")) { settings_.recent.clear(); settingsFile_.save(settings_); }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Share as an image…", nullptr, false, hasTrace())) share_->open();
        tooltip("The result in a picture, to paste in Discord, Reddit or any chat.");
        if (ImGui::MenuItem("Export report…", nullptr, false, hasTrace())) report_->open();
        tooltip("Saves what this capture says in a page that you can send to anybody.");
        if (ImGui::MenuItem("Export data…", nullptr, false, hasTrace())) export_->open();
        tooltip("The results in JSON, or the frames in a CSV that CapFrameX opens.");
        if (ImGui::MenuItem("Save a copy with names…", nullptr, false, hasTrace())) copy_->open();
        tooltip("The whole capture, with the names of its functions inside, to open it on another PC.");
        if (ImGui::MenuItem("Send to the developer…", nullptr, false, hasTrace())) developer_->open(selection_.current().frame);
        tooltip("A small file about one slow frame, without your private data, to attach when you report a problem. Nothing is sent from here.");
        if (ImGui::MenuItem("Close capture", nullptr, false, document_ != nullptr)) action_ = Action::CloseTrace;
        ImGui::Separator();
        if (ImGui::MenuItem("Settings…")) settingsWindow_.open();
        tooltip("Hotkeys, captures folder, symbols and size of the interface");
        ImGui::Separator();
        if (ImGui::MenuItem("Exit", "Alt+F4")) action_ = Action::Exit;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Capture"))
    {
        const bool idle = recorder_.stage() == Recorder::Stage::Idle;
        ImGui::SeparatorText("What to record");
        auto kind = [&](const char* label, CaptureKind value, const char* help) {
            if (ImGui::MenuItem(label, nullptr, settings_.recording.profile == profileName(value), idle)) settings_.recording.profile = profileName(value), saveSettings();
            tooltip(help);
        };
        kind("Everything", CaptureKind::Diagnose, "Everything needed to find the cause of stutters.");
        kind("Less detail", CaptureKind::Light, "Lower overhead, but the causes of stutters are often left unexplained.");
        kind("Processor only", CaptureKind::CpuOnly, "No frames, GPU or disk.");
        ImGui::Separator();
        if (ImGui::MenuItem("Open captures folder")) action_ = Action::OpenFolder;
        tooltip("Before sharing a capture: Windows includes the path and the command line of every open program, which can hold your user name or even a password.");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View"))
    {
        auto item = [&](OpenView& v)
        {
            ImGui::MenuItem(v.type->info.title, keyOf(*v.type).c_str(), &v.visible);
        };
        for (OpenView& v : views_) if (!v.type->info.advanced) item(v);
        if (!views_.empty()) ImGui::Separator();
        if (ImGui::MenuItem("Search…", "Ctrl+P", false, hasTrace())) quick_->open();
        if (ImGui::MenuItem("Previous selection", "Alt+Left", false, hasTrace() && selection_.canGoBack())) selection_.back();
        if (ImGui::MenuItem("Next selection", "Alt+Right", false, hasTrace() && selection_.canGoForward())) selection_.forward();
        ImGui::Separator();
        if (ImGui::MenuItem(setAside_.empty() ? "Only this view" : "All the views again", "F11", false, currentView() != nullptr)) toggleAlone(*currentView());
        tooltip("Leaves the current view alone in the window. A double click on its tab does the same.");
        if (ImGui::MenuItem("Reset layout", nullptr, false, hasTrace()))
        {
            setAside_.clear();
            for (OpenView& v : views_) v.visible = !v.type->info.advanced;
            resetLayout_ = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Advanced", hasTrace()))
    {
        drawAdvanced();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Symbols"))
    {
        if (ImGui::MenuItem("Download Windows symbols", nullptr, &settings_.downloadSymbols)) saveSettings();
        tooltip("Only requests symbols for Microsoft's own binaries. Applies to captures you open from now on.");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help"))
    {
        if (ImGui::MenuItem("Keyboard and mouse", "F1")) shortcuts_.open();
        if (ImGui::MenuItem("What the words mean")) glossary_.open();
        ImGui::EndMenu();
    }
}

// At the right end of the bar. Returns where it starts.
float App::drawRecording()
{
    const Recorder::Stage stage = recorder_.stage();
    const RecorderStatus status = recorder_.status();
    const bool busy = stage == Recorder::Stage::Recording || stage == Recorder::Stage::Stopping;
    std::string label, help;
    switch (stage)
    {
    case Recorder::Stage::Idle:
        label = settings_.recording.memory ? "Watch for stutters" : "Record";
        help = settings_.recording.memory ? "Keeps the last seconds in memory and saves them when the game stutters. Requires administrator permission."
            : "Records system activity and opens it when stopped. Requires administrator permission.";
        break;
    case Recorder::Stage::Starting:
    case Recorder::Stage::Countdown: label = describeStage(recorder_), help = "Click to cancel"; break;
    case Recorder::Stage::Recording:
        label = "Stop " + describeStage(recorder_);
        help = status.memory ? "Stop watching. What was saved stays." : "Stop and open the capture.";
        if (recorder_.limit().count()) help += std::format(" It stops by itself after {} seconds.", recorder_.limit().count());
        break;
    case Recorder::Stage::Stopping: label = "Saving…"; break;
    }
    const float end = ImGui::GetWindowWidth() - px(12), record = end - recordButtonWidth(label.c_str());
    ImGui::SetCursorPosX(record);
    if (recordButton(label.c_str(), busy, help.c_str(), stage != Recorder::Stage::Stopping)) action_ = stage == Recorder::Stage::Idle ? Action::Record : Action::StopRecording;
    float left = record;
    if (const std::string live = busy && document_ ? liveSummary() : ""; !live.empty() && record > px(600))
    {
        left -= ImGui::CalcTextSize(live.c_str()).x + px(12);
        ImGui::SetCursorPosX(left);
        mutedText(live);
    }
    if (hasTrace() && left > px(640))
    {
        left -= px(kSearchWidth) + px(10);
        ImGui::SetCursorPosX(left);
        if (searchButton()) quick_->open();
    }
    return left;
}

// The views that are closed by default, with what each one is for.
void App::drawAdvanced()
{
    const float names = px(110), keys = px(76), mark = px(32);
    float widest = 0;
    for (const OpenView& v : views_)
        if (v.type->info.advanced) widest = std::max(widest, ImGui::CalcTextSize(v.type->info.advanced).x);
    bool all = true;
    for (OpenView& v : views_)
    {
        const ViewInfo& info = v.type->info;
        if (!info.advanced) continue;
        all = all && v.visible;
        const float left = ImGui::GetCursorPosX();
        if (ImGui::Selectable((std::string("##") + info.id).c_str(), false, 0, { names + widest + keys + mark, 0 })) reveal(v);
        ImGui::SameLine(left);
        text(info.title);
        ImGui::SameLine(left + names);
        mutedText(info.advanced);
        if (const std::string key = keyOf(*v.type); !key.empty()) { ImGui::SameLine(left + names + widest + px(24)); mutedText(key); }
        if (v.visible) { ImGui::SameLine(left + names + widest + keys + mark - ImGui::CalcTextSize("✓").x); text("✓"); }
    }
    ImGui::Separator();
    if (ImGui::Selectable(all ? "Close all of them" : "Open all of them"))
        for (OpenView& v : views_) if (v.type->info.advanced) v.visible = !all;
}

bool App::startsOpen(const RegisteredView& type) const
{
    return !type.info.advanced != std::ranges::contains(settings_.switchedViews, std::string_view(type.info.id));
}

void App::rememberViews()
{
    if (!rememberViews_ || options_.offscreen || !setAside_.empty()) return;       // the ones set aside are only hidden for a while
    bool changed = false;
    for (const OpenView& v : views_)
    {
        if (v.visible == startsOpen(*v.type)) continue;
        changed = true;
        if (!std::erase(settings_.switchedViews, v.type->info.id)) settings_.switchedViews.push_back(v.type->info.id);
    }
    if (changed) settingsFile_.save(settings_);
}

// A short version of the live figures, for when the start page is not visible.
std::string App::liveSummary() const
{
    const RecorderStatus status = recorder_.status();
    std::string summary = status.live.game.empty() ? "" : std::format("{} · {:.0f} FPS", shortened(status.live.game, 30), status.live.fps);
    if (status.memory && status.live.saved)
        summary += (summary.empty() ? "" : " · ") + (status.live.spent ? std::format("{} saved, no more by itself", status.live.saved) : std::format("{} saved", status.live.saved));
    return summary;
}

// What the views are limited to, from the program to the time range.
void App::drawPath(float end)
{
    const float right = ImGui::GetWindowPos().x + end - px(12);
    if (!hasTrace() || right - ImGui::GetWindowPos().x - menusEnd_ < px(kLeastPath)) return;
    ImGui::SetCursorPosX(menusEnd_);
    const Trace& trace = document_->trace();
    const Selection s = selection_.current();
    const TimeRange all{ trace.start, trace.end };
    bool first = true;
    auto part = [&](const char* id, const std::string& label, const std::string& help, auto remove) {
        if (pathPart(id, label, help.c_str(), std::exchange(first, false), right)) selection_.change(remove);
    };
    if (s.process && *s.process < trace.processes.size())
    {
        const Process& process = trace.processes[*s.process];
        part("process", shortened(processLabel(process), 40), std::format("Only this program is shown (PID {}). Click to show all of them.", process.pid), [](Selection& v) { v.process.reset(); v.thread.reset(); });
    }
    if (s.thread && *s.thread < trace.threads.size())
    {
        const Thread& thread = trace.threads[*s.thread];
        part("thread", thread.name.empty() ? "Thread " + threadLabel(trace, *s.thread) : shortened(thread.name, 30), std::format("Only this thread is shown (TID {}). Click to show all of them.", thread.tid), [](Selection& v) { v.thread.reset(); });
    }
    if (s.cpu) part("cpu", "CPU " + std::to_string(*s.cpu), "Only this CPU is shown. Click to show all of them.", [](Selection& v) { v.cpu.reset(); });
    if (s.frame) part("frame", "Frame " + formatCount(*s.frame), "Click to let go of this frame.", [](Selection& v) { v.frame.reset(); });
    if (s.function) part("function", shortened(*s.function, 50), "Click to let go of this function.", [](Selection& v) { v.function.reset(); });
    if (s.range != all) part("range", formatTime(trace, s.range.t0) + " – " + formatTime(trace, s.range.t1), "Only this moment is shown. Click to show the whole capture.", [all](Selection& v) { v.range = all; });
}

void App::drawStatus()
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { px(16), px(5) });
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, palette().chrome);
    if (ImGui::BeginViewportSideBar("##status", ImGui::GetMainViewport(), ImGuiDir_Down, ImGui::GetTextLineHeight() + px(10), kFlags))
    {
        if (hasTrace())
        {
            const Trace& trace = document_->trace();
            text(fileName(document_->file()));
            tooltip(narrow(document_->file().wstring()));
            ImGui::SameLine(0, px(16));
            mutedText(formatDuration(trace, trace.end - trace.start) + " · " + std::to_string(trace.cpus) + " logical CPUs");
            if (const std::string missing = missingDataText(trace); !missing.empty())
            {
                ImGui::SameLine(0, px(16));
                coloredText(palette().warning, "⚠ Incomplete capture");
                explained(missing);
            }
            if (const std::string note = slowFrames_->note(selection_.current()); !note.empty())
            {
                ImGui::SameLine(0, px(16));
                text(note);
            }
            drawSymbolStatus();
        }
        else mutedText(document_ ? narrow(document_->file().wstring()) : "No capture open");
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void App::drawSymbolStatus()
{
    const SymbolStatus& s = document_->symbols();
    std::string label;
    if (s.busy) label = (s.activity.empty() ? "Resolving symbols" : s.activity) + (s.total ? std::format(" · {} of {} modules", s.resolved, s.total) : "") + "…";
    else label = std::format("Symbols: {} modules", s.resolved) + (s.notes.empty() ? "" : std::format(" · notes: {}", s.notes.size()));

    ImGui::SameLine();
    const float space = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(label.c_str()).x;
    if (space > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + space);
    mutedText(label);
    if (s.notes.empty()) return;
    std::string notes;
    for (const std::string& note : s.notes) notes += (notes.empty() ? "" : "\n\n") + note;
    explained(notes);
}

void App::drawError()
{
    if (error_.empty() && notices_.all().empty()) return;
    // A long message wraps, so the height depends on the width.
    const float all = ImGui::GetMainViewport()->WorkSize.x, width = all - px(80);
    const float height = (error_.empty() ? 0 : ImGui::CalcTextSize(error_.c_str(), nullptr, false, width).y + px(12) + ImGui::GetStyle().FramePadding.y * 2) + noticesHeight(notices_, all);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    bool closed = false;
    NoticeAnswer answer;
    if (ImGui::BeginViewportSideBar("##error", ImGui::GetMainViewport(), ImGuiDir_Up, height, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking))
    {
        ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, 0);
        if (!error_.empty()) closed = warningBanner("notice", error_, true);
        ImGui::PopStyleVar();
        answer = drawNotices(notices_);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    if (closed) error_.clear();
    if (answer.open) pendingOpen_ = std::move(*answer.open);
    if (answer.openSession) pendingSession_ = std::move(*answer.openSession);
    if (answer.endLeftBehind) action_ = Action::EndLeftBehind;
    if (answer.dismissed) notices_.remove(*answer.dismissed);
    if (closed || answer.dismissed) window_->redraw(2);
}
}
