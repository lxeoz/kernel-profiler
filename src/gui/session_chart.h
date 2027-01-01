#pragma once
#include "session/session_library.h"

namespace kprof::gui
{
// Every slow frame of a game along the session. Returns the one that was clicked, if it is in a capture.
const SessionStutter* drawSessionChart(const StoredSession& stored, const SessionGameSummary& game);
// Whether the capture with this stutter exists and can be opened.
bool canOpen(const StoredSession& stored, const SessionStutter& stutter);
}
