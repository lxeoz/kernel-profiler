#pragma once
// Our own replacement: only what PresentData uses.
#include <stdexcept>
#include <string>
#include <utility>

namespace pmon::util
{
struct Exception : std::runtime_error { using std::runtime_error::runtime_error; };

template <class E, class... Args> E Except(Args&&... args) { return E(std::forward<Args>(args)...); }
inline std::string ReportException() { return {}; }

namespace str
{
inline std::string ToNarrow(const std::wstring&) { return {}; }   // only feeds the log
}
}

#define PM_DEFINE_EX(name) struct name : ::pmon::util::Exception { using Exception::Exception; }
