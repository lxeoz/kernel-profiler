#pragma once
#include "gui/recorder.h"
#include "gui/sounds.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace kprof::gui
{
// Something that happened while the user may not have been looking. It stays until it is used or dismissed.
struct RecordingNotice
{
    enum class Tone : uint8_t { Done, Warning };
    Tone tone = Tone::Warning;
    std::string text;
    std::string detail;                             // more about it, under the mouse
    std::vector<std::filesystem::path> files;       // captures that it offers to open
    std::filesystem::path session;                  // whose summary it offers, instead of one of its captures
    bool leftBehind = false;                        // offers to end a recording that has no owner

    bool operator==(const RecordingNotice&) const = default;
};

// All the notices, in order of arrival. Repeated ones are kept once. Beyond a handful the oldest are dropped, warnings
// first, because what the user comes back for is a recording that ended.
class Notices
{
public:
    static constexpr size_t kMost = 5;

    void add(RecordingNotice notice);
    void remove(size_t index);
    void opened(const std::filesystem::path& file);     // removes the notice about that capture, unless it also offers something else
    void openedSession(const std::filesystem::path& session);
    void forgetLeftBehind();
    void forgetWarnings();                              // except the ones that offer something to open or to do
    const std::vector<RecordingNotice>& all() const { return all_; }
    size_t leftOut() const { return leftOut_; }         // how many were dropped without the user dismissing them

private:
    std::vector<RecordingNotice> all_;
    size_t leftOut_ = 0;
};

RecordingNotice recordedNotice(const remote::SavedCapture& saved, const std::filesystem::path& file);
RecordingNotice watchedNotice(const remote::WatchSummary& summary, std::vector<std::filesystem::path> files, std::filesystem::path session = {});
RecordingNotice leftBehindNotice();
// Empty if there was nothing to clean up, unless the user `asked` for it.
std::optional<RecordingNotice> recoveredNotice(const remote::Recovered& recovered, const std::filesystem::path& folder, bool asked);

std::optional<Sound> soundOf(const RecorderEvent& event);
std::string formatClock(double seconds);                // 0:42, 1:02:03
}
