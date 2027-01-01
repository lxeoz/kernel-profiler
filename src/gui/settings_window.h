#pragma once
#include "gui/settings.h"

namespace kprof
{
class SymbolStorage;
}

namespace kprof::gui
{
// The dialog with the options that are rarely changed. Changes apply immediately.
class SettingsWindow
{
public:
    void open() { opening_ = true; }

    struct Changes
    {
        bool any = false;
        bool chooseFolder = false;      // needs a system dialog, outside the frame
        bool scale = false;
    };
    Changes draw(Settings& settings, const struct RecorderStatus& status, bool recording, SymbolStorage& symbols);

private:
    bool opening_ = false;
    char symbols_[2048]{};
};
}
