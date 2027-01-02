#include "gui/start_page.h"
#include "base/text.h"
#include "gui/notices.h"
#include "gui/session_page.h"
#include "gui/views/functions_scope.h"
#include "gui/widgets.h"

#include <imgui_internal.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <thread>

namespace fs = std::filesystem;

namespace kprof::gui
{
namespace
{
constexpr size_t kSparkPoints = 60 * remote::kSlicesPerSecond;
constexpr float kSparkHeight = 64;
constexpr size_t kHandful = 8;              // with this many captures or fewer there is no search box
constexpr float kRowPadding = 7;            // above and below each capture
enum CaptureColumn : int { NameColumn, GameColumn, DateColumn, DurationColumn, SizeColumn, MenuColumn, ColumnCount };

template <class Value> struct Choice { Value value; const char* label; const char* help = nullptr; };

// The fields of a column all have the same width.
void fieldWidth() { ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, px(240))); }

// A list to choose from. Returns whether something was chosen.
template <class Value, size_t N> bool choose(const char* id, Value& value, const Choice<Value> (&choices)[N])
{
    const auto current = std::ranges::find(choices, value, &Choice<Value>::value);
    bool changed = false;
    fieldWidth();
    if (!beginField(id, current == std::end(choices) ? "Custom" : current->label)) return false;
    for (const Choice<Value>& choice : choices)
    {
        if (ImGui::Selectable(choice.label, choice.value == value)) value = choice.value, changed = true;
        if (choice.help) tooltip(choice.help);
    }
    ImGui::EndCombo();
    return changed;
}

bool beginOptions(const char* id, float width)
{
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit, { width, 0 })) return false;
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, px(146));
    ImGui::TableSetupColumn("field", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

void option(const char* label, const char* help)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    mutedText(label);
    if (help) tooltip(help);
    ImGui::TableNextColumn();
}

// `written` has the epoch and units of FILETIME.
std::string formatDate(int64_t written)
{
    const FILETIME file{ (DWORD)written, (DWORD)(written >> 32) };
    SYSTEMTIME utc{}, local{};
    if (!FileTimeToSystemTime(&file, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return {};
    return std::format("{:04}-{:02}-{:02} {:02}:{:02}", local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute);
}

// A button without color that goes beside the main one, and is as tall.
bool plainButton(const char* label)
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { px(14), px(8) });
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleVar();
    return pressed;
}

// A hash of everything that the order and the search depend on. Another thread can change the files at any time, and they are few enough to hash on every frame.
uint64_t versionOf(const std::vector<CaptureFile>& files, const std::string& search)
{
    uint64_t version = std::hash<std::string>()(search);
    auto add = [&](uint64_t value) { version = (version ^ value) * 0x100000001B3; };
    for (const CaptureFile& file : files)
    {
        add(std::hash<std::wstring>()(file.path.native()));
        add(std::hash<std::string>()(file.note.game));
        add(file.bytes);
        add((uint64_t)file.written);
        add(std::hash<double>()(file.note.seconds));
        add(std::hash<double>()(file.note.slowMs));
    }
    return version;
}

// Sorts like Explorer: in any alphabet, and with "run 2" before "run 10".
std::partial_ordering compareText(const std::wstring& a, const std::wstring& b)
{
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, a.c_str(), -1, b.c_str(), -1, nullptr, nullptr, 0) <=> CSTR_EQUAL;
}

std::partial_ordering compareCaptures(int column, const CaptureFile& a, const CaptureFile& b)
{
    switch (column)
    {
    case NameColumn: return compareText(a.path.stem().native(), b.path.stem().native());
    case GameColumn:
        if (a.note.game.empty() != b.note.game.empty()) return a.note.game.empty() <=> b.note.game.empty();     // the unknown ones last
        return compareText(widen(a.note.game), widen(b.note.game));
    case DurationColumn: return a.note.seconds <=> b.note.seconds;
    case SizeColumn: return a.bytes <=> b.bytes;
    default: return a.written <=> b.written;
    }
}

// Three dots that open the menu of a row, for users who do not think of the right button.
bool moreButton()
{
    const ImVec2 at = ImGui::GetCursorScreenPos(), size{ std::max(ImGui::GetContentRegionAvail().x, 1.0f), ImGui::GetTextLineHeight() };
    const bool pressed = actionArea("##more", size);
    const ImU32 color = ImGui::IsItemHovered() ? palette().text : palette().muted;
    tooltip("Open, show in folder, rename or delete");
    for (int i = -1; i <= 1; ++i)
        ImGui::GetWindowDrawList()->AddCircleFilled({ at.x + size.x / 2 + px(5) * (float)i, at.y + size.y / 2 }, px(1.5f), color);
    return pressed;
}

// The longest frame of each tenth of a second. A tenth without frames leaves a gap.
void sparkline(const std::deque<float>& values, float typical, float width)
{
    const ImVec2 at = ImGui::GetCursorScreenPos(), size{ width, px(kSparkHeight) };
    ImGui::Dummy(size);
    ImDrawList* list = ImGui::GetWindowDrawList();
    if (values.empty() || !(typical > 0)) return;
    // The top is four typical frames, so that normal variation does not look dramatic. Longer frames touch the top.
    const float top = std::max(typical * 4, 20.0f), step = size.x / (float)kSparkPoints, right = at.x + size.x;
    const float usual = at.y + size.y * (1 - typical / top);
    list->AddLine({ at.x, usual }, { right, usual }, palette().grid, px(1));
    for (size_t i = 0; i < values.size(); ++i)
    {
        const float ms = values[values.size() - 1 - i], x = right - (float)i * step;
        if (!(ms > 0)) continue;
        const float height = std::max(std::min(ms / top, 1.0f) * size.y, px(1));
        list->AddRectFilled({ x - std::max(step, 1.0f), at.y + size.y - height }, { x, at.y + size.y }, ms > 2.5f * typical ? palette().warning : palette().accent);
    }
    tooltip(std::format("The longest frame of each tenth of a second, for the last minute. The line is the usual one, {}. The top is {}.", formatMs(typical), formatMs(top)));
}

constexpr Choice<uint32_t> kDurations[] = { { 30, "30 seconds" }, { 60, "1 minute" }, { 120, "2 minutes" }, { 300, "5 minutes" }, { 600, "10 minutes" }, { 1800, "30 minutes" },
    { 0, "Until I stop it", "It also stops if it fills the space that captures may take up." } };
constexpr Choice<uint32_t> kDelays[] = { { 0, "At once" }, { 3, "After 3 seconds" }, { 5, "After 5 seconds" }, { 10, "After 10 seconds" }, { 30, "After 30 seconds" } };
constexpr Choice<uint32_t> kRates[] = {
    { 1000, "1,000 times per second", "Enough to find what causes a stutter. Recommended." },
    { 2000, "2,000 times per second", "More detail in short stutters; files grow faster." },
    { 4000, "4,000 times per second", "For recordings under a minute." },
    { 8000, "8,000 times per second", "For a few seconds. It can slow the game down a little." } };
constexpr Choice<uint32_t> kMemory[] = { { 128, "128 MB" }, { 256, "256 MB" }, { 512, "512 MB" }, { 1024, "1 GB" }, { 2048, "2 GB" } };
constexpr Choice<double> kSlow[] = { { 16, "16 ms" }, { 25, "25 ms" }, { 33, "33 ms" }, { 50, "50 ms" }, { 100, "100 ms" } };
constexpr Choice<uint32_t> kSnapshots[] = { { 1, "1 file" }, { 3, "3 files" }, { 5, "5 files" }, { 10, "10 files" }, { 20, "20 files" }, { 50, "50 files" } };

struct ProfileText { const char* id; const char* label; const char* help; };
constexpr ProfileText kProfiles[] = {
    { "diagnose", "Everything", "Frames, graphics card, disk, processor, and why every program had to wait. What is needed to find the cause of a stutter." },
    { "light", "Less detail", "The same without the reasons of each wait. It disturbs the game less, but the causes of stutters are often left unexplained." },
    { "cpu", "Processor only", "What the processor was doing. No frames, graphics card or disk." } };
}

std::string describeStage(const Recorder& recorder)
{
    switch (recorder.stage())
    {
    case Recorder::Stage::Starting: return recorder.status().ready ? "Starting…" : "Waiting for permission…";
    case Recorder::Stage::Countdown: return std::format("Starting in {}…", recorder.status().countdown);
    case Recorder::Stage::Recording: return formatClock((double)recorder.elapsed().count());
    case Recorder::Stage::Stopping: return "Saving…";
    default: return "";
    }
}

std::string describeEnd(const remote::RecordingSettings& settings)
{
    if (!settings.seconds) return settings.stopWithGame ? "Goes on until you stop it or the game closes" : "Goes on until you stop it";
    const auto known = std::ranges::find(kDurations, settings.seconds, &Choice<uint32_t>::value);
    return std::format("Stops by itself after {}{}", known == std::end(kDurations) ? formatCount(settings.seconds) + " seconds" : known->label,
        settings.stopWithGame ? ", or when the game closes" : "");
}

void drawPace(const RecorderStatus& status, float width, std::string_view instead)
{
    const remote::LiveStatus& live = status.live;
    if (live.following == remote::Following::Off || live.following == remote::Following::Failed)
    {
        const bool failed = live.following == remote::Following::Failed;
        beginSection("pace", width);
        wrapped(failed ? palette().warning : palette().muted, !failed ? "The frames are not being looked at meanwhile, to disturb the game less. Those that the capture brings can be seen when it is opened."
            : status.memory ? "The frames cannot be followed, so nothing will be saved by itself. You can still save the last seconds yourself."
            : "The frames cannot be followed meanwhile, so the pace of the game is not shown.");
        endSection();
        return;
    }
    // It has the same parts with and without a game, so that the buttons below never move.
    const bool playing = !live.game.empty();
    beginSection("pace", width);
    if (!instead.empty()) mutedText(instead);
    else if (playing) cellText(live.game);
    else mutedText(live.following == remote::Following::Starting ? "Looking for the game…" : "No program is showing frames steadily, as a game does. Start the game or go back to it.");
    auto ms = [&](double value) { return playing ? formatMs(value) : "–"; };
    const Fact facts[] = {
        { .label = "Frames per second", .value = playing ? std::format("{:.0f}", live.fps) : "–" },
        { .label = "Usual frame", .value = ms(live.typicalMs) },
        { .label = "Longest in the last second", .value = ms(live.worstMs), .color = live.typicalMs > 0 && live.worstMs > 2.5 * live.typicalMs ? palette().warning : 0 } };
    factStrip("figures", facts);
    beginPanel("last minute");
    sparkline(status.frameMs, (float)live.typicalMs, ImGui::GetContentRegionAvail().x);
    endPanel();
    endSection();
}

void showInFolder(const fs::path& file)
{
    // On its own thread, because the disk can be asleep and Explorer slow to answer.
    std::thread([file] {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
        PIDLIST_ABSOLUTE item = nullptr;
        if (SUCCEEDED(SHParseDisplayName(file.c_str(), nullptr, &item, 0, nullptr))) SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
        // If the file no longer exists, open its folder.
        else ShellExecuteW(nullptr, L"open", file.parent_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        CoTaskMemFree(item);
        CoUninitialize();
    }).detach();
}

std::vector<uint32_t> findCaptures(const std::vector<CaptureFile>& files, std::string_view text)
{
    const TextMatcher matcher(text);
    std::vector<uint32_t> found;
    for (uint32_t i = 0; i < files.size(); ++i)
        if (matcher.matches(narrow(files[i].path.stem().native()) + " " + files[i].note.game)) found.push_back(i);
    return found;
}

void StartPage::draw(StartPageContext& context)
{
    beginSection("record", context.width);
    if (context.recorder.stage() == Recorder::Stage::Idle) drawSetup(context);
    else drawLive(context);
    endSection();
    ImGui::Dummy({ 0, px(24) });
    if (!context.sessions.sessions().empty())
    {
        context.openSession = drawSessions(context.sessions, context.watching, allSessions_, context.width);
        ImGui::Dummy({ 0, px(20) });
    }
    drawCaptures(context);
    drawPopups(context);
}

void StartPage::drawSetup(StartPageContext& context)
{
    remote::RecordingSettings& r = context.settings.recording;
    ImGui::PushFont(fonts().strong, kTitleSize);
    text("Record a game");
    ImGui::PopFont();
    ImGui::Dummy({ 0, px(4) });
    constexpr const char* kCatch = "Play for as long as you like. Only the last seconds are kept, in memory, and they are saved by themselves when a frame takes too long.";
    constexpr const char* kEverything = "From start to stop, into one file. Best when the stutter is easy to repeat.";
    const float gap = px(12);
    const bool beside = context.width >= px(600);
    const float card = beside ? std::floor((context.width - gap) / 2) : context.width;
    const float height = beside ? std::max(choiceCardHeight(kCatch, card), choiceCardHeight(kEverything, card)) : 0;
    auto way = [&](const char* label, bool memory, const char* help) {
        if (choiceCard(label, help, r.memory == memory, card, height) && r.memory != memory) r.memory = memory, context.settingsChanged = true;
    };
    way("Catch the next stutter", true, kCatch);
    if (beside) ImGui::SameLine(0, gap);
    way("Record everything", false, kEverything);
    ImGui::Dummy({ 0, 0 });
    const bool options = disclosure("Options", "Options", palette().muted);
    if (options) drawOptions(context);
    ImGui::Dummy({ 0, px(4) });

    if (primaryButton(r.memory ? "Start watching" : "Start recording")) context.action = PageAction::Record;
    if (!r.memory)
    {
        // Goes beside the button, where changing the mode moves nothing, or below it if there is no room.
        const std::string end = describeEnd(r);
        const float between = px(12), needed = between * 2 + ImGui::CalcTextSize(end.c_str()).x + ImGui::CalcTextSize("Change…").x;
        if (ImGui::GetItemRectMax().x + needed <= ImGui::GetCursorScreenPos().x + context.width) ImGui::SameLine(0, between);
        mutedText(end);
        if (!options)
        {
            ImGui::SameLine(0, between);
            if (link("Change…")) openDisclosure("Options"), goToStop_ = true;
            tooltip("Opens the options, where you choose when it stops.");
        }
    }
    ImGui::Dummy({ 0, px(4) });
    const RecorderStatus status = context.recorder.status();
    const std::string start = describe(r.record), save = describe(r.save);
    if (!status.ready)
    {
        const bool saves = r.memory && r.save.valid();
        smallText(palette().muted, "Windows asks for permission once.");
        if (r.record.valid() || saves)
        {
            smallText(palette().muted, "The hotkeys work from then on: " + (r.record.valid() ? start + " starts and stops" : "") + (r.record.valid() && saves ? ", " : "")
                + (saves ? save + " saves the last seconds" : "") + ".");
            ImGui::SameLine();
            ImGui::PushFont(nullptr, kSmallSize);
            if (link("Turn them on now")) context.action = PageAction::TurnOnHotkeys;
            ImGui::PopFont();
        }
    }
    else
    {
        using enum remote::HotkeyState;
        auto line = [&](remote::HotkeyState state, const std::string& key, const char* what) {
            if (state == Off) return;
            smallText(state == Taken ? palette().warning : palette().muted, state == Taken ? std::format("⚠ Another program already uses {}. Choose another in Settings.", key)
                : std::format("{} {}, also inside the game.", key, what));
        };
        line(status.record, start, "starts and stops");
        if (r.memory) line(status.save, save, "saves the last seconds");
        line(status.mark, describe(r.mark), "marks the moment when you notice something");
    }
}

void StartPage::drawOptions(StartPageContext& context)
{
    remote::RecordingSettings& r = context.settings.recording;
    bool changed = false;
    // Two groups of options, what is recorded and when it starts and ends. Side by side if both fit, with the same columns.
    beginPanel("options");
    const float space = ImGui::GetContentRegionAvail().x, gap = px(32);
    const bool beside = space >= px(740);
    const float width = beside ? std::floor((space - gap) / 2) : space;
    if (beginOptions("what", width))
    {
        option("What to record", nullptr);
        const auto profile = std::ranges::find(kProfiles, r.profile, &ProfileText::id);
        fieldWidth();
        if (beginField("##profile", profile == std::end(kProfiles) ? "" : profile->label))
        {
            for (const ProfileText& p : kProfiles)
            {
                if (ImGui::Selectable(p.label, r.profile == p.id)) r.profile = p.id, changed = true;
                tooltip(p.help);
            }
            ImGui::EndCombo();
        }
        if (profile != std::end(kProfiles)) tooltip(profile->help);

        option("Look at the processor", "How often it is written down what each core is doing.");
        changed |= choose("##rate", r.hertz, kRates);
        if (context.counters)
        {
            option("Hardware counters", nullptr);
            changed |= checkbox("Count cache misses and instructions", r.counters);
            tooltip("The processor counts them by itself. It shows whether slow code is waiting for memory.");
        }
        if (r.profile == "diagnose")
        {
            constexpr const char* kTraffic = "Writes down how many bytes and packets each program sends and receives, and when. The contents are never looked at. "
                "The addresses it talks to are only used, for a moment and in memory, to leave out what stays inside this PC: they are not in the capture.";
            option("Network traffic", kTraffic);
            changed |= checkbox("How much each program uses", r.extras.network);
            tooltip(kTraffic);
            wrapped(palette().muted, "Never what is sent or received, nor to whom.", kSmallSize);
            tooltip(kTraffic);
            option("Mouse", "Shows how long the game takes to answer: from when the mouse moves until its frame is seen.");
            changed |= checkbox("Input latency", r.extras.input);
            tooltip("Writes down when the mouse moved and when each program found out. Never where to, and nothing at all of the keyboard.");
            option("Files", "Opening a file or reading it can be slow without reaching the disk, for example because of an antivirus.");
            changed |= checkbox("Every call, not only the disk", r.extras.files);
            constexpr const char* kWaits = "Shows in which function each thread was waiting. It takes CPU time from the game, above all from one with many threads. "
                "Without it, the causes of the slow frames are still found.";
            option("Waits", kWaits);
            changed |= checkbox("Where each thread waited", r.extras.waits);
            tooltip(kWaits);
            option("Memory", "Which function asks Windows for memory.");
            changed |= checkbox("Who asks for it", r.extras.allocations);
            tooltip("Off unless you are looking for memory that grows: some programs ask thousands of times per second, and writing it down slows them.");
        }
        ImGui::EndTable();
    }
    if (beside) ImGui::SameLine(0, gap);
    else ImGui::Dummy({ 0, px(6) });
    if (beginOptions("when", width))
    {
        option("Start", "Time to go back to the game.");
        changed |= choose("##delay", r.delay, kDelays);
        if (!r.memory)
        {
            option("Stop", nullptr);
            changed |= choose("##duration", r.seconds, kDurations);
            // In a small window this option may be out of view. The focus also moves there, for the keyboard.
            if (std::exchange(goToStop_, false)) ImGui::ScrollToItem(), ImGui::FocusItem();
        }
        option("", nullptr);
        changed |= checkbox("Stop when the game closes", r.stopWithGame);
        tooltip("The game is the program that shows the most frames.");
        if (r.memory)
        {
            option("Memory to use", "The more, the further back a saved file goes: 256 MB are usually between 5 and 15 seconds. It never takes more than a quarter of the PC's memory.");
            changed |= choose("##memory", r.megabytes, kMemory);
            option("Save by itself", nullptr);
            changed |= checkbox("When a frame takes too long", r.automatic);
            if (r.automatic)
            {
                option("Too long is over", "And also 2.5 times what the frames before it took, so that a slow but steady game does not count.");
                changed |= choose("##slow", r.slowMs, kSlow);
                option("At most", "By itself, each time you start. The hotkey has no limit. The first ones are saved as they come, and the rest further apart, so that they reach the end of a long session. "
                    "With more of them, the causes of more stutters are known afterwards.");
                changed |= choose("##snapshots", r.snapshots, kSnapshots);
            }
        }
        ImGui::EndTable();
    }
    endPanel();
    context.settingsChanged |= changed;
}

void StartPage::drawLive(StartPageContext& context)
{
    const Recorder& recorder = context.recorder;
    const RecorderStatus status = recorder.status();
    const Recorder::Stage stage = recorder.stage();
    const bool recording = stage == Recorder::Stage::Recording, stopping = stage == Recorder::Stage::Stopping, preparing = !recording && !stopping;
    const bool memory = preparing ? context.settings.recording.memory : status.memory;
    ImGui::PushFont(fonts().strong, kTitleSize);
    text(recording ? std::format("{} · {}", memory ? "Watching for stutters" : "Recording", describeStage(recorder)) : describeStage(recorder));
    ImGui::PopFont();
    // Every stage of a recording has the same parts, even the empty ones, so that nothing moves and the
    // button stays under the mouse.
    ImGui::Dummy({ 0, px(4) });
    drawPace(status, context.width, stage == Recorder::Stage::Starting && !status.ready ? "Windows asks for it because recording needs administrator rights."
        : preparing ? "Getting ready to record." : stopping && !memory ? "Writing what was recorded." : "");
    std::string details = preparing ? " " : memory ? std::format("Saved by itself: {} of {}", status.live.saved, context.settings.recording.snapshots)
        : std::format("On disk: {}", formatBytes(status.live.bytes));
    if (context.watching)
        if (const size_t slow = context.watching->slow.size()) details += std::format(" · {} slow {} so far", formatCount(slow), slow == 1 ? "frame" : "frames");
    if (status.live.left) details += std::format(" · stops by itself in {}", formatClock(*status.live.left));
    mutedText(details);
    if (memory && status.live.spent)
    {
        const std::string save = status.save == remote::HotkeyState::Working ? describe(context.settings.recording.save) : "";
        wrapped(palette().warning, save.empty() ? "It has already saved by itself as many times as it may, so it saves no more. It goes on watching, and you can still save the last seconds yourself."
            : std::format("It has already saved by itself as many times as it may, so it saves no more. It goes on watching, and {} still saves the last seconds.", save));
    }
    if (status.live.lost) warningBanner("lost", std::format("{} events lost: the PC is too busy to write everything down, and there will be gaps.", formatCount(status.live.lost)), false);
    ImGui::Dummy({ 0, px(4) });
    ImGui::BeginDisabled(stopping);
    if (primaryButton(recording || stopping ? "Stop" : "Cancel")) context.action = PageAction::Stop;
    ImGui::EndDisabled();
    if (memory)
    {
        ImGui::SameLine();
        ImGui::BeginDisabled(!recording);
        if (plainButton("Save the last seconds")) context.action = PageAction::SaveNow;
        ImGui::EndDisabled();
    }
    ImGui::Dummy({ 0, px(4) });
    // Whether the hotkeys work is not known until there is permission. Their space is kept meanwhile.
    const remote::RecordingSettings& settings = context.settings.recording;
    auto hotkey = [&](remote::HotkeyState state, const auto& key, const std::string& what) {
        if (state == remote::HotkeyState::Working) smallText(palette().muted, describe(key) + what);
        else if (preparing && !status.ready && key.valid()) smallText(palette().muted, " ");
    };
    hotkey(status.record, settings.record, " stops it from inside the game.");
    if (memory) hotkey(status.save, settings.save, " saves the last seconds.");
    hotkey(status.mark, settings.mark, " marks the moment when you notice something." + (status.live.marks ? std::format(" Marked: {}.", status.live.marks) : ""));
}

void StartPage::drawCaptures(StartPageContext& context)
{
    const std::vector<CaptureFile>& files = context.library.files();
    const ImVec2 at = ImGui::GetCursorScreenPos(), padding = ImGui::GetStyle().FramePadding;
    const float line = ImGui::GetFrameHeight(), right = at.x + context.width;
    ImGui::PushFont(fonts().strong, kSubtitleSize);
    ImGui::SetCursorScreenPos({ at.x, at.y + (line - ImGui::GetTextLineHeight()) / 2 });
    text("Captures");
    ImGui::PopFont();
    // Aligned to the baseline of the title.
    ImGui::SetCursorScreenPos({ ImGui::GetItemRectMax().x + px(12), at.y + padding.y + px(1) });
    const uint32_t limit = context.settings.recording.folderGb;
    mutedText(files.empty() ? "" : formatBytes(context.library.bytes()) + (limit ? std::format(" of {} GB", limit) : ""));

    const float links = ImGui::CalcTextSize("Open another…").x + ImGui::CalcTextSize("Show folder").x + px(20);
    float top = at.y, next = at.y + line + px(8);
    if (files.size() > kHandful || !search_.empty())
    {
        // The search box goes below if it does not fit between the title and the links.
        const float room = right - links - ImGui::GetItemRectMax().x - px(40), width = std::min(room, px(240));
        if (width < px(130)) top = next, next += line + px(8);
        ImGui::SetCursorScreenPos({ width < px(130) ? at.x : right - links - px(20) - width, top });
        searchBox("##search", "Name or game", search_, width < px(130) ? context.width : width);
    }
    ImGui::SetCursorScreenPos({ std::max(right - links, at.x), at.y + padding.y });
    if (link("Open another…")) context.action = PageAction::OpenDialog;
    tooltip("An .etl file from another folder (Ctrl+O). You can also drop it here.");
    ImGui::SameLine(0, px(20));
    if (link("Show folder")) context.action = PageAction::OpenFolder;
    tooltip("Before sharing a capture: Windows includes the path and the command line of every open program, which can hold your user name or even a password.");
    ImGui::SetCursorScreenPos({ at.x, next });

    if (files.empty())
    {
        beginPanel("empty", { context.width, 0 });
        mutedText("What you record will be listed here.");
        endPanel();
        return;
    }
    const uint64_t version = versionOf(files, search_);
    if (version != foundFor_) foundFor_ = version, found_ = findCaptures(files, search_);
    if (found_.empty())
    {
        beginPanel("nothing", { context.width, 0 });
        mutedText("No capture has that name or game.");
        ImGui::SameLine(0, px(16));
        if (link("Show all of them")) search_.clear();
        endPanel();
        return;
    }
    const float text = ImGui::GetTextLineHeight(), rows = (text + px(kRowPadding) * 2) * (float)found_.size() + text + ImGui::GetStyle().CellPadding.y * 2;
    const float space = ImGui::GetWindowHeight() - ImGui::GetCursorPosY() - px(16);
    if (!beginTable("captures", ColumnCount, 560, ImGuiTableFlags_NoSavedSettings, { context.width, std::min(std::max(space, px(160)), rows + px(4)) })) return;
    setupColumn("Name", 0, ImGuiTableColumnFlags_NoHide);
    setupColumn("Game", 0);
    setupColumn("Date", 130, kNumeric | ImGuiTableColumnFlags_DefaultSort);
    setupColumn("Duration", 80, kNumeric);
    setupColumn("Size", 80, kNumeric);
    setupColumn("Menu", 36, ImGuiTableColumnFlags_NoSort | ImGuiTableColumnFlags_NoHide | ImGuiTableColumnFlags_NoResize | ImGuiTableColumnFlags_NoReorder);
    tableHeaders();
    const std::vector<uint32_t>& order = order_.sort(found_.size(), version, [&](int column, uint32_t a, uint32_t b) { return compareCaptures(column, files[found_[a]], files[found_[b]]); });
    ImGui::PushStyleVarY(ImGuiStyleVar_CellPadding, px(kRowPadding));
    ImGuiListClipper clipper;
    clipper.Begin((int)order.size());
    while (clipper.Step())
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) drawCapture(context, files[found_[order[row]]], (uint32_t)row);
    ImGui::PopStyleVar();
    endTable();
}

void StartPage::drawCapture(StartPageContext& context, const CaptureFile& capture, uint32_t row)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    // ImGui extends the highlight of a row by the item spacing, so this makes it fill the whole row.
    ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, px(kRowPadding) * 2);
    if (selectableRow(row, menu_ && chosen_ == capture.path)) context.open = capture.path;
    ImGui::PopStyleVar();
    bool wantsMenu = asksForMenu();
    cellText(narrow(capture.path.stem().native()));
    ImGui::TableNextColumn();
    if (capture.note.slowMs > 0) cellText(std::format("{} · {:.0f} ms stutter", capture.note.game, capture.note.slowMs));
    else cellText(capture.note.game.empty() ? "–" : capture.note.game);
    ImGui::PushStyleColor(ImGuiCol_Text, palette().muted);
    ImGui::TableNextColumn();
    cellNumber(formatDate(capture.written));
    ImGui::TableNextColumn();
    cellNumber(capture.note.seconds > 0 ? (capture.note.seconds < 60 ? std::format("{:.0f} s", std::max(capture.note.seconds, 1.0)) : formatClock(capture.note.seconds)) : "–");
    ImGui::TableNextColumn();
    cellNumber(formatBytes(capture.bytes));
    ImGui::PopStyleColor();
    if (ImGui::TableNextColumn())
    {
        ImGui::PushID((int)row);
        wantsMenu |= moreButton();
        ImGui::PopID();
    }
    // Kept by path and not by row, because a new capture or another order would change the row.
    if (wantsMenu) chosen_ = capture.path, openingMenu_ = true;
}

void StartPage::drawPopups(StartPageContext& context)
{
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
    if (std::exchange(openingMenu_, false)) ImGui::OpenPopup("capture menu");
    bool renaming = false, deleting = false;
    if ((menu_ = ImGui::BeginPopup("capture menu")))
    {
        if (ImGui::MenuItem("Open")) context.open = chosen_;
        if (ImGui::MenuItem("Show in folder")) showInFolder(chosen_);
        tooltip("Selects the file in Explorer.");
        ImGui::Separator();
        renaming = ImGui::MenuItem("Rename…");
        deleting = ImGui::MenuItem("Delete…");
        ImGui::EndPopup();
    }
    if (renaming)
    {
        snprintf(name_, sizeof(name_), "%s", narrow(chosen_.stem().native()).c_str());
        ImGui::OpenPopup("Rename capture");
    }
    if (deleting) ImGui::OpenPopup("Delete capture");
    if (beginDialog("Rename capture", nullptr, kFlags))
    {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(px(420));
        const bool entered = ImGui::InputText("##name", name_, sizeof(name_), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::Dummy({ 0, px(4) });
        const bool accepted = primaryButton("Rename", name_[0] != 0) || (entered && name_[0]);
        if (accepted) context.library.rename(chosen_, name_);
        ImGui::SameLine();
        if (accepted || plainButton("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (beginDialog("Delete capture", nullptr, kFlags))
    {
        text("Delete " + fileName(chosen_) + "?");
        mutedText("It does not go to the recycle bin.");
        ImGui::Dummy({ 0, px(4) });
        const bool accepted = plainButton("Delete");
        if (accepted) context.library.remove(chosen_);
        ImGui::SameLine();
        const bool kept = plainButton("Keep it");
        ImGui::SetItemDefaultFocus();
        if (accepted || kept || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
}
