#pragma once

namespace kprof::gui
{
// What Dear ImGui lacks to use the window without a mouse. A table, or a graph with its own keys, is a single
// Tab stop: Tab enters it and the next Tab leaves it, so the focus is never trapped inside. F6 moves from one
// part of the window to the next, and F10 or Alt goes to the menus.
class KeyboardFocus
{
public:
    void beginFrame();          // before anything is drawn
    void endFrame();            // after everything has been drawn
private:
    void tab();
    void changePart();
    bool altAlone() const;

    bool tabbing_ = false;      // in the last frame ImGui was looking for the next Tab stop
    bool entered_ = false;      // a table has just been entered: the row it remembers may be gone
    bool alive_ = false;        // what had the focus was drawn in the last frame
    bool byKeys_ = false;       // the graph with the focus was entered with Tab, not with a click
    int popups_ = 0;            // how many were open when the last frame ended
    int altKey_ = 0;            // the Alt key that is down, if no other key has been pressed since
};
}
