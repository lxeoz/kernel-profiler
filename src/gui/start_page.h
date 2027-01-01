#pragma once
#include "gui/recorder.h"
#include "gui/settings.h"
#include "gui/widgets.h"
#include "session/capture_library.h"
#include "session/session_library.h"

#include <optional>
#include <string>
#include <string_view>

namespace kprof::gui
{
// What the user asked for in the page. It is done outside the frame.
enum class PageAction : uint8_t { None, Record, Stop, SaveNow, TurnOnHotkeys, OpenDialog, OpenFolder };

struct StartPageContext
{
    Settings& settings;
    const Recorder& recorder;
    CaptureLibrary& library;
    const SessionLibrary& sessions;
    const PlaySession* watching = nullptr;      // the session being watched; null if there is none
    bool counters = false;              // this PC can count hardware events
    float width = 0;

    PageAction action = PageAction::None;
    std::optional<std::filesystem::path> open, openSession;
    bool settingsChanged = false;
};

// The page shown while no capture is open: recording, and the list of captures.
class StartPage
{
public:
    void draw(StartPageContext& context);

private:
    void drawSetup(StartPageContext& context);
    void drawOptions(StartPageContext& context);
    void drawLive(StartPageContext& context);
    void drawCaptures(StartPageContext& context);
    void drawCapture(StartPageContext& context, const CaptureFile& capture, uint32_t row);
    void drawPopups(StartPageContext& context);

    bool allSessions_ = false;
    std::string search_;
    std::vector<uint32_t> found_;       // the files that match the search
    uint64_t foundFor_ = UINT64_MAX;    // version of the list of files, and the search, that found_ is for
    RowOrder order_;                    // of found_
    std::filesystem::path chosen_;      // the one that the menu and its dialogs are about
    char name_[201]{};
    bool openingMenu_ = false, menu_ = false;
    bool goToStop_ = false;             // the options have just been opened to change when the recording stops: scroll to that one
};

// When a recording to a file will stop, in words, shown while the options are closed.
std::string describeEnd(const remote::RecordingSettings& settings);
// Indices of the files whose name or game contains every word, in the order of the list.
std::vector<uint32_t> findCaptures(const std::vector<CaptureFile>& files, std::string_view text);
// Opens Explorer with the file selected, without waiting for it.
void showInFolder(const std::filesystem::path& file);
// FPS and frame times of the last minute of the game being recorded.
// instead: shown in place of the name of the game, before the recording starts or after it ends.
void drawPace(const RecorderStatus& status, float width, std::string_view instead = {});
// "Recording 0:42", "Starting in 5…", so that every place uses the same words.
std::string describeStage(const Recorder& recorder);
}
