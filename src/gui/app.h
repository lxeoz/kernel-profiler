#pragma once
#include "gui/arguments.h"
#include "gui/copy_window.h"
#include "gui/developer_window.h"
#include "gui/export_window.h"
#include "gui/glossary_window.h"
#include "gui/keyboard.h"
#include "gui/notices.h"
#include "gui/quick_open.h"
#include "gui/recorder.h"
#include "gui/report_window.h"
#include "gui/settings.h"
#include "gui/settings_window.h"
#include "gui/share_window.h"
#include "gui/shortcuts_window.h"
#include "gui/slow_frame_keys.h"
#include "gui/session_page.h"
#include "gui/start_page.h"
#include "gui/view.h"
#include "gui/sounds.h"
#include "gui/window.h"
#include "session/symbol_storage.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace kprof::gui
{
struct AppOptions
{
    Startup startup;
    bool offline = false;
    bool offscreen = false;             // for preparing an image: the user's files are left alone
};

// What the window shows and what it responds to. Draws the chrome (the bar at the top, the status bar and the
// notices, in app_chrome.cpp), owns the open document and splits the central area among the views.
class App
{
public:
    explicit App(AppOptions options);
    ~App();

    // The window needs the events of the App to be created, and the App needs the window: attach completes the pair.
    void attach(Window& window);
    WindowEvents events();
    const Settings& settings() const { return settings_; }

    void open(const std::filesystem::path& file);
    void openSession(const std::filesystem::path& session);
    void detach();                      // the window is about to go away
    void drop(const FileDrop& dropped);

    void frame();
    void afterFrame();

    bool settled() const;               // nothing in progress: what is shown is final
    bool failed() const;                // the requested capture could not be opened
    bool recording() const { return recorder_.stage() >= Recorder::Stage::Recording; }
    const Image& shared() const { return share_->image(); }     // the image of the result; empty if there is none
    bool recordingFailed() const { return !lastProblem_.empty(); }

private:
    struct OpenView
    {
        const RegisteredView* type = nullptr;
        std::unique_ptr<View> view;
        bool visible = true;
        bool front = false;                             // its tab was the one on top in the last frame
    };
    enum class Action : uint8_t { None, Open, CloseTrace, Record, StopRecording, SaveNow, TurnOnHotkeys, OpenFolder, ChooseFolder, SaveReport, SaveCopy, EndLeftBehind, Exit };

    std::unique_ptr<Document> load(const std::filesystem::path& file);
    void dropTrace();
    void createViews();
    void reveal(OpenView& view);
    void viewKeys();
    OpenView* currentView();            // the one with the focus, or nullptr
    void toggleAlone(OpenView& view);   // hides the others, or brings them back
    void sortTabs();
    void serve(ViewContext& context);
    void onTraceReady();
    void applyStartup();
    void pollDocuments();
    void pollRecorder();
    void onRecorded(const RecorderEvent& event);
    void tell(RecordingNotice notice);  // about a recording: it stays until it is used or dismissed
    void lookForLeftBehind();           // on another thread
    void doWhatWasAsked();
    void saveSettings();
    void rememberWindow();
    void wake();                        // from any thread
    void updateTitle();

    void addSourceFolder(const std::filesystem::path& folder);

    void drawBar();
    void drawMenus();
    void drawAdvanced();
    float drawRecording();
    void drawPath(float end);
    void drawTab(OpenView& view);
    bool startsOpen(const RegisteredView& type) const;
    void rememberViews();
    std::string liveSummary() const;
    void drawStatus();
    void drawSymbolStatus();
    void drawError();
    void drawEmpty();
    void drawLoading();
    void coverViews(bool calculating);
    void drawFailed();
    void drawViews();
    void buildLayout(unsigned dockspace, float width, float height);
    template <class Body> void centralWindow(Body body);
    bool hasTrace() const { return document_ && document_->stage() == LoadStage::Ready; }

    AppOptions options_;
    SettingsWriter settingsFile_;
    Settings settings_;
    Window* window_ = nullptr;
    std::mutex wakeMutex_;              // for awake_: the threads of the members below may outlive the window
    Window* awake_ = nullptr;
    Recorder recorder_;
    SoundPlayer sounds_;
    Notices notices_;
    SymbolStorage symbolStorage_;
    CaptureLibrary library_;
    StartPage startPage_;
    SessionPage sessions_;
    SettingsWindow settingsWindow_;
    ShortcutsWindow shortcuts_;
    KeyboardFocus keyboard_;
    GlossaryWindow glossary_;

    std::unique_ptr<Document> document_;
    SelectionHistory selection_;
    std::vector<OpenView> views_;
    AppServices services_;
    std::unique_ptr<QuickOpen> quick_ = std::make_unique<QuickOpen>();
    std::unique_ptr<ReportWindow> report_ = std::make_unique<ReportWindow>();
    std::unique_ptr<ExportWindow> export_ = std::make_unique<ExportWindow>();
    std::unique_ptr<CopyWindow> copy_ = std::make_unique<CopyWindow>();
    std::unique_ptr<ShareWindow> share_ = std::make_unique<ShareWindow>();
    std::unique_ptr<DeveloperWindow> developer_ = std::make_unique<DeveloperWindow>();
    std::unique_ptr<SlowFrameKeys> slowFrames_ = std::make_unique<SlowFrameKeys>();
    const RegisteredView* focus_ = nullptr;     // whose tab to bring forward; nullptr = the first one
    std::string lastProblem_;           // of the current recording
    bool openWhenDone_ = false;         // it was stopped from this window; otherwise the user is still in the game
    std::function<void(HWND)> later_;
    bool ready_ = false;                // everything that depends on the trace has been set up
    bool showLostEvents_ = true;
    bool resetLayout_ = false;
    const RegisteredView* current_ = nullptr;           // the last one that had the focus
    const RegisteredView* aloneNext_ = nullptr;         // asked for while the views are being drawn
    std::vector<const RegisteredView*> setAside_;       // hidden so that one view is alone
    std::vector<std::pair<const RegisteredView*, int>> tabOrder_;    // the order before hiding them
    int sortTabsFrames_ = 0;
    // What decides which parts the start page has.
    struct PageShape
    {
        bool shown = false;
        Recorder::Stage stage{};
        remote::Following following{};
        bool spent = false, lost = false, session = false;
        bool operator==(const PageShape&) const = default;
    };
    PageShape pageShape_;
    int focusFrames_ = 0;               // the first layout takes a couple of frames
    std::optional<std::chrono::steady_clock::time_point> coveredUntil_;     // while the views prepare their first results the window stays covered, until this time at most
    int quietFrames_ = 0;               // drawn under the cover with nothing left to calculate
    std::string error_;                 // from the last action; shown until dismissed
    Action action_ = Action::None;      // runs outside the frame
    bool inDialog_ = false;             // a dialog, or anything else done outside the frame, is under way
    std::filesystem::path pendingOpen_, pendingSession_;
    bool changeScale_ = false;
    float menusEnd_ = 0;
    bool rememberViews_ = true;         // false when only one view was asked for at startup
    std::atomic<bool> counters_ = false;
    std::atomic<bool> leftBehind_ = false;              // a recording with no owner was found, and the user has not been told yet
    bool endingLeftBehind_ = false;     // because the user asked for it
    std::jthread countersQuery_, leftBehindQuery_;
    std::vector<std::filesystem::path> watchedFiles_;   // saved by the current recording in memory
};
}
