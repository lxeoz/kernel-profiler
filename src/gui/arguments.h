#pragma once
#include "base/error.h"
#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace kprof::gui
{
// What can be set at startup; also used to prepare an image without touching the mouse.
struct Startup
{
    std::filesystem::path trace;                // empty = none
    std::filesystem::path compareWith;          // another capture, for the views that compare
    std::string view;                           // RegisterView id; empty = the first one
    bool solo = false;                          // only that view, filling the whole window
    std::string process;                        // name or PID to leave selected
    std::optional<std::pair<double, double>> rangeMs;   // from the start of the capture
    std::optional<uint32_t> frame;
    std::string function;                       // "module!name", to leave it selected
    std::string search;                         // open the quick search with this text
    bool record = false;                        // start recording at once, as the button does
    bool settings = false;                      // open the settings window
    bool report = false;
    bool exportData = false;
    bool copy = false;                          // open the dialog that saves a copy with names
    bool developer = false;                     // open the one that makes a file for the developer of the game
    bool shortcuts = false;
    bool share = false;                         // open the one that makes an image of the result
    bool onlyGame = false;                      // in that image, name no other program
    std::filesystem::path session;              // file of a session whose summary is shown
};

struct Screenshot
{
    std::filesystem::path file;
    int width = 1600, height = 1000;            // pixels
    float scale = 1;                            // 1.5 = 150%
    std::optional<std::pair<float, float>> mouse;   // to see tooltips and highlights
    int clicks = 0;                             // at that position; 2 = a double click
    bool rightClick = false;
    std::string keys;                           // pressed one after the other, such as "Tab Tab Shift+F10"
    bool wait = true;                           // for everything to be calculated; false = the image is of the first frames
    double timeout = 180;                       // seconds
    double recordFor = 0;                       // seconds to record before the image; the recording is stopped afterwards
    bool card = false;                          // save the image of the result instead of the window
    bool loseDevice = false;                    // tests recovery of the graphics card
};

struct Arguments
{
    Startup startup;
    std::optional<Screenshot> screenshot;       // of the window, or of the image of the result with `card`
    bool offline = false;                       // without downloading symbols
};

// kprof-gui [capture.etl] [options]. The options are listed in usageText().
Result<Arguments> parseArguments(std::span<const wchar_t* const> args);
const char* usageText();
}
