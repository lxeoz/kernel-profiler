#pragma once
#include "base/unique_handle.h"
#include "gui/frame_pacer.h"
#include "gui/renderer.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

struct ImGuiContext;

namespace kprof::gui
{
struct WindowPlacement
{
    int x = 0, y = 0, width = 0, height = 0;    // not maximized; width 0 = let Windows decide
    bool maximized = false;
};

// Files dropped on the window at a position of its client area, in pixels.
struct FileDrop
{
    std::vector<std::filesystem::path> files;                   // at least one
    size_t ignored = 0;                                         // beyond what is accepted at once
    POINT at{};
};

struct WindowEvents
{
    std::function<void()> draw;                                 // the content, inside a frame
    std::function<void()> afterFrame;                           // outside it: dialogs can be opened here
    std::function<void(const FileDrop&)> filesDropped;
    std::function<void()> woken;                                // after wake(), even if the window is not visible
    std::function<void()> closing;
};

struct WindowOptions
{
    WindowPlacement placement;
    bool offscreen = false;             // never shown: for saving images
    float scale = 0;                    // 0 = the monitor's
    std::string layoutFile;             // UTF-8; empty = do not remember the layout
};

// A window that only draws when needed: on input, after wake() or when redrawIn() expires. The rest
// of the time the thread sleeps. It never draws faster than the monitor, nor while it is not visible.
class Window
{
public:
    static Result<std::unique_ptr<Window>> create(const wchar_t* title, WindowOptions options, WindowEvents events);
    ~Window();

    HWND handle() const { return handle_; }
    Renderer& renderer() { return *renderer_; }
    void show(const WindowPlacement& placement);
    int run();                          // until it is closed
    void close() { PostMessageW(handle_, WM_CLOSE, 0, 0); }

    void wake();                        // from any thread
    void redraw(int frames = 1);        // ImGui needs a few more to settle size changes
    void redrawIn(std::chrono::milliseconds delay);
    // Called while drawing when the layout has just changed: the frame is drawn a few more times before showing
    // it, because ImGui only knows the size of each part after drawing it.
    void settle();
    void skipPicture() { skipPicture_ = true; }     // does not show the frame being drawn: the previous one stays on screen
    // Draws at most once per interval, to leave the PC to the game; zero = at the rate of the monitor.
    void slowDown(std::chrono::milliseconds interval);
    void renderFrame();                 // right now; run() already does it on its own
    void setMouse(std::optional<std::pair<float, float>> position, bool down, int button = 0);  // simulated mouse, offscreen only
    // Flashes the taskbar button until the user looks at this window. Not while a game fills the screen, because that can
    // bring the taskbar over it.
    void callAttention();
    void setScale(float scale);         // 0 = the monitor's; not inside a frame
    WindowPlacement placement() const;

private:
    Window(WindowOptions options, WindowEvents events);
    static LRESULT CALLBACK procedure(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT message, WPARAM w, LPARAM l);
    void onInput();
    void onDrop(WPARAM drop);
    void updateInterval();
    bool unseen() const;
    void drawIfDue();
    void drawInForeignLoop();
    void drawOnce();

    WindowOptions options_;
    WindowEvents events_;
    HWND handle_ = nullptr;
    ImGuiContext* context_ = nullptr;
    std::unique_ptr<Renderer> renderer_;
    float scale_ = 1;
    FramePacer pacer_;
    std::chrono::milliseconds slowInterval_{};
    UniqueHandle frameTimer_;
    int settling_ = 0;                  // times left to draw the frame again before showing it
    bool skipPicture_ = false;
    bool inFrame_ = false;
    std::atomic<bool> wakePosted_ = false;
    std::optional<std::pair<float, float>> mouse_;
    bool mouseDown_ = false;
    int mouseButton_ = 0;
};
}
