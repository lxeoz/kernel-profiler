#pragma once
// Our own replacement for PresentMon's log: it accepts the same calls and does nothing, not even
// evaluate the arguments.
namespace pmon::util::log
{
struct NullEntry
{
    template <class... T> NullEntry note(T&&...) const { return {}; }
    template <class... T> NullEntry watch(T&&...) const { return {}; }
    template <class T> NullEntry hr(T&&) const { return {}; }
    explicit operator bool() const { return false; }
};
}

#define pmlog_none_ true ? ::pmon::util::log::NullEntry{} : ::pmon::util::log::NullEntry{}.note
#define pmlog_error pmlog_none_
#define pmlog_warn pmlog_none_
#define pmlog_info pmlog_none_
#define pmlog_dbg pmlog_none_
#define pmwatch(expr) watch(#expr, (expr))
