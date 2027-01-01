#include "gui/arguments.h"
#include "base/text.h"

#include <cwchar>

namespace kprof::gui
{
namespace
{
std::optional<double> number(const wchar_t* text, double min, double max)
{
    wchar_t* end = nullptr;
    double value = wcstod(text, &end);
    if (end == text || *end || !(value >= min && value <= max)) return {};
    return value;
}

// Two numbers with a separator: 1600x1000, 250-900, 40,300.
std::optional<std::pair<double, double>> pair(const std::wstring& text, wchar_t separator, double max)
{
    size_t at = text.find(separator);
    if (at == std::wstring::npos) return {};
    auto a = number(text.substr(0, at).c_str(), 0, max), b = number(text.c_str() + at + 1, 0, max);
    if (!a || !b) return {};
    return std::pair(*a, *b);
}
}

const char* usageText()
{
    return R"(kprof-gui [capture.etl] [options]

  --compare <file.etl>     another capture to compare this one with, in the flame graph
  --view <id>              tab to show
  --solo                   only that tab, filling the window
  --process <name|PID>     select a process
  --range <ms>-<ms>        select a time range
  --frame <n>              select a frame
  --function <name>        select a function: game.exe!update
  --search <text>          open the quick search (Ctrl+P) with that text
  --offline                do not download symbols
  --settings               open the settings window
  --shortcuts              open the list of keys
  --report                 open the window to export a report
  --export                 open the window to export data for other programs
  --copy                   open the window to save a copy with names
  --share                  open the window that makes an image of the result
  --session <file>         show the summary of a session, from the sessions folder
  --developer              open the window to make a small file for the developer of the game
  --record                 start recording at once

Save an image without showing the window:
  --screenshot <png>       wait for the results, render and exit
  --size <width>x<height>  in pixels (1600x1000)
  --scale <n>              display scale (1; 1.5 = 150%)
  --mouse <x>,<y>          mouse position
  --click                  also click there (--double-click, --right-click)
  --keys "Tab Shift+F10"   keys to press one after the other, to see where the focus is
  --no-wait                do not wait for the results
  --record-for <seconds>   record with the saved options, and take the image after this long
  --timeout <seconds>      longest wait (180)

Save the image of the result, the one of "Share as an image…":
  --card <png>             of the game, or of the program of --process
  --only-game              do not name any other program

Exit code: 0 success, 1 the capture could not be opened (the image shows the error),
2 invalid option, 3 timed out, 4 could not render or save,
5 there is nothing to make an image of the result with: no game, or too few frames.
)";
}

Result<Arguments> parseArguments(std::span<const wchar_t* const> args)
{
    Arguments out;
    Screenshot shot;
    bool forShot = false;
    for (size_t i = 0; i < args.size(); ++i)
    {
        std::wstring_view name = args[i];
        if (!name.starts_with(L"--"))
        {
            if (!out.startup.trace.empty()) return fail("Unexpected argument: " + narrow(name));
            out.startup.trace = name;
            continue;
        }
        if (name == L"--solo") { out.startup.solo = true; continue; }
        if (name == L"--offline") { out.offline = true; continue; }
        if (name == L"--record") { out.startup.record = true; continue; }
        if (name == L"--settings") { out.startup.settings = true; continue; }
        if (name == L"--shortcuts") { out.startup.shortcuts = true; continue; }
        if (name == L"--report") { out.startup.report = true; continue; }
        if (name == L"--export") { out.startup.exportData = true; continue; }
        if (name == L"--copy") { out.startup.copy = true; continue; }
        if (name == L"--share") { out.startup.share = true; continue; }
        if (name == L"--only-game") { out.startup.onlyGame = true; continue; }
        if (name == L"--developer") { out.startup.developer = true; continue; }
        if (name == L"--no-wait") { shot.wait = false; forShot = true; continue; }
        if (name == L"--click" || name == L"--double-click") { shot.clicks = name == L"--click" ? 1 : 2; forShot = true; continue; }
        if (name == L"--right-click") { shot.clicks = 1; shot.rightClick = true; forShot = true; continue; }
        if (name == L"--lose-device") { shot.loseDevice = true; forShot = true; continue; }

        if (i + 1 >= args.size()) return fail("Unknown option or missing value: " + narrow(name));
        const std::wstring value = args[++i];
        bool valid = !value.empty();
        if (name == L"--compare") out.startup.compareWith = value;
        else if (name == L"--view") out.startup.view = narrow(value);
        else if (name == L"--process") out.startup.process = narrow(value);
        else if (name == L"--function") out.startup.function = narrow(value);
        else if (name == L"--search") out.startup.search = narrow(value);
        else if (name == L"--range") valid = (out.startup.rangeMs = pair(value, L'-', 1e9)).has_value() && out.startup.rangeMs->first < out.startup.rangeMs->second;
        else if (name == L"--frame")
        {
            auto n = number(value.c_str(), 0, UINT32_MAX - 1.0);
            if ((valid = n.has_value())) out.startup.frame = (uint32_t)*n;
        }
        else if (name == L"--session") out.startup.session = value;
        else if (name == L"--screenshot") { shot.file = value; }
        else if (name == L"--card") { shot.file = value; shot.card = out.startup.share = true; }
        else if (name == L"--size")
        {
            auto size = pair(value, L'x', 8192);
            forShot = true;
            if ((valid = size && size->first >= 200 && size->second >= 200)) { shot.width = (int)size->first; shot.height = (int)size->second; }
        }
        else if (name == L"--scale")
        {
            auto n = number(value.c_str(), 0.5, 4);
            forShot = true;
            if ((valid = n.has_value())) shot.scale = (float)*n;
        }
        else if (name == L"--mouse")
        {
            auto at = pair(value, L',', 8192);
            forShot = true;
            if ((valid = at.has_value())) shot.mouse = { (float)at->first, (float)at->second };
        }
        else if (name == L"--keys") { shot.keys = narrow(value); forShot = true; }
        else if (name == L"--record-for")
        {
            auto n = number(value.c_str(), 1, 600);
            forShot = out.startup.record = true;
            if ((valid = n.has_value())) shot.recordFor = *n;
        }
        else if (name == L"--timeout")
        {
            auto n = number(value.c_str(), 1, 3600);
            forShot = true;
            if ((valid = n.has_value())) shot.timeout = *n;
        }
        else return fail("Unknown option: " + narrow(name));
        if (!valid) return fail("Invalid value for " + narrow(name) + ": " + narrow(value));
    }
    if (forShot && shot.file.empty()) return fail("Those options only work with --screenshot.");
    if (shot.card && out.startup.trace.empty()) return fail("--card needs a capture.");
    if (!shot.file.empty()) out.screenshot = std::move(shot);
    return out;
}
}
