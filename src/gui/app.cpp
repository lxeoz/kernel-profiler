#include "gui/app.h"
#include "analysis/diagnosis_text.h"
#include "analysis/moment.h"
#include "analysis/program_choice.h"
#include "base/data_folder.h"
#include "base/text.h"
#include "gui/file_dialog.h"
#include "gui/widgets.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <shellapi.h>
#include <algorithm>
#include <format>

namespace fs = std::filesystem;

namespace kprof::gui
{
namespace
{
constexpr wchar_t kProductName[] = L"Kernel Profiler";
// Often enough for the clock, and rare enough not to disturb what is being measured.
constexpr std::chrono::milliseconds kFrameWhileRecording{ 100 };
// Most captures have their first results well before this. With a long one, each view says what it is calculating.
constexpr std::chrono::milliseconds kLongestCover{ 1000 };
constexpr int kQuietFrames = 3;                 // ImGui needs a few frames to settle the sizes
constexpr size_t kMostWatchedFiles = 50;       // that a notice offers to open; the rest are in the list
constexpr float kSideRatio = 0.28f, kBottomRatio = 0.34f;
constexpr float kTabPadding = 8;
}

App::App(AppOptions options)
    : options_(std::move(options)), settingsFile_(dataFolder() / L"settings.txt"), settings_(options_.offscreen && !options_.startup.record ? Settings{} : Settings::load(settingsFile_.file())),
      recorder_([this] { wake(); }), symbolStorage_([this] { wake(); }), library_(dataFolder() / L"captures.txt", [this] { wake(); }),
      sessions_([this] { wake(); }, options_.offscreen),
      services_{ [this] { wake(); }, options_.offscreen, settings_.sourcePath,
          [this](const fs::path& folder) { addSourceFolder(folder); },
          [this] { return NamingOptions{ .allowDownload = settings_.downloadSymbols && !options_.offline, .symbolPath = settings_.symbolPath }; },
          [this](uint32_t frame) { developer_->open(frame); }, &library_ }
{
    services_.shareImage = [this] { share_->open(); };
}

App::~App() = default;

void App::attach(Window& window)
{
    window_ = &window;
    {
        std::scoped_lock lock(wakeMutex_);
        awake_ = &window;
    }
    recorder_.configure(settings_.capturesFolder(), settings_.recording);
    library_.open(settings_.capturesFolder());
    if (!options_.offscreen)
    {
        // One query after the other, because the second kprof.exe would take the first one for a recording.
        countersQuery_ = std::jthread([this, look = !settings_.readyAtStart] {
            if (look) lookForLeftBehind();
            if (hardwareCountersAvailable()) { counters_ = true; wake(); }
        });
        // With permission from the start, the recorder itself ends a recording left behind, and reports it.
        if (settings_.readyAtStart)
            if (auto connected = recorder_.connect(window.handle()); !connected) error_ = connected.error().message;
    }
    if (!options_.startup.trace.empty()) open(options_.startup.trace);
    if (!options_.startup.session.empty()) sessions_.show(sessionsFolder() / options_.startup.session.filename());
    if (options_.startup.settings) settingsWindow_.open();
    if (options_.startup.shortcuts) shortcuts_.open();
    if (options_.startup.record) action_ = Action::Record;
}

void App::detach()
{
    sessions_.close();
    dropTrace();
    views_.clear();
    std::scoped_lock lock(wakeMutex_);
    awake_ = nullptr;
}

void App::wake()
{
    std::scoped_lock lock(wakeMutex_);
    if (awake_) awake_->wake();
}

WindowEvents App::events()
{
    return { .draw = [this] { frame(); }, .afterFrame = [this] { afterFrame(); }, .filesDropped = [this](const FileDrop& dropped) { drop(dropped); },
        .woken = [this] { pollRecorder(); }, .closing = [this] { rememberWindow(); } };
}

void App::addSourceFolder(const fs::path& folder)
{
    settings_.sourcePath += (settings_.sourcePath.empty() ? L"" : L";") + folder.wstring();
    services_.sourceFolders = settings_.sourcePath;
    if (!options_.offscreen) settingsFile_.save(settings_);
}

// ---- Documents ---------------------------------------------------------------

std::unique_ptr<Document> App::load(const fs::path& file)
{
    DocumentOptions options;
    options.allowDownload = settings_.downloadSymbols && !options_.offline;
    options.symbolPath = settings_.symbolPath;
    options.onChange = [this] { wake(); };
    return std::make_unique<Document>(fs::path(file).make_preferred(), std::move(options));
}

void App::open(const fs::path& file)
{
    dropTrace();
    error_.clear();
    notices_.opened(file);
    document_ = load(file);
    updateTitle();
    window_->redraw(2);
}

void App::openSession(const fs::path& session)
{
    dropTrace();
    notices_.openedSession(session);
    sessions_.show(session);
    window_->redraw(2);
}

void App::dropTrace()
{
    // The views go before the documents, because they hold results that refer to them.
    views_.clear();
    quick_ = std::make_unique<QuickOpen>();
    report_ = std::make_unique<ReportWindow>();
    export_ = std::make_unique<ExportWindow>();
    copy_ = std::make_unique<CopyWindow>();
    share_ = std::make_unique<ShareWindow>();
    developer_ = std::make_unique<DeveloperWindow>();
    slowFrames_ = std::make_unique<SlowFrameKeys>();
    document_.reset();
    selection_ = SelectionHistory();
    setAside_.clear();
    sortTabsFrames_ = 0;
    current_ = nullptr;
    services_.compareWith.clear();
    ready_ = false;
    coveredUntil_.reset();
    showLostEvents_ = true;
    updateTitle();
}

void App::updateTitle()
{
    std::wstring title = document_ ? document_->file().filename().wstring() + L" – " + kProductName : kProductName;
    SetWindowTextW(window_->handle(), title.c_str());
}

void App::createViews()
{
    views_.clear();
    for (const RegisteredView& type : registeredViews()) views_.push_back({ &type, type.make(), startsOpen(type) });
}

void App::reveal(OpenView& view)
{
    view.visible = true;
    focus_ = view.type;
    focusFrames_ = std::max(focusFrames_, 3);
    window_->redraw(2);
}

App::OpenView* App::currentView()
{
    if (!hasTrace()) return nullptr;
    auto view = std::ranges::find_if(views_, [&](const OpenView& v) { return v.visible && v.type == current_; });
    if (view == views_.end()) view = std::ranges::find_if(views_, [](const OpenView& v) { return v.visible && v.front; });
    return view == views_.end() ? nullptr : &*view;
}

void App::toggleAlone(OpenView& view)
{
    if (!setAside_.empty())
    {
        for (OpenView& v : views_) v.visible |= std::ranges::contains(setAside_, v.type);
        setAside_.clear();
        sortTabsFrames_ = 3;
    }
    else
    {
        tabOrder_.clear();
        for (OpenView& v : views_)
        {
            if (const ImGuiWindow* window = v.visible ? ImGui::FindWindowByName(v.type->info.title) : nullptr) tabOrder_.emplace_back(v.type, window->DockOrder);
            if (&v != &view && std::exchange(v.visible, false)) setAside_.push_back(v.type);
        }
    }
    reveal(view);
}

// Restores the order of the tabs: Dear ImGui puts the ones that come back after the one that stayed.
void App::sortTabs()
{
    auto orderOf = [&](const ImGuiTabItem& tab) {
        const auto known = std::ranges::find_if(tabOrder_, [&](const auto& entry) { return tab.Window == ImGui::FindWindowByName(entry.first->info.title); });
        return known == tabOrder_.end() ? INT_MAX : known->second;
    };
    for (const auto& [type, order] : tabOrder_)
    {
        const ImGuiWindow* window = ImGui::FindWindowByName(type->info.title);
        if (!window || !window->DockNode || !window->DockNode->TabBar) continue;
        ImVector<ImGuiTabItem>& tabs = window->DockNode->TabBar->Tabs;
        std::stable_sort(tabs.begin(), tabs.end(), [&](const ImGuiTabItem& a, const ImGuiTabItem& b) { return orderOf(a) < orderOf(b); });
    }
}

void App::viewKeys()
{
    // With a dialog open, they would change the views behind it.
    if (!hasTrace() || !ready_ || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) return;
    constexpr ImGuiInputFlags kGlobal = ImGuiInputFlags_RouteGlobal;
    const std::vector<const RegisteredView*> keys = viewsByKey();
    for (size_t i = 0; i < keys.size(); ++i)
        if (ImGui::Shortcut(ImGuiMod_Ctrl | (ImGuiKey)(ImGuiKey_1 + i), kGlobal))
            if (auto view = std::ranges::find(views_, keys[i], &OpenView::type); view != views_.end()) reveal(*view);
    OpenView* current = currentView();
    if (!current) return;
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_W, kGlobal)) current->visible = false;
    else if (ImGui::Shortcut(ImGuiKey_F11, kGlobal)) toggleAlone(*current);
}

void App::drop(const FileDrop& dropped)
{
    if (dropped.ignored) error_ = std::format("Too many files at once: {} were ignored.", dropped.ignored);
    open(dropped.files[0]);
    if (const size_t others = dropped.files.size() + dropped.ignored - 1)
        error_ = std::format("Only one capture can be open: {} was opened and {} more ignored. To compare two, use \"Compare with…\" in the flame graph.",
            fileName(dropped.files[0]), others);
}

void App::onTraceReady()
{
    ready_ = true;
    const Trace& trace = document_->trace();
    // Starts with only the game selected. The rest of the PC is one click away, on the cross next to its name.
    const ProgramChoice& programs = document_->programs();
    Selection initial{ { trace.start, trace.end } };
    if (trace.piece)
        if (const auto frame = std::ranges::find(trace.graphics.frames, trace.piece->frame, &GameFrame::presentStart); trace.piece->frame && frame != trace.graphics.frames.end())
            initial.frame = (uint32_t)(frame - trace.graphics.frames.begin());
    if (programs.game()) initial.process = programs.game()->process, document_->requestSymbols(programs.game()->process);
    selection_ = SelectionHistory(std::move(initial));
    createViews();
    if (!options_.offscreen)
    {
        settings_.addRecent(document_->file());
        settingsFile_.save(settings_);
        library_.remember(document_->file(), { .game = programs.game() ? trace.processes[programs.game()->process].name : "", .seconds = (double)(trace.end - trace.start) / (double)trace.frequency });
    }
    if (const auto jump = sessions_.takeJump(document_->file(), trace))
    {
        selection_.change(*jump);
        if (const auto view = std::ranges::find(views_, "stutters", [](const OpenView& v) { return std::string_view(v.type->info.id); }); view != views_.end()) reveal(*view);
    }
    applyStartup();
    options_.startup = {};
    focusFrames_ = std::max(focusFrames_, 3);
    coveredUntil_ = std::chrono::steady_clock::now() + kLongestCover;
    quietFrames_ = 0;
}

void App::applyStartup()
{
    const Startup& s = options_.startup;
    const Trace& trace = document_->trace();
    if (!s.view.empty())
    {
        auto wanted = std::ranges::find_if(views_, [&](const OpenView& v) { return s.view == v.type->info.id; });
        if (wanted == views_.end())
        {
            std::string known;
            for (const OpenView& v : views_) known += (known.empty() ? "" : ", ") + std::string(v.type->info.id);
            error_ = "There is no view named \"" + s.view + "\". Available: " + known + ".";
        }
        else if (s.solo)
        {
            for (OpenView& v : views_) v.visible = &v == &*wanted;
            rememberViews_ = false;
        }
        else wanted->visible = true;
        if (wanted != views_.end()) std::rotate(views_.begin(), wanted, wanted + 1);    // the first one gets the focus
    }
    if (!s.process.empty())
    {
        auto& processes = document_->usage().processes;
        auto found = std::ranges::find_if(processes, [&](const ProcessUsage& p) { return matchesProcess(trace.processes[p.process], s.process); });
        if (found == processes.end()) error_ = "No active process matches \"" + s.process + "\".";
        else selection_.change([process = found->process](Selection& v) { v.process = process; });
    }
    if (s.rangeMs)
    {
        auto at = [&](double ms) { return std::min(trace.start + (int64_t)(ms / 1000 * (double)trace.frequency), trace.end); };
        selection_.change([range = TimeRange{ at(s.rangeMs->first), at(s.rangeMs->second) }](Selection& v) { v.range = range; });
    }
    if (s.frame && *s.frame < trace.graphics.frames.size()) selection_.change([frame = *s.frame](Selection& v) { v.frame = frame; });
    if (!s.function.empty()) selection_.change([function = s.function](Selection& v) { v.function = function; });
    services_.compareWith = s.compareWith;
    if (!s.search.empty()) quick_->open(s.search);
    if (s.report) report_->open();
    if (s.exportData) export_->open();
    if (s.copy) copy_->open();
    if (s.developer) developer_->open(s.frame);
    if (selection_.apply() && selection_.current().process) document_->requestSymbols(*selection_.current().process);
    if (s.share)
    {
        // The program asked for counts as chosen in Overview. If it is not there, no other one takes its place.
        const std::optional<uint32_t> process = selection_.current().process;
        if (!s.process.empty() && (!process || !matchesProcess(trace.processes[*process], s.process))) return;
        if (!s.process.empty()) document_->pickProgram(Document::ProgramPick{ *process, mainSwapChain(trace, *process) });
        if (s.onlyGame) share_->nameOnlyTheGame();
        share_->open();
    }
}

void App::pollDocuments()
{
    if (document_)
    {
        document_->poll();
        if (hasTrace() && !ready_) onTraceReady();
        // A recent file that no longer exists only clutters the list.
        std::error_code ignored;
        if (document_->stage() == LoadStage::Failed && !fs::exists(document_->file(), ignored)) settings_.removeRecent(document_->file());
    }
}

void App::pollRecorder()
{
    using enum RecorderEvent::Kind;
    for (const RecorderEvent& event : recorder_.takeEvents())
    {
        if (const auto sound = soundOf(event); sound && settings_.sounds && !options_.offscreen) sounds_.play(*sound);
        sessions_.handle(event, settings_.recording);
        switch (event.kind)
        {
        case Started:
            lastProblem_.clear();
            watchedFiles_.clear();
            notices_.forgetLeftBehind();        // the start of this recording has ended it
            openWhenDone_ = false;
            break;
        case Watched:
            tell(watchedNotice(event.watched, std::exchange(watchedFiles_, {}), sessions_.worthSeeing()));
            break;
        case Recovered:
            notices_.forgetLeftBehind();
            if (auto notice = recoveredNotice(event.recovered, event.file, std::exchange(endingLeftBehind_, false))) tell(std::move(*notice));
            if (event.recovered.captures) library_.open(settings_.capturesFolder());
            break;
        case Saved:
            onRecorded(event);
            break;
        case Problem:
        case Lost:
            lastProblem_ = event.text;
            tell({ .text = event.text });
            endingLeftBehind_ = false;
            if (event.kind == Lost && !options_.offscreen) leftBehindQuery_ = std::jthread([this] { lookForLeftBehind(); });
            break;
        case Marked:
        case Ending:
        case Played:
        case Slow:
            break;
        case Stopped:
            // The recorder died without sending its summary.
            if (const auto saved = (uint32_t)watchedFiles_.size()) tell(watchedNotice({ .saved = saved }, std::exchange(watchedFiles_, {}), sessions_.worthSeeing()));
            break;
        }
    }
    if (leftBehind_.exchange(false) && !recorder_.status().ready) tell(leftBehindNotice());
    // If this window is in front nobody is playing, and a slow refresh would be noticed.
    const bool calm = recorder_.stage() == Recorder::Stage::Idle || GetForegroundWindow() == window_->handle();
    window_->slowDown(calm ? std::chrono::milliseconds(0) : kFrameWhileRecording);
    // Its captures may have been deleted or renamed.
    if (library_.poll()) sessions_.setCaptures(settings_.capturesFolder());
    sessions_.poll(recorder_.stage() != Recorder::Stage::Idle, services_.naming());
    for (std::string problem : { library_.takeError(), sessions_.takeError() })
        if (!problem.empty()) error_ = std::move(problem);
}

void App::onRecorded(const RecorderEvent& event)
{
    const bool memory = recorder_.status().memory;
    library_.remember(event.file, { .game = event.saved.game, .seconds = event.saved.seconds, .slowMs = event.saved.slowMs });
    // Opening a capture takes seconds of CPU time, so not while the user is playing.
    const bool openNow = openWhenDone_ || (!memory && GetForegroundWindow() == window_->handle());
    if (openNow) pendingOpen_ = event.file;
    if (memory)
    {
        // A single notice offers all of them when the recording ends.
        if (watchedFiles_.size() == kMostWatchedFiles) watchedFiles_.erase(watchedFiles_.begin());
        watchedFiles_.push_back(event.file);
        if (!event.saved.warning.empty()) tell({ .text = event.saved.warning });
        return;
    }
    RecordingNotice notice = recordedNotice(event.saved, event.file);
    if (openNow && notice.tone == RecordingNotice::Tone::Done) return;
    if (openNow) notice.files.clear();          // it is being opened already
    tell(std::move(notice));
}

void App::tell(RecordingNotice notice)
{
    notices_.add(std::move(notice));
    window_->callAttention();
}

void App::lookForLeftBehind()
{
    if (!recordingLeftBehind()) return;
    leftBehind_ = true;
    wake();
}

void App::saveSettings()
{
    recorder_.configure(settings_.capturesFolder(), settings_.recording);
    if (!options_.offscreen) settingsFile_.save(settings_);
}

bool App::settled() const
{
    const Recorder::Stage recording = recorder_.stage();
    if (recording != Recorder::Stage::Idle && recording != Recorder::Stage::Recording) return false;
    if (coveredUntil_ || action_ != Action::None || !pendingOpen_.empty() || !library_.settled() || !sessions_.settled() || !symbolStorage_.settled()) return false;
    if (later_ || std::ranges::any_of(views_, [](const OpenView& v) { return !v.view->settled(); })) return false;
    return quick_->settled() && report_->settled() && export_->settled() && copy_->settled() && developer_->settled() && share_->settled() && slowFrames_->settled() && (!document_ || document_->settled());
}

bool App::failed() const { return document_ && document_->stage() == LoadStage::Failed; }

void App::rememberWindow()
{
    if (options_.offscreen) return;
    settings_.window = window_->placement();
    settingsFile_.save(settings_);
}

// ---- Frame -------------------------------------------------------------------

void App::frame()
{
    keyboard_.beginFrame();
    pollDocuments();
    pollRecorder();
    for (OpenView& v : views_)
        v.view->poll();

    // These shortcuts take priority over the views, but not over a text box being edited.
    constexpr ImGuiInputFlags kGlobal = ImGuiInputFlags_RouteGlobal;
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, kGlobal)) action_ = Action::Open;
    if (ImGui::Shortcut(ImGuiMod_Alt | ImGuiKey_LeftArrow, kGlobal) || ImGui::IsMouseClicked(3)) selection_.back();
    if (ImGui::Shortcut(ImGuiMod_Alt | ImGuiKey_RightArrow, kGlobal) || ImGui::IsMouseClicked(4)) selection_.forward();

    if (hasTrace() && ready_ && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_P, kGlobal)) quick_->open();
    if (ImGui::Shortcut(ImGuiKey_F1, kGlobal)) shortcuts_.open();
    viewKeys();

    drawBar();
    drawStatus();
    drawError();
    if (!document_)
    {
        // Each step of a recording changes the parts of the page. The new layout is only shown once it has settled.
        const RecorderStatus status = recorder_.status();
        const PageShape shape{ true, recorder_.stage(), status.live.following, status.live.spent, status.live.lost > 0, sessions_.isOpen() };
        if (std::exchange(pageShape_, shape) != shape) window_->settle();
        drawEmpty();
        // A capture is about to be opened: without this, the start page would flash for one frame.
        if (!pendingOpen_.empty()) window_->skipPicture();
    }
    else if (document_->stage() == LoadStage::Loading) drawLoading();
    else if (document_->stage() == LoadStage::Failed) drawFailed();
    else
    {
        const bool calculating = document_->calculating();
        drawViews();
        coverViews(calculating);
        if (auto destination = quick_->draw(*document_, selection_))
            for (OpenView& v : views_)
                if (std::string_view(destination->view) == v.type->info.id)
                {
                    if (!destination->find.empty()) v.view->find(destination->find);
                    reveal(v);
                }
    }

    if (hasTrace() && !focusFrames_)        // giving the focus to a view would close the dialogs
    {
        report_->draw(*document_);
        if (report_->wantsFile()) action_ = Action::SaveReport;
        export_->draw(*document_);
        if (export_->wantsFile()) later_ = [this](HWND window) { if (document_) export_->askWhere(window, document_->file()); };
        copy_->draw(*document_, services_.naming());
        if (copy_->wantsFile()) action_ = Action::SaveCopy;
        share_->draw(*document_, window_->renderer());
        if (share_->wantsToAct() && !options_.offscreen) later_ = [this](HWND window) { if (document_) share_->act(window, document_->file()); };
        developer_->draw(*document_, services_.naming());
        if (developer_->wantsFile()) later_ = [this](HWND window) { if (document_) developer_->askWhere(window, document_->file()); };
    }
    if (!focusFrames_ && (!document_ || ready_ || failed()))        // for the same reason, not while a capture loads
    {
        std::vector<std::string> titles;
        for (const RegisteredView* type : viewsByKey()) titles.push_back(type->info.title);
        shortcuts_.draw(titles, settings_.recording);
        glossary_.draw();
    }
    const SettingsWindow::Changes changes = settingsWindow_.draw(settings_, recorder_.status(), recorder_.stage() != Recorder::Stage::Idle, symbolStorage_);
    if (changes.any)
    {
        saveSettings();
        library_.open(settings_.capturesFolder());
    }
    changeScale_ |= changes.scale;
    if (changes.chooseFolder) action_ = Action::ChooseFolder;

    if (document_) pageShape_ = {};

    // The changes that the views asked for are applied together, when no view is reading the selection any more.
    std::optional<uint32_t> before = selection_.current().process;
    if (selection_.apply())
    {
        window_->redraw(2);
        if (hasTrace() && selection_.current().process && selection_.current().process != before) document_->requestSymbols(*selection_.current().process);
    }
    keyboard_.endFrame();
}

void App::afterFrame()
{
    // The window keeps drawing while a system dialog is open. Nothing else may start until it closes, or
    // the answer could be about a capture that is no longer open.
    if (inDialog_) return;
    if (share_->render(window_->renderer())) window_->redraw(2);
    inDialog_ = true;
    doWhatWasAsked();
    inDialog_ = false;
    if (action_ != Action::None || !pendingOpen_.empty() || later_) window_->redraw(2);
}

void App::doWhatWasAsked()
{
    if (!pendingOpen_.empty())
    {
        open(std::exchange(pendingOpen_, {}));
    }
    if (!pendingSession_.empty()) openSession(std::exchange(pendingSession_, {}));
    if (later_)
    {
        std::exchange(later_, {})(window_->handle());
        window_->redraw(2);
    }
    if (std::exchange(changeScale_, false)) window_->setScale(settings_.scale);

    switch (std::exchange(action_, Action::None))
    {
    case Action::Open:
        if (auto file = askForTrace(window_->handle(), L"Open capture")) open(*file);
        break;
    case Action::CloseTrace: dropTrace(); break;
    case Action::Record:
        error_.clear();
        notices_.forgetWarnings();
        if (auto started = recorder_.start(window_->handle()); !started) error_ = started.error().message;
        break;
    case Action::StopRecording:
        recorder_.stop();
        openWhenDone_ = true;
        break;
    case Action::SaveNow: recorder_.saveNow(); break;
    case Action::TurnOnHotkeys:
        error_.clear();
        notices_.forgetWarnings();
        if (auto connected = recorder_.connect(window_->handle()); !connected) error_ = connected.error().message;
        break;
    case Action::EndLeftBehind:
        endingLeftBehind_ = true;
        if (auto asked = recorder_.endLeftBehind(window_->handle()); !asked) error_ = asked.error().message, endingLeftBehind_ = false;
        break;
    case Action::OpenFolder:
    {
        const fs::path folder = settings_.capturesFolder();
        std::error_code ignored;
        fs::create_directories(folder, ignored);
        ShellExecuteW(window_->handle(), L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case Action::ChooseFolder:
        if (auto folder = askForFolder(window_->handle(), L"Folder for the captures", settings_.capturesFolder()))
        {
            settings_.captures = std::move(*folder);
            saveSettings();
            library_.open(settings_.capturesFolder());
        }
        break;
    case Action::SaveReport:
    {
        constexpr FileType kPages[] = { { L"Page", L"*.html" } };
        const std::wstring name = document_->file().stem().wstring() + L".html";
        if (auto file = askWhereToSave(window_->handle(), L"Save report", kPages, name.c_str(), L"html")) report_->save(*file);
        break;
    }
    case Action::SaveCopy:
    {
        constexpr FileType kCaptures[] = { { L"ETW captures (*.etl)", L"*.etl" } };
        const std::wstring name = document_->file().stem().wstring() + L"-names.etl";
        if (auto file = askWhereToSave(window_->handle(), L"Save a copy with names", kCaptures, name.c_str(), L"etl")) copy_->save(*file);
        break;
    }
    case Action::Exit: window_->close(); return;
    case Action::None: return;
    }
    window_->redraw(2);
}

// ---- Central area --------------------------------------------------------------

template <class Body> void App::centralWindow(Body body)
{
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    if (ImGui::Begin("##center", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove)) body();
    ImGui::End();
    ImGui::PopStyleVar();
}

void App::drawEmpty()
{
    centralWindow([&] {
        const float space = ImGui::GetContentRegionAvail().x, width = std::min(px(1040), space);
        // ImGui takes zero as the default indentation.
        const float margin = std::max((space - width) / 2, 1.0f);
        ImGui::SetCursorPosY(px(20));
        ImGui::Indent(margin);
        if (sessions_.isOpen())
        {
            if (auto file = sessions_.draw(width)) pendingOpen_ = std::move(*file);
            ImGui::Unindent(margin);
            return;
        }
        StartPageContext page{ .settings = settings_, .recorder = recorder_, .library = library_, .sessions = sessions_.library(), .watching = sessions_.watching(), .counters = counters_, .width = width };
        startPage_.draw(page);
        ImGui::Unindent(margin);

        if (page.openSession) sessions_.show(*page.openSession);

        if (page.settingsChanged) saveSettings();
        if (page.open) pendingOpen_ = std::move(*page.open);
        switch (page.action)
        {
        case PageAction::Record: action_ = Action::Record; break;
        case PageAction::Stop: action_ = Action::StopRecording; break;
        case PageAction::SaveNow: action_ = Action::SaveNow; break;
        case PageAction::TurnOnHotkeys: action_ = Action::TurnOnHotkeys; break;
        case PageAction::OpenDialog: action_ = Action::Open; break;
        case PageAction::OpenFolder: action_ = Action::OpenFolder; break;
        case PageAction::None: break;
        }
    });
}

void App::drawLoading()
{
    centralWindow([&] {
        const float width = std::min(px(420), ImGui::GetContentRegionAvail().x), x = (ImGui::GetWindowWidth() - width) / 2;
        const double done = document_->progress();
        ImGui::SetCursorPos({ x, ImGui::GetWindowHeight() / 2 - px(50) });
        ImGui::BeginGroup();
        ImGui::PushFont(fonts().strong, kSubtitleSize);
        text("Loading " + shortened(fileName(document_->file()), 40));
        ImGui::PopFont();
        ImGui::ProgressBar(done >= 0 ? (float)done : 0, { width, px(6) }, "");
        mutedText(done >= 0 ? std::format("{:.0f}%", done * 100) : "Preparing…");
        ImGui::SameLine(width - ImGui::CalcTextSize("Cancel").x - ImGui::GetStyle().FramePadding.x * 2);
        if (ImGui::Button("Cancel")) action_ = Action::CloseTrace;
        ImGui::EndGroup();
    });
}

// The loading page stays over the views until they have something to show. Without it, in a few tenths of a
// second they would be empty, then say that they are calculating, and then move everything to make room.
// calculating: taken before drawing the views, because a result that arrives meanwhile is drawn in the next frame.
void App::coverViews(bool calculating)
{
    if (!coveredUntil_) return;
    quietFrames_ = calculating || document_->calculating() || focusFrames_ > 0 ? 0 : quietFrames_ + 1;
    if (quietFrames_ >= kQuietFrames || std::chrono::steady_clock::now() >= *coveredUntil_)
    {
        coveredUntil_.reset();
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 from = viewport->WorkPos, size = viewport->WorkSize;
    ImDrawList* list = ImGui::GetForegroundDrawList();
    list->AddRectFilled(from, { from.x + size.x, from.y + size.y }, palette().surface);
    const float width = std::min(px(420), size.x - px(32));
    const ImVec2 at{ std::floor(from.x + (size.x - width) / 2), std::floor(from.y + size.y / 2 - px(50)) };
    ImGui::PushFont(fonts().strong, kSubtitleSize);
    list->AddText(at, palette().text, ("Loading " + shortened(fileName(document_->file()), 40)).c_str());
    const float bar = at.y + ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
    ImGui::PopFont();
    list->AddRectFilled({ at.x, bar }, { at.x + width, bar + px(6) }, ImGui::GetColorU32(ImGuiCol_PlotHistogram), ImGui::GetStyle().FrameRounding);
    list->AddText({ at.x, bar + px(6) + ImGui::GetStyle().ItemSpacing.y }, palette().muted, "100%");
    window_->redraw(2);
}

void App::drawFailed()
{
    centralWindow([&] {
        const float width = std::min(px(560), ImGui::GetContentRegionAvail().x), x = (ImGui::GetWindowWidth() - width) / 2;
        ImGui::SetCursorPos({ x, ImGui::GetWindowHeight() / 2 - px(70) });
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(x + width);
        ImGui::PushFont(fonts().strong, kSubtitleSize);
        text("Could not open " + fileName(document_->file()));
        ImGui::PopFont();
        coloredText(palette().critical, document_->error());
        ImGui::PopTextWrapPos();
        ImGui::Dummy({ 0, px(6) });
        if (primaryButton("Open another…")) action_ = Action::Open;
        ImGui::SameLine();
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { px(14), px(8) });
        if (ImGui::Button("Retry")) pendingOpen_ = document_->file();
        ImGui::SameLine();
        if (ImGui::Button("Start page")) action_ = Action::CloseTrace;
        ImGui::PopStyleVar();
        ImGui::EndGroup();
    });
}

void App::buildLayout(unsigned dockspace, float width, float height)
{
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, { std::max(width, 1.0f), std::max(height, 1.0f) });
    auto has = [&](DockArea area) { return std::ranges::any_of(views_, [&](const OpenView& v) { return v.type->info.area == area; }); };
    ImGuiID main = dockspace, side = 0, bottom = 0;
    // The sides only take their room from the center when a view of the center is visible. Otherwise everything goes there.
    if (std::ranges::any_of(views_, [](const OpenView& v) { return v.visible && v.type->info.area == DockArea::Main; }))
    {
        if (has(DockArea::Side)) side = ImGui::DockBuilderSplitNode(main, ImGuiDir_Right, kSideRatio, nullptr, &main);
        if (has(DockArea::Bottom)) bottom = ImGui::DockBuilderSplitNode(main, ImGuiDir_Down, kBottomRatio, nullptr, &main);
    }
    // In the order of registeredViews(), because views_ may start with the one given with --view.
    for (const RegisteredView& type : registeredViews())
    {
        ImGuiID node = type.info.area == DockArea::Side && side ? side : type.info.area == DockArea::Bottom && bottom ? bottom : main;
        ImGui::DockBuilderDockWindow(type.info.title, node);
    }
    ImGui::DockBuilderFinish(dockspace);
    focusFrames_ = std::max(focusFrames_, 3);
}

void App::drawViews()
{
    const Trace& trace = document_->trace();
    if (const std::string missing = missingDataText(trace).empty() ? pieceText(trace) : missingDataText(trace); showLostEvents_ && !missing.empty())
    {
        const float height = ImGui::GetFrameHeight() + px(12);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
        if (ImGui::BeginViewportSideBar("##lost", ImGui::GetMainViewport(), ImGuiDir_Up, height, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking))
            showLostEvents_ = !warningBanner("notice", missing, true);
        ImGui::End();
        ImGui::PopStyleVar(2);
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImGuiID dockspace = ImGui::GetID("views");
    if (resetLayout_ || !ImGui::DockBuilderGetNode(dockspace)) buildLayout(dockspace, viewport->WorkSize.x, viewport->WorkSize.y);
    resetLayout_ = false;
    // Aligns the name of the first tab with the contents below.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { px(kTabPadding), px(7) });
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_Border, palette().chrome);
    ImGui::DockSpaceOverViewport(dockspace, viewport);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    if (sortTabsFrames_ > 0) --sortTabsFrames_, sortTabs();

    // A view that is not in the saved layout joins the others of its area, wherever the user left them, or
    // the ones in the center if there are none.
    const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockspace);
    auto placeFor = [&](const OpenView& added) -> ImGuiID
    {
        for (const OpenView& v : views_)
        {
            if (&v == &added || v.type->info.area != added.type->info.area) continue;
            const ImGuiWindowSettings* saved = ImGui::FindWindowSettingsByID(ImHashStr(v.type->info.title));
            if (saved && saved->DockId && ImGui::DockBuilderGetNode(saved->DockId)) return saved->DockId;
        }
        return central ? central->ID : 0;
    };
    ViewContext context(*document_, selection_, services_);
    slowFrames_->update(context);
    bool any = false;
    for (OpenView& v : views_)
    {
        if (!v.visible) continue;
        any = true;
        if (!ImGui::FindWindowByName(v.type->info.title))
            if (const ImGuiID place = placeFor(v)) ImGui::SetNextWindowDockID(place, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({ px(720), px(480) }, ImGuiCond_FirstUseEver);
        // Without the close button of ImGui, which would push the name of the tab off center. drawTab draws one.
        ImGui::PushStyleColor(ImGuiCol_Text, v.front ? palette().text : palette().muted);
        v.front = ImGui::Begin(v.type->info.title, nullptr, ImGuiWindowFlags_NoCollapse);
        ImGui::PopStyleColor();
        drawTab(v);
        if (v.front && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) current_ = v.type;
        if (v.front) v.view->draw(context);
        ImGui::End();
    }
    if (const RegisteredView* type = std::exchange(aloneNext_, nullptr))
        if (auto view = std::ranges::find(views_, type, &OpenView::type); view != views_.end()) toggleAlone(*view);
    // Brings the first visible view to the front; otherwise it would be the last one created. Not while the
    // search box is open, because it closes when it loses the focus.
    if (focusFrames_ > 0 && any && !quick_->isOpen())
    {
        --focusFrames_;
        ImGui::SetWindowFocus((focus_ ? focus_ : std::ranges::find(views_, true, &OpenView::visible)->type)->info.title);
        if (!focusFrames_) focus_ = nullptr;
        window_->redraw(2);
    }
    rememberViews();
    if (!any) centralWindow([] { emptyState("No views open", "Choose the ones you want in the View menu."); });

    serve(context);
}

// The line over the selected tab, and the ways to close a tab. Call it right after the Begin of the view.
void App::drawTab(OpenView& v)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Middle)) v.visible = false;
    if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ImGui::OpenPopup("tab");
    // A tab that is pressed is being moved, and ImGui does not report it as hovered.
    const ImGuiWindow* under = ImGui::GetCurrentContext()->HoveredWindow;
    const bool alone = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && under && under->RootWindowDockTree == window->RootWindowDockTree
        && ImGui::IsMouseHoveringRect(window->DC.DockTabItemRect.Min, window->DC.DockTabItemRect.Max, false);
    if (ImGui::BeginPopup("tab"))
    {
        if (ImGui::MenuItem(setAside_.empty() ? "Only this view" : "All the views again", "F11")) aloneNext_ = v.type;
        if (ImGui::MenuItem("Close", "Ctrl+W")) v.visible = false;
        ImGui::EndPopup();
    }
    if (alone) aloneNext_ = v.type;
    if (!v.front || !window->DockIsActive || !window->DockNode || !window->DockNode->HostWindow) return;
    const ImRect tab = window->DC.DockTabItemRect;
    ImDrawList* list = window->DockNode->HostWindow->DrawList;
    const float inset = px(kTabPadding);
    list->PushClipRect(tab.Min, tab.Max, false);
    list->AddRectFilled({ tab.Min.x + inset, tab.Min.y }, { tab.Max.x - inset, tab.Min.y + px(2) }, palette().accent);
    list->PopClipRect();
}

// Does what the views asked for while drawing.
void App::serve(ViewContext& context)
{
    if (context.animating) window_->redraw(2);
    if (context.again) window_->redrawIn(*context.again);
    if (context.later) later_ = std::move(context.later);
    if (context.wantedView)
        for (OpenView& v : views_)
            if (std::string_view(context.wantedView) == v.type->info.id)
            {
                if (!context.wantedText.empty()) v.view->find(context.wantedText);
                reveal(v);
            }
}
}
