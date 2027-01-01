#include "gui/session_page.h"
#include "base/text.h"
#include "gui/session_chart.h"
#include "gui/views/chart_parts.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace fs = std::filesystem;

namespace kprof::gui
{
namespace
{
constexpr size_t kMostListed = 100;         // frames listed for each cause; the chart has all of them
constexpr size_t kFewSessions = 3;

std::string nameOf(const SessionGameSummary& game) { return game.name.empty() ? "A program that could not be identified" : game.name; }

std::string slowText(uint32_t slow) { return slow ? std::format("{} slow {}", formatCount(slow), slow == 1 ? "frame" : "frames") : "No slow frames"; }

std::string captureText(const SessionCapture& capture, bool there)
{
    using enum SessionCapture::State;
    std::string out = capture.state == Failed ? "Could not be read: " + capture.problem : capture.state == Waiting ? "Not looked at yet." : slowText((uint32_t)capture.frames.size()) + ".";
    if (!there) out += " No longer in the captures folder.";
    return out;
}

// Moves to the right so that something of that width ends at the edge of the line.
void alignRight(float width) { ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(ImGui::GetContentRegionAvail().x - width, 0.0f)); }
}

SessionPage::SessionPage(std::function<void()> onChange, bool leaveFilesAlone) : leaveFilesAlone_(leaveFilesAlone), library_({ .onChange = std::move(onChange) }) {}

// ---- The session being watched -----------------------------------------------

void SessionPage::handle(const RecorderEvent& event, const remote::RecordingSettings& settings) { tracker_.handle(event, settings.slowMs, settings.slowRatio); }

fs::path SessionPage::worthSeeing() const
{
    const PlaySession* session = tracker_.current() ? tracker_.current() : tracker_.ended();
    return session && !session->empty() && (session->slow.size() > 1 || session->captures.size() > 1) ? library_.fileOf(*session) : fs::path();
}

void SessionPage::poll(bool recording, const NamingOptions& naming)
{
    naming_ = naming;
    library_.setRecording(recording);
    if (auto session = tracker_.toSave(std::chrono::steady_clock::now())) library_.store(std::move(*session));
    if (auto session = tracker_.takeEnded())
    {
        const fs::path file = library_.fileOf(*session);
        library_.store(std::move(*session));
        library_.study(file, naming_);
    }
    library_.poll();
}

void SessionPage::setCaptures(const fs::path& folder) { library_.open(folder); }

void SessionPage::close()
{
    tracker_.end();
    if (auto session = tracker_.takeEnded()) library_.store(std::move(*session));
}

// ---- The page ----------------------------------------------------------------

void SessionPage::show(const fs::path& session)
{
    open_ = session;
    askedToLook_ = false;
}

std::optional<SelectionChange> SessionPage::takeJump(const fs::path& capture, const Trace& trace)
{
    const std::optional<Jump> jump = std::exchange(jump_, std::nullopt);
    if (!jump || jump->capture != capture) return std::nullopt;
    const int64_t length = (int64_t)(jump->ms * (double)trace.frequency / 1000);
    std::optional<uint32_t> found;
    int64_t nearest = length / 2 + 1;
    for (uint32_t i = 0; i < trace.graphics.frames.size(); ++i)
    {
        const auto& frame = trace.graphics.frames[i];
        if (frame.process >= trace.processes.size() || trace.processes[frame.process].pid != jump->pid) continue;
        if (const int64_t away = std::abs(frame.presentEnd - jump->end); away < nearest) found = i, nearest = away;
    }
    if (!found) return std::nullopt;
    const TimeRange range{ std::max(jump->end - length, trace.start), std::min(jump->end, trace.end) };
    return [frame = *found, process = trace.graphics.frames[*found].process, range](Selection& s) { s.process = process, s.frame = frame, s.range = range; };
}

void SessionPage::openAt(const StoredSession& stored, const SessionStutter& stutter)
{
    wanted_ = stored.captures[stutter.capture];
    jump_ = Jump{ *wanted_, stutter.pid, stutter.end, stutter.ms };
}

std::optional<fs::path> SessionPage::draw(float width)
{
    wanted_.reset();
    const std::shared_ptr<const StoredSession> stored = library_.find(open_);
    if (link("Start page")) open_.clear();
    ImGui::Dummy({ 0, px(4) });
    if (!stored)
    {
        if (library_.settled()) mutedText("This summary is not there any more.");
        return std::nullopt;
    }
    if (stored->waiting() && !std::exchange(askedToLook_, true)) library_.study(stored->file, naming_);

    drawHeader(*stored, width);
    drawWork(*stored);
    for (size_t i = 0; i < stored->summary.games.size(); ++i)
    {
        ImGui::PushID((int)i);
        drawGame(*stored, stored->summary.games[i], width);
        ImGui::PopID();
    }
    if (stored->summary.games.empty()) mutedText("No game was seen in this session.");
    drawCaptures(*stored);
    ImGui::Dummy({ 0, px(4) });
    beginSection("notes", width);
    for (const std::string& note : sessionNotes(stored->session, stored->summary)) wrapped(palette().muted, note, kSmallSize);
    endSection();
    ImGui::Dummy({ 0, px(16) });
    return wanted_;
}

void SessionPage::drawHeader(const StoredSession& stored, float width)
{
    const char* copy = copiedAt_ >= 0 && ImGui::GetTime() - copiedAt_ < 2 ? "Copied" : "Copy summary";
    const float right = ImGui::GetCursorPosX() + width, buttons = ImGui::CalcTextSize("Copy summary").x + ImGui::CalcTextSize("Delete…").x + ImGui::GetStyle().FramePadding.x * 4 + px(8);
    ImGui::PushFont(fonts().strong, kTitleSize);
    text("Session of " + sessionDate(stored.session.date));
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right - buttons));
    if (ImGui::Button(std::format("{}###copy", copy).c_str(), { ImGui::CalcTextSize("Copy summary").x + ImGui::GetStyle().FramePadding.x * 2, 0 }))
    {
        // The clipboard also belongs to the user.
        if (!leaveFilesAlone_) ImGui::SetClipboardText(sessionText(stored.session, stored.summary).c_str());
        copiedAt_ = ImGui::GetTime();
    }
    tooltip("All of this as text, with how sure each cause is.");
    ImGui::SameLine(0, px(8));
    if (ImGui::Button("Delete…")) ImGui::OpenPopup("delete");
    if (ImGui::BeginPopup("delete"))
    {
        text("Delete this summary?");
        mutedText("Its captures stay where they are.");
        if (ImGui::Button("Delete"))
        {
            library_.remove(stored.file);
            open_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    const size_t captures = stored.session.captures.size();
    mutedText(std::format("{} long · {}", clockText(stored.summary.seconds), captures ? std::format("{} {}", captures, captures == 1 ? "capture" : "captures") : "no captures"));
    ImGui::Dummy({ 0, px(4) });
}

// The analysis of the captures of the session: its progress, or the button to start it.
void SessionPage::drawWork(const StoredSession& stored)
{
    const SessionLibrary::Work work = library_.work();
    if (work.file == stored.file && work.left)
    {
        const std::string left = work.left == 1 ? "1 capture" : std::format("{} captures", work.left);
        mutedText(work.paused ? std::format("{} left to look at. It goes on when the recording ends and the game is not in front.", left)
            : std::format("Looking for the causes: {} left · {:.0f}%", left, work.progress * 100));
        ImGui::SameLine(0, px(16));
        if (link("Stop")) library_.stopStudying();
    }
    else if (stored.summary.waiting || stored.summary.failed)
    {
        const uint32_t left = stored.summary.waiting + stored.summary.failed;
        mutedText(std::format("{} {} not been looked at, so the causes in {} are not known.", left, left == 1 ? "capture has" : "captures have", left == 1 ? "it" : "them"));
        ImGui::SameLine(0, px(16));
        if (link("Look now")) library_.study(stored.file, naming_);
        tooltip("It takes as much work as opening each one, so it is not done while you play.");
    }
}

void SessionPage::drawGame(const StoredSession& stored, const SessionGameSummary& game, float width)
{
    ImGui::Dummy({ 0, px(4) });
    ImGui::PushFont(fonts().strong, kSubtitleSize);
    text(nameOf(game));
    ImGui::PopFont();
    beginSection("figures", width);
    const Fact facts[] = {
        { .label = "Slow frames", .value = formatCount(game.slow), .color = game.slow ? 0 : palette().good },
        { .label = "Time lost to them", .value = lostText(game.lostMs), .help = "How much longer they took than the usual frame, added up." },
        { .label = "Of known cause", .value = std::format("{} of {}", formatCount(game.known[(size_t)SlowKnown::Explained]), formatCount(game.slow)),
            .help = "The cause is only known of those that a capture holds. Nothing is assumed about the rest." },
        { .label = "Played", .value = clockText(game.seconds), .help = "The time in which its frames were looked at." },
        { .label = "Frames", .value = formatCount(game.frames) } };
    factStrip("facts", facts);
    endSection();
    if (!game.slow) return;

    beginPanel("game", { width, 0 });
    if (const SessionStutter* clicked = drawSessionChart(stored, game)) openAt(stored, *clicked);
    ImGui::PushFont(nullptr, kSmallSize);
    legendItem(withAlpha(palette().accent, 0.4f), "Recorded in a capture");
    ImGui::SameLine(0, px(18));
    mutedText("A hollow mark is a slow frame whose cause is not known.");
    ImGui::PopFont();
    ImGui::Dummy({ 0, px(6) });

    const double most = std::max(game.causes.empty() ? 0.0 : game.causes[0].lostMs, std::ranges::max(game.knownMs));
    for (size_t i = 0; i < game.causes.size(); ++i)
    {
        ImGui::PushID((int)i);
        drawCause(stored, game, game.causes[i], most);
        ImGui::PopID();
    }
    for (const SlowKnown known : { SlowKnown::Unexplained, SlowKnown::Waiting, SlowKnown::Lost, SlowKnown::NotRecorded })
        if (game.known[(size_t)known]) drawRest(stored, game, known);
    endPanel();
}

void SessionPage::drawCause(const StoredSession& stored, const SessionGameSummary& game, const SessionCause& cause, double most)
{
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float bar = px(3), width = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorScreenPos({ at.x + px(16), at.y });
    ImGui::GetWindowDrawList()->AddCircleFilled({ at.x + px(5), at.y + px(4) + ImGui::GetTextLineHeight() / 2 }, px(4), causeColor(cause.group));
    const bool open = disclosure("frames", cause.title, palette().text);
    ImGui::SetCursorScreenPos({ at.x + px(34), ImGui::GetItemRectMax().y - px(2) });
    mutedText(causeText(cause));
    const SessionStutter& worst = game.stutters[cause.worst];
    if (canOpen(stored, worst))
    {
        ImGui::SameLine();
        alignRight(ImGui::CalcTextSize("Open the worst one").x);
        if (link("Open the worst one")) openAt(stored, worst);
    }
    const float y = ImGui::GetItemRectMax().y + px(4), from = at.x + px(34), room = at.x + width - from;
    ImGui::GetWindowDrawList()->AddRectFilled({ from, y }, { from + std::max(room * (float)(cause.lostMs / std::max(most, 1e-9)), px(2)), y + bar }, withAlpha(causeColor(cause.group), 0.8f), bar / 2);
    ImGui::SetCursorScreenPos({ at.x, y + bar + px(8) });
    ImGui::Dummy({ 0, 0 });
    if (open) drawFrames(stored, game, [&](const SessionStutter& s) { return s.known == SlowKnown::Explained && s.title == cause.title; });
}

// The slow frames without a known cause. They have no color or bar, so that they do not look like one more cause.
void SessionPage::drawRest(const StoredSession& stored, const SessionGameSummary& game, SlowKnown known)
{
    ImGui::PushID((int)known + 1000);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos({ at.x + px(16), at.y });
    const uint32_t count = game.known[(size_t)known];
    const bool open = disclosure("frames", std::format("{}: {}, {}", slowKnownText(known), slowText(count), lostText(game.knownMs[(size_t)known])), palette().muted);
    if (open) drawFrames(stored, game, [&](const SessionStutter& s) { return s.known == known; });
    ImGui::PopID();
}

template <class Wanted> void SessionPage::drawFrames(const StoredSession& stored, const SessionGameSummary& game, Wanted wanted)
{
    size_t listed = 0, more = 0;
    ImGui::Indent(px(34));
    for (size_t i = 0; i < game.stutters.size(); ++i)
    {
        const SessionStutter& stutter = game.stutters[i];
        if (!wanted(stutter)) continue;
        if (listed == kMostListed) { ++more; continue; }
        ++listed;
        ImGui::PushID((int)i);
        // The link goes first, so that what comes after it lines up in every row.
        const float after = ImGui::GetCursorPosX() + ImGui::CalcTextSize("Open").x + px(16);
        if (canOpen(stored, stutter))
        {
            if (link("Open")) openAt(stored, stutter);
            tooltip("Opens its capture at this frame.");
        }
        else mutedText("–");
        ImGui::SameLine();
        ImGui::SetCursorPosX(after);
        mutedText(clockText(stored.session.seconds(stutter.end)));
        ImGui::SameLine();
        ImGui::SetCursorPosX(after + px(64));
        std::string line = std::format("{:.1f} ms instead of {:.1f}", stutter.ms, stutter.usualMs);
        if (!stutter.detail.empty()) line += " · " + stutter.detail;
        cellText(line);
        ImGui::PopID();
    }
    if (more) mutedText(std::format("And {} more.", formatCount(more)));
    ImGui::Unindent(px(34));
    ImGui::Dummy({ 0, px(6) });
}

void SessionPage::drawCaptures(const StoredSession& stored)
{
    const std::vector<SessionCapture>& captures = stored.session.captures;
    if (captures.empty()) return;
    ImGui::Dummy({ 0, px(4) });
    if (!disclosure("captures", "Captures of this session", palette().text)) return;
    ImGui::Indent(px(18));
    for (size_t i = 0; i < captures.size(); ++i)
    {
        ImGui::PushID((int)i);
        const bool there = !stored.captures[i].empty();
        const std::string name = there ? narrow(stored.captures[i].stem().wstring()) : captures[i].file;
        if (!there) mutedText(name);
        else if (link("Open")) wanted_ = stored.captures[i];
        if (there) ImGui::SameLine(0, px(12)), text(name);
        ImGui::SameLine(0, px(12));
        mutedText(captureText(captures[i], there));
        ImGui::PopID();
    }
    ImGui::Unindent(px(18));
}

// ---- The list ----------------------------------------------------------------

std::optional<fs::path> drawSessions(const SessionLibrary& library, const PlaySession* watching, bool& all, float width)
{
    // The session being watched is already in the library, in case the program dies, but not up to date.
    std::vector<const StoredSession*> sessions;
    for (const auto& stored : library.sessions())
        if (!watching || stored->session.date != watching->date) sessions.push_back(stored.get());
    if (sessions.empty()) return std::nullopt;
    std::optional<fs::path> chosen;
    ImGui::PushFont(fonts().strong, kSubtitleSize);
    text("Sessions");
    ImGui::PopFont();
    explained("The slow frames of each time that you watched for stutters, grouped by cause.");
    if (sessions.size() > kFewSessions)
    {
        ImGui::SameLine();
        const std::string label = all ? "Show the latest" : std::format("Show all {}", sessions.size());
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorStartPos().x + width - ImGui::CalcTextSize(label.c_str()).x));
        if (link(label.c_str())) all = !all;
    }
    const size_t shown = all ? sessions.size() : std::min(sessions.size(), kFewSessions);
    const float line = ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.y * 2, room = std::min<float>((float)shown, 8) + 1;
    if (!beginTable("sessions", 5, 560, ImGuiTableFlags_NoSavedSettings, { width, line * room + px(4) })) return std::nullopt;
    setupColumn("Date", 150, ImGuiTableColumnFlags_NoSort);
    setupColumn("Game", 0, ImGuiTableColumnFlags_NoSort);
    setupColumn("Slow frames", 110, kNumeric | ImGuiTableColumnFlags_NoSort);
    setupColumn("Time lost", 90, kNumeric | ImGuiTableColumnFlags_NoSort);
    setupColumn("Length", 80, kNumeric | ImGuiTableColumnFlags_NoSort);
    tableHeaders();
    for (size_t i = 0; i < shown; ++i)
    {
        const StoredSession& stored = *sessions[i];
        uint32_t slow = 0;
        double lost = 0;
        std::string games;
        for (const SessionGameSummary& game : stored.summary.games) slow += game.slow, lost += game.lostMs, games += (games.empty() ? "" : ", ") + nameOf(game);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (selectableRow((uint32_t)i, false)) chosen = stored.file;
        cellText(sessionDate(stored.session.date));
        ImGui::TableNextColumn();
        cellText(games.empty() ? "–" : games);
        ImGui::TableNextColumn();
        cellNumber(formatCount(slow));
        ImGui::TableNextColumn();
        cellNumber(lostText(lost));
        ImGui::TableNextColumn();
        cellNumber(clockText(stored.summary.seconds));
    }
    endTable();
    return chosen;
}
}
