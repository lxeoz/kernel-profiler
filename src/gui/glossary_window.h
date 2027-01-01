#pragma once

namespace kprof::gui
{
// Explains the technical words that the program cannot avoid, for players who do not program, together with the names
// that other tools give them.
class GlossaryWindow
{
public:
    void open() { opening_ = true; }
    void draw();

private:
    bool opening_ = false;
};
}
