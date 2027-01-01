#pragma once
#include "gui/code_colors.h"
#include <imgui.h>

// The look of the whole interface. Colors with a meaning are defined only here.
namespace kprof::gui
{
struct Palette
{
    // State of a thread or a CPU. They can be told apart with color blindness, but still come with text,
    // a position or a legend: color is never the only cue.
    ImU32 running;
    ImU32 ready;            // ready, without a CPU
    ImU32 waiting;          // waiting: gray, because it is the absence of work
    ImU32 interrupt;        // DPC or ISR
    ImU32 gpu;
    ImU32 disk;             // a file, or memory that comes from one
    ImU32 pause;            // asleep on purpose, or until the screen refreshes
    ImU32 unexplained;

    // Processes that share a lane: first the main one, then the others in a fixed order. Only the first
    // one may have the color of a cause.
    ImU32 process[3];
    ImU32 otherProcess;     // all the rest: more hues could not be told apart

    // For comparing with another capture; always next to a figure with its sign.
    ImU32 costsMore, costsLess;

    // Severity; always next to an icon or a word.
    ImU32 good, warning, critical;

    ImU32 text, muted;      // main and secondary text
    ImU32 chrome;           // what surrounds the views: bar, tabs, status bar and the gaps between them
    ImU32 surface;          // background of the views
    ImU32 panel;            // a part of a page set apart from the rest
    ImU32 raised;           // what floats above: menus, dialogs, tooltips
    ImU32 field, fieldOver, fieldPressed;   // what can be pressed or written in
    ImU32 grid;             // axes and separators
    ImU32 accent;           // selection and focus
    ImU32 heat;             // where the time goes, behind code
};

const Palette& palette();
ImU32 codeColor(CodeColor color);
// Opacity of the background of a row: the chosen one, and the one that takes all the time.
constexpr float kChosenRow = 0.26f, kHottestRow = 0.22f;
constexpr double kWorthColor = 0.01;        // fraction of the time; below it, the figure is gray
ImU32 withAlpha(ImU32 color, float alpha);

struct Fonts
{
    ImFont* body = nullptr;
    ImFont* strong = nullptr;       // semibold, for headings and figures
    ImFont* code = nullptr;         // monospaced
};
const Fonts& fonts();

// Sizes for PushFont, unscaled: ImGui applies the DPI.
constexpr float kBodySize = 16;
constexpr float kSubtitleSize = 20;
constexpr float kTitleSize = 28;

// Corners, at 96 DPI.
constexpr float kFieldRounding = 5, kPanelRounding = 8;

void loadFonts();                   // once, after creating the ImGui context
void applyTheme(float scale);       // between two frames; scale = DPI / 96
float px(float value);              // from pixels at 96 DPI to screen pixels
}
