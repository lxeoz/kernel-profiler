#pragma once
#include "analysis/profile_diff.h"
#include "gui/views/flame_canvas.h"
#include "session/other_capture.h"

// The flame graph that compares the open capture with another one: choosing it, loading it, and drawing
// the differences.
namespace kprof::gui
{
class FlameComparison
{
public:
    void poll();                                // on every frame
    void update(ViewContext& context);          // before the other calls, when the view is drawn
    bool settled() const;
    bool ready() const { return other_ && diff_.value() && diff_.value()->other == otherId_; }      // there is something to draw instead of the usual graph

    void drawChooser(ViewContext& context);     // the button to choose the other capture
    void drawProgress(ViewContext& context);    // a line, while the other capture loads or if it failed
    void draw(ViewContext& context, std::string& search);       // the whole view

private:
    using Profile = std::shared_ptr<const StackProfile>;
    struct Key
    {
        Scope scope;
        DiffUnit unit = DiffUnit::PerFrame;
        bool swapped = false;
        uint64_t mine = 0, other = 0;           // which profiles were compared
        bool operator==(const Key&) const = default;
    };
    struct Data
    {
        Scope scope;
        uint64_t other = 0;
        ProfileDiff diff;
        std::string whyShare;                   // why it compares shares, if time per frame was asked for
        std::vector<uint64_t> path;             // by node
        std::vector<std::string> labels;        // by function
        std::vector<CodeKind> kinds;            // same
        std::vector<uint32_t> changed[2];       // indices into functions: by own time, and by time including what they call
        std::vector<Notice> notices;
    };
    static Data compare(const Trace& trace, Key key, Profile mine, Profile other, std::stop_token stop);
    static std::vector<uint64_t> pathsOf(const ProfileDiff& diff);

    void start(ViewContext& context, const std::filesystem::path& file);
    void stop();
    void drawChoices(ViewContext& context);
    void drawControls(ViewContext& context, const Data& data, std::string& search);
    void drawSummary(ViewContext& context, const Data& data);
    bool drawSides(ViewContext& context);
    float drawLegend() const;
    void drawGraph(ViewContext& context, const Data& data, const std::string& search);
    void drawList(ViewContext& context, const Data& data);
    void describeCell(const Data& data, const FlameCell& cell) const;
    FlameContent content(const Data& data) const;
    FlameLook look(const Data& data) const;
    std::string openName(const ViewContext& context) const;
    std::vector<Notice> notices(const Data& data) const;

    std::unique_ptr<OtherCapture> other_;
    uint64_t otherId_ = 0;                      // changes each time another capture is chosen
    std::filesystem::path wanted_;              // chosen in the dialog, outside the frame
    Query<int, Profile> mine_;                  // the profile of the open capture
    Query<Key, Data> diff_;
    bool started_ = false;                      // the capture given at startup has been taken into account
    std::optional<std::string> game_;           // of the open capture; an empty text = none
    DiffUnit unit_ = DiffUnit::PerFrame;
    bool swapped_ = false;
    bool withCalls_ = true;                     // the list includes the time of what each function calls
    bool listOnly_ = false;                     // what to show when the graph and the list do not both fit

    float legendWidth_ = 0, sidesWidth_ = 0;

    FlameCanvas canvas_;
    ScopeHeader header_;
    std::optional<Notice> outcome_;             // of the last request
};
}
