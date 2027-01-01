#include "gui/window.h"
#include "gui/icon.h"
#include "gui/theme.h"

#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <imgui.h>
#include <imgui_impl_win32.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace kprof::gui
{
namespace
{
constexpr wchar_t kClass[] = L"KernelProfilerWindow";
constexpr UINT kWake = WM_APP + 1;
constexpr UINT_PTR kDelayedTimer = 1, kHoverTimer = 2, kRetryTimer = 3, kPaceTimer = 4;
constexpr UINT kUnseenCheck = 1000;     // ms; how often a hidden window checks whether it is visible again
constexpr UINT kHoverDelay = 250;       // ms; slightly longer than ImGui takes to show a tooltip
constexpr UINT kRetryDelay = 1000;
constexpr int kSettleFrames = 3;
constexpr int kSettlePasses = 3;            // one for each level of nesting: a part inside another inside the page
constexpr DWORD kMinHertz = 20, kDefaultHertz = 60;
constexpr UINT kMaxDropped = 200, kMaxPath = 32'767;

SIZE clientSize(HWND window)
{
    RECT rect{};
    GetClientRect(window, &rect);
    return { rect.right, rect.bottom };
}

bool isInput(UINT message)
{
    return (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) || (message >= WM_KEYFIRST && message <= WM_KEYLAST)
        || message == WM_MOUSELEAVE || message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_INPUTLANGCHANGE;
}

// ValidateRect has no effect on a minimized window, and WM_PAINT would be sent forever.
void acceptPaint(HWND window)
{
    PAINTSTRUCT paint;
    BeginPaint(window, &paint);
    EndPaint(window, &paint);
}

bool cloaked(HWND window)
{
    DWORD value = 0;
    return SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &value, sizeof(value))) && value;
}

bool isAbove(HWND window, HWND other)
{
    int steps = 0;      // limited, because the order can change during the walk
    for (HWND above = GetWindow(other, GW_HWNDPREV); above && steps < 1000; above = GetWindow(above, GW_HWNDPREV), ++steps)
        if (above == window) return true;
    return false;
}

// Whether it is behind a window that fills the screen, such as a game. It has to be worked out because
// Present does not report it with this kind of swap chain.
bool behindForeground(HWND window)
{
    HWND front = GetForegroundWindow();
    if (!front || front == window || (GetWindowLongPtrW(front, GWL_EXSTYLE) & (WS_EX_LAYERED | WS_EX_TRANSPARENT))) return false;
    RECT ours{}, theirs{}, both{};
    if (IsIconic(front) || !GetWindowRect(window, &ours) || !GetWindowRect(front, &theirs)) return false;
    return IntersectRect(&both, &ours, &theirs) && EqualRect(&both, &ours) && !cloaked(front) && isAbove(front, window);
}
}

Window::Window(WindowOptions options, WindowEvents events) : options_(std::move(options)), events_(std::move(events))
{
}

Result<std::unique_ptr<Window>> Window::create(const wchar_t* title, WindowOptions options, WindowEvents events)
{
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW info{ sizeof(info) };
    info.lpfnWndProc = procedure;
    info.hInstance = instance;
    info.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    info.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_KPROF));
    if (!info.hIcon)
        info.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    info.lpszClassName = kClass;
    RegisterClassExW(&info);

    std::unique_ptr<Window> window(new Window(std::move(options), std::move(events)));
    const WindowPlacement& p = window->options_.placement;
    const bool offscreen = window->options_.offscreen;
    HWND handle = offscreen
        ? CreateWindowExW(WS_EX_TOOLWINDOW, kClass, title, WS_POPUP, 0, 0, p.width, p.height, nullptr, nullptr, instance, window.get())
        : CreateWindowExW(WS_EX_ACCEPTFILES, kClass, title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            nullptr, nullptr, instance, window.get());
    if (!handle) return fail("Could not create the window: " + describeWin32(GetLastError()));
    BOOL dark = TRUE;
    DwmSetWindowAttribute(handle, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

    window->context_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    io.ConfigInputTextCursorBlink = false;      // blinking would force constant drawing
    io.ConfigDockingWithShift = false;
    io.IniFilename = window->options_.layoutFile.empty() ? nullptr : window->options_.layoutFile.c_str();
    ImGui_ImplWin32_Init(handle);
    loadFonts();
    window->scale_ = window->options_.scale > 0 ? window->options_.scale : (float)GetDpiForWindow(handle) / USER_DEFAULT_SCREEN_DPI;
    applyTheme(window->scale_);

    SIZE size = offscreen ? SIZE{ p.width, p.height } : clientSize(handle);
    auto renderer = Renderer::create(handle, (uint32_t)size.cx, (uint32_t)size.cy, offscreen);
    if (!renderer) return std::unexpected(renderer.error());
    window->renderer_ = std::move(*renderer);
    window->frameTimer_ = UniqueHandle(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS));
    window->updateInterval();
    return window;
}

Window::~Window()
{
    renderer_.reset();
    if (context_)
    {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext(std::exchange(context_, nullptr));     // destroying the window still sends messages, so context_ has to be null already
    }
    if (handle_) DestroyWindow(handle_);
}

void Window::show(const WindowPlacement& placement)
{
    if (placement.width > 0)
    {
        WINDOWPLACEMENT p{ sizeof(p) };
        p.showCmd = SW_HIDE;
        p.rcNormalPosition = { placement.x, placement.y, placement.x + placement.width, placement.y + placement.height };
        // SetWindowPlacement moves the window back into view if its monitor is gone.
        SetWindowPlacement(handle_, &p);
    }
    renderFrame();      // drawn before showing the window, to avoid a white flash
    ShowWindow(handle_, placement.maximized ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
    redraw(kSettleFrames);
}

WindowPlacement Window::placement() const
{
    WINDOWPLACEMENT p{ sizeof(p) };
    GetWindowPlacement(handle_, &p);
    const RECT& r = p.rcNormalPosition;
    return { r.left, r.top, r.right - r.left, r.bottom - r.top, p.showCmd == SW_SHOWMAXIMIZED };
}

int Window::run()
{
    for (;;)
    {
        for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);)
        {
            if (message.message == WM_QUIT) return (int)message.wParam;
            // In this loop the pacer decides when to draw; the message only has to be removed.
            if (message.message == WM_PAINT && message.hwnd == handle_)
            {
                acceptPaint(handle_);
                pacer_.request(1);
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        drawIfDue();

        const auto left = pacer_.remaining(FramePacer::Clock::now());
        if (left && *left == FramePacer::Clock::duration::zero()) continue;
        LARGE_INTEGER due{};
        HANDLE timer = frameTimer_.get();
        if (left) due.QuadPart = -std::chrono::ceil<std::chrono::duration<LONGLONG, std::ratio<1, 10'000'000>>>(*left).count();
        const bool timed = left && timer && SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0);
        const DWORD limit = !left || timed ? INFINITE : (DWORD)std::chrono::ceil<std::chrono::milliseconds>(*left).count();
        MsgWaitForMultipleObjectsEx(timed ? 1 : 0, &timer, limit, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}

void Window::drawIfDue()
{
    if (options_.offscreen) return;
    const auto left = pacer_.remaining(FramePacer::Clock::now());
    if (!left || *left > FramePacer::Clock::duration::zero()) return;
    if (unseen())
    {
        // Restoring a minimized window asks for a frame, but nothing tells when a covered one becomes visible, so a timer checks it.
        pacer_.cancel();
        if (!IsIconic(handle_)) SetTimer(handle_, kPaceTimer, kUnseenCheck, nullptr);
        return;
    }
    pacer_.begin(FramePacer::Clock::now());
    renderFrame();
}

// Dragging the window, system menus and dialogs run their own message loop instead of run(), so the drawing is done from a message.
void Window::drawInForeignLoop()
{
    drawIfDue();
    if (const auto left = pacer_.remaining(FramePacer::Clock::now()))
        SetTimer(handle_, kPaceTimer, (UINT)std::chrono::ceil<std::chrono::milliseconds>(*left).count(), nullptr);
}

bool Window::unseen() const
{
    return !IsWindowVisible(handle_) || IsIconic(handle_) || cloaked(handle_) || behindForeground(handle_);
}

void Window::updateInterval()
{
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof(monitor);
    DEVMODEW mode{ .dmSize = sizeof(mode) };
    DWORD hertz = 0;
    if (GetMonitorInfoW(MonitorFromWindow(handle_, MONITOR_DEFAULTTONEAREST), &monitor)
        && EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode)) hertz = mode.dmDisplayFrequency;
    if (hertz < kMinHertz) hertz = kDefaultHertz;       // 0 and 1 mean "the hardware's default"
    pacer_.setInterval(std::max<std::chrono::microseconds>(std::chrono::microseconds(1'000'000 / hertz), slowInterval_));
}

void Window::setScale(float scale)
{
    options_.scale = scale;
    scale_ = scale > 0 ? scale : (float)GetDpiForWindow(handle_) / USER_DEFAULT_SCREEN_DPI;
    applyTheme(scale_);
    redraw(kSettleFrames);
}

void Window::slowDown(std::chrono::milliseconds interval)
{
    if (interval == slowInterval_) return;
    slowInterval_ = interval;
    updateInterval();
}

void Window::callAttention()
{
    QUERY_USER_NOTIFICATION_STATE state{};
    if (options_.offscreen || GetForegroundWindow() == handle_ || FAILED(SHQueryUserNotificationState(&state)) || state != QUNS_ACCEPTS_NOTIFICATIONS) return;
    FLASHWINFO flash{ sizeof(flash), handle_, FLASHW_TRAY, 3, 0 };
    FlashWindowEx(&flash);
}

void Window::wake()
{
    if (!wakePosted_.exchange(true)) PostMessageW(handle_, kWake, 0, 0);
}

void Window::redraw(int frames)
{
    pacer_.request(frames);
    InvalidateRect(handle_, nullptr, FALSE);
}

void Window::redrawIn(std::chrono::milliseconds delay)
{
    SetTimer(handle_, kDelayedTimer, (UINT)std::max<long long>(delay.count(), 1), nullptr);
}

void Window::setMouse(std::optional<std::pair<float, float>> position, bool down, int button)
{
    mouse_ = position;
    mouseDown_ = down;
    mouseButton_ = button;
}

void Window::onInput()
{
    redraw(kSettleFrames);
    SetTimer(handle_, kHoverTimer, kHoverDelay, nullptr);
}

void Window::settle() { settling_ = kSettlePasses; }

void Window::renderFrame()
{
    if (inFrame_ || !renderer_) return;
    inFrame_ = true;
    drawOnce();
    for (; settling_ > 0; --settling_)
    {
        ImGui::EndFrame();
        drawOnce();
    }
    ImGui::Render();
    const bool drawn = std::exchange(skipPicture_, false) || renderer_->draw(ImGui::GetDrawData());
    // While dragging, the content may keep moving even if the mouse is still. Without the mouse capture
    // the button may have been released over another window.
    if (!options_.offscreen && ImGui::IsAnyMouseDown() && GetCapture() == handle_) redraw();
    inFrame_ = false;

    // The device has just been created again, or it cannot be created yet.
    if (!drawn) SetTimer(handle_, kRetryTimer, kRetryDelay, nullptr);
    if (events_.afterFrame) events_.afterFrame();
}

// Everything up to showing the frame.
void Window::drawOnce()
{
    renderer_->beginFrame();
    ImGui_ImplWin32_NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    if (options_.offscreen)
    {
        // Windows limits the window to the size of the monitor, but the image can be larger.
        io.DisplaySize = { (float)options_.placement.width, (float)options_.placement.height };
        io.AddFocusEvent(true);
        if (mouse_) io.AddMousePosEvent(mouse_->first, mouse_->second);
        io.AddMouseButtonEvent(mouseButton_, mouseDown_);
    }
    ImGui::NewFrame();
    events_.draw();
}

void Window::onDrop(WPARAM w)
{
    HDROP drop = reinterpret_cast<HDROP>(w);
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    FileDrop dropped;
    DragQueryPoint(drop, &dropped.at);
    for (UINT i = 0; i < std::min(count, kMaxDropped); ++i)
    {
        UINT length = DragQueryFileW(drop, i, nullptr, 0);
        std::wstring path(std::min(length, kMaxPath), 0);
        if (length && length <= kMaxPath && DragQueryFileW(drop, i, path.data(), length + 1)) dropped.files.emplace_back(std::move(path));
    }
    dropped.ignored = count - dropped.files.size();
    DragFinish(drop);
    if (!dropped.files.empty()) events_.filesDropped(dropped);
    SetForegroundWindow(handle_);
}

LRESULT Window::handle(UINT message, WPARAM w, LPARAM l)
{
    if (context_)
    {
        if (LRESULT handled = ImGui_ImplWin32_WndProcHandler(handle_, message, w, l)) { if (isInput(message)) onInput(); return handled; }
        if (isInput(message)) onInput();
    }

    switch (message)
    {
    case WM_PAINT:
        acceptPaint(handle_);
        pacer_.request(1);
        drawInForeignLoop();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case kWake:
        wakePosted_ = false;            // before drawing, so that a later wake() leads to another frame
        if (events_.woken) events_.woken();
        redraw(2);
        return 0;
    case WM_TIMER:
        KillTimer(handle_, w);
        if (w == kPaceTimer && pacer_.pending()) drawInForeignLoop();
        else redraw(2);
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_EXITSIZEMOVE:               // it may have moved to another monitor
        updateInterval();
        return 0;
    case WM_SIZE:
        if (renderer_ && !options_.offscreen && w != SIZE_MINIMIZED) renderer_->resize(LOWORD(l), HIWORD(l));
        redraw(kSettleFrames);
        return 0;
    case WM_DPICHANGED:
        if (options_.offscreen) return 0;
        if (context_) setScale(options_.scale);
        if (auto* r = reinterpret_cast<const RECT*>(l)) SetWindowPos(handle_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        redraw(kSettleFrames);
        return 0;
    case WM_GETMINMAXINFO:
        if (!options_.offscreen) reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = { (LONG)(760 * scale_), (LONG)(480 * scale_) };
        return 0;
    case WM_DROPFILES:
        onDrop(w);
        return 0;
    case WM_SYSCOMMAND:
        if ((w & 0xFFF0) == SC_KEYMENU) return 0;       // Alt and the arrows are for the program, not for the system menu
        break;
    case WM_CLOSE:
        if (events_.closing) events_.closing();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(handle_, message, w, l);
}

LRESULT CALLBACK Window::procedure(HWND handle, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE)
    {
        auto* self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->handle_ = handle;
        SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (!self) return DefWindowProcW(handle, message, w, l);
    LRESULT result = self->handle(message, w, l);
    if (message == WM_NCDESTROY) SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
    return result;
}
}
