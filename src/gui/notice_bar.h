#pragma once
#include "gui/notices.h"

#include <optional>

namespace kprof::gui
{
// The notices, one below another at the top of the window, whatever is open.
struct NoticeAnswer
{
    std::optional<std::filesystem::path> open, openSession;
    bool endLeftBehind = false;
    std::optional<size_t> dismissed;
};
float noticesHeight(const Notices& notices, float width);
NoticeAnswer drawNotices(const Notices& notices);
}
