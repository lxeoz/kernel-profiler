#pragma once
#include "cli/options.h"

namespace kprof::cli
{
// `kprof serve`: records on behalf of the window, as administrator. It runs for as long as the window
// does, so that Windows asks for permission once and not in the middle of a game. It also listens to
// the global hotkeys, because a program without elevation does not get them while an elevated game has
// the focus.
//
// The window sends settings, start, stop and snapshot. It cannot choose where to write: the folder is
// fixed at startup and the file names are chosen here. If the window closes or dies, the recording is
// stopped and saved, and this process ends too.
//
// Sounds are left to the window. Playing one loads audio components that have no business in an
// elevated process, and only the window can tell the user that this process has died.
Result<void> serve(const Options& options);
}
