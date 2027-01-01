#pragma once
#include "session/document.h"
#include "session/query.h"
#include "session/selection.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct HWND__;

// Contract of a view. Adding one takes a pair of files in gui/views and, in the .cpp:
//
//     const RegisterView registration{ { "my-view", "My view", DockArea::Main, 50 }, makeView<MyView> };
//
// Views do not know each other: they read the shared selection and ask for changes to it.
namespace kprof { class CaptureLibrary; }

namespace kprof::gui
{
enum class DockArea : uint8_t { Main, Side, Bottom };      // where it appears the first time

struct ViewInfo
{
    const char* id;             // for --view; no spaces
    const char* title;          // tab text; unique
    DockArea area;
    int order;                  // left to right within its area and in the menu
    // Set for the views meant for experts: they start closed, in the Advanced list, with this text to say
    // what each one is for.
    const char* advanced = nullptr;
};

// What the program offers besides the capture.
struct AppServices
{
    std::function<void()> wake;                 // draws another frame; from any thread
    bool leaveFilesAlone = false;               // while preparing an image nothing of the user's is written
    std::wstring sourceFolders;                 // where to look for source files; separated by semicolons
    std::function<void(const std::filesystem::path&)> addSourceFolder;     // also saved in the settings
    std::function<NamingOptions()> naming;      // where names of functions come from, according to the settings
    std::function<void(uint32_t frame)> sendToDeveloper;    // opens the dialog that makes a small file about it; index in Graphics::frames
    const CaptureLibrary* captures = nullptr;   // in the user's folder; never null while a view is drawn
    std::filesystem::path compareWith;          // the capture given at startup to compare the open one with
    std::function<void()> shareImage;           // opens the window that makes an image of the result
};

// What a view has at hand while drawing. None of this is kept between frames.
class ViewContext
{
public:
    ViewContext(Document& document, SelectionHistory& selection, const AppServices& services)
        : document_(document), selection_(selection), services_(services) {}

    Document& document() const { return document_; }        // always loaded
    const Trace& trace() const { return document_.trace(); }
    const CpuUsage& usage() const { return document_.usage(); }
    FrameNamer& names() const { return document_.names(); }

    const Selection& selection() const { return selection_.current(); }
    // Applied at the end of the frame. select leaves a step in the history; preview is for
    // dragging, and must be closed with a select on release.
    void select(SelectionChange change) const { selection_.change(std::move(change)); }
    void preview(SelectionChange change) const { selection_.preview(std::move(change)); }

    void animate() { animating = true; }                    // another frame is needed even without input

    const AppServices& services() const { return services_; }
    // Brings a view to the front, opening it if it was closed. id: that of ViewInfo. text: for its find().
    void reveal(const char* id, std::string text = {}) { wantedView = id; wantedText = std::move(text); }
    // Runs once the frame is finished: the only place where a dialog can be opened.
    void afterFrame(std::function<void(HWND__*)> action) { later = std::move(action); }

    // Draws one more frame after a while, for something that depends on the time and does not move until then.
    void drawAgainIn(std::chrono::milliseconds delay) { again = again ? std::min(*again, delay) : delay; }

    bool animating = false;
    std::optional<std::chrono::milliseconds> again;
    std::function<void(HWND__*)> later;
    const char* wantedView = nullptr;
    std::string wantedText;

private:
    Document& document_;
    SelectionHistory& selection_;
    const AppServices& services_;
};

// Lives as long as the document: opening another capture creates all of them again, so it can
// safely keep trace indices and Query results.
class View
{
public:
    virtual ~View() = default;
    // Inside its own window, already open. No long calculations: that is what Query is for.
    virtual void draw(ViewContext& context) = 0;

    // On every frame, even if the view is hidden.
    virtual void poll() {}
    virtual bool settled() const { return true; }           // nothing in progress that will change what is shown
    // Shows what matches the text. Called when the user arrives from a search or from another view.
    virtual void find(const std::string& text) { (void)text; }
};

using ViewFactory = std::unique_ptr<View> (*)();
template <class T> std::unique_ptr<View> makeView() { return std::make_unique<T>(); }

struct RegisteredView
{
    ViewInfo info;
    ViewFactory make;
};
const std::vector<RegisteredView>& registeredViews();       // by area and order
// The views of Ctrl+1 to Ctrl+9: first those open by default. They do not change with what is open.
std::vector<const RegisteredView*> viewsByKey();

struct RegisterView
{
    RegisterView(ViewInfo info, ViewFactory make);
};
}
