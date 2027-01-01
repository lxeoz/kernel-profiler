#include "gui/app.h"
#include "base/data_folder.h"
#include "base/text.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <imgui.h>
#include <chrono>
#include <ranges>

using namespace kprof;
using namespace kprof::gui;

namespace
{
constexpr wchar_t kTitle[] = L"Kernel Profiler";
enum ExitCode { kOk = 0, kTraceFailed = 1, kBadArguments = 2, kTimedOut = 3, kGraphicsFailed = 4, kNoCard = 5 };

struct ComApartment
{
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

void showError(const std::string& message) { MessageBoxW(nullptr, widen(message).c_str(), kTitle, MB_ICONERROR | MB_OK); }

int runInteractive(const Arguments& arguments)
{
    App app({ arguments.startup, arguments.offline, false });
    auto window = Window::create(kTitle, { .scale = app.settings().scale, .layoutFile = narrow((dataFolder() / L"layout.ini").wstring()) }, app.events());
    if (!window)
    {
        showError(window.error().message);
        return kGraphicsFailed;
    }
    app.attach(**window);
    (*window)->show(app.settings().window);
    int code = (*window)->run();
    ShowWindow((*window)->handle(), SW_HIDE);   // the window disappears at once, even if releasing everything takes a while
    app.detach();
    return code;
}

// Such as "Tab Tab Shift+F10", with the key names of Dear ImGui. Returns false if one is unknown.
bool pressKeys(Window& window, std::string_view names)
{
    ImGuiIO& io = ImGui::GetIO();
    for (const auto part : names | std::views::split(' '))
    {
        std::string_view name(part.begin(), part.end());
        std::vector<ImGuiKey> held;
        for (const auto& [prefix, key] : { std::pair("Shift+", ImGuiMod_Shift), std::pair("Ctrl+", ImGuiMod_Ctrl), std::pair("Alt+", ImGuiMod_Alt) })
            if (name.starts_with(prefix)) held.push_back(key), name.remove_prefix(std::string_view(prefix).size());
        int key = ImGuiKey_NamedKey_BEGIN;
        while (key < ImGuiKey_NamedKey_END && name != ImGui::GetKeyName((ImGuiKey)key)) ++key;
        if (key == ImGuiKey_NamedKey_END) return false;
        held.push_back((ImGuiKey)key);
        for (const bool down : { true, false })
        {
            for (ImGuiKey each : held) io.AddKeyEvent(each, down);
            // One frame for the key, one for the focus to move and one more in case it enters a table.
            for (int i = 0; i < 3; ++i) window.renderFrame();
        }
    }
    return true;
}

// Without a visible window or dialogs: the result is the image and the exit code.
int runScreenshot(const Arguments& arguments)
{
    using Clock = std::chrono::steady_clock;
    const Screenshot& shot = *arguments.screenshot;
    App app({ arguments.startup, arguments.offline, true });
    WindowOptions options{ .placement = { 0, 0, shot.width, shot.height }, .offscreen = true, .scale = shot.scale };
    auto window = Window::create(kTitle, options, app.events());
    if (!window) return kGraphicsFailed;
    Window& w = **window;
    app.attach(w);

    auto pump = [] {
        for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&message);
    };
    auto render = [&](std::chrono::milliseconds duration) {
        for (auto end = Clock::now() + duration; Clock::now() < end; Sleep(10)) { pump(); w.renderFrame(); }
    };
    // A view may ask for another calculation when it gets the result of the last one, so everything has
    // to stay quiet for several frames.
    auto waitForResults = [&] {
        const auto end = Clock::now() + std::chrono::duration<double>(shot.timeout);
        for (int quiet = 0; quiet < 5; Sleep(5))
        {
            if (Clock::now() > end) return false;
            pump();
            w.renderFrame();
            quiet = app.settled() ? quiet + 1 : 0;
        }
        return true;
    };

    bool complete = true;
    if (shot.recordFor > 0)
    {
        const auto end = Clock::now() + std::chrono::duration<double>(shot.timeout);
        while (!app.recording() && !app.recordingFailed() && Clock::now() < end) render(std::chrono::milliseconds(50));
        render(std::chrono::milliseconds((int)(shot.recordFor * 1000)));
        complete = app.recording();
    }
    else if (shot.wait) complete = waitForResults();
    else render(std::chrono::milliseconds(50));
    if (shot.loseDevice && !w.renderer().recreate()) return kGraphicsFailed;
    if (shot.mouse)
    {
        w.setMouse(shot.mouse, false);
        render(std::chrono::milliseconds(100));
        for (int i = 0; i < shot.clicks; ++i)
            for (bool down : { true, false })
            {
                w.setMouse(shot.mouse, down, shot.rightClick ? 1 : 0);
                w.renderFrame();
            }
        if (shot.clicks && shot.wait) complete = waitForResults() && complete;
        render(std::chrono::milliseconds(500));     // how long tooltips take to appear
    }
    if (!shot.keys.empty())
    {
        if (!pressKeys(w, shot.keys)) return kBadArguments;
        if (shot.wait) complete = waitForResults() && complete;
        render(std::chrono::milliseconds(500));
    }
    w.renderFrame();
    w.renderFrame();
    const bool noCard = shot.card && app.shared().rgba.empty();     // then there is no file, and the exit code says so
    auto image = shot.card ? Result<Image>(app.shared()) : w.renderer().capture();
    if (!noCard && (!image || !savePng(*image, shot.file))) return kGraphicsFailed;
    int code = !complete ? kTimedOut : app.failed() ? kTraceFailed : noCard ? kNoCard : kOk;
    app.detach();
    return code;
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);     // before anything loads: the program folder may not be trusted
    ComApartment com;
    int count = 0;
    std::unique_ptr<PWSTR[], decltype(&LocalFree)> argv(CommandLineToArgvW(GetCommandLineW(), &count), LocalFree);
    auto arguments = parseArguments({ argv.get() + 1, (size_t)std::max(count - 1, 0) });
    if (!arguments)
    {
        // When an image was requested, there may be nobody to dismiss a message box.
        bool unattended = false;
        for (int i = 1; i < count; ++i) unattended |= std::wstring_view(argv[i]) == L"--screenshot" || std::wstring_view(argv[i]) == L"--card";
        if (!unattended) showError(arguments.error().message + "\n\n" + usageText());
        return kBadArguments;
    }
    return arguments->screenshot ? runScreenshot(*arguments) : runInteractive(*arguments);
}
