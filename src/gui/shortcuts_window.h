#pragma once
#include "remote/recording_messages.h"

#include <span>
#include <string>

namespace kprof::gui
{
// What every key and gesture does, in one place. Each view also explains its own.
class ShortcutsWindow
{
public:
    void open() { opening_ = true; }
    // views: the titles in the order of Ctrl+1, Ctrl+2… recording: has the hotkeys that work inside a game.
    void draw(std::span<const std::string> views, const remote::RecordingSettings& recording);

private:
    bool opening_ = false;
};
}
