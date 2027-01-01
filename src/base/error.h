#pragma once
#include <expected>
#include <string>

namespace kprof
{
// Modules return errors; only the interface (CLI or GUI) decides how to show them.
struct Error { std::string message; };
template <class T> using Result = std::expected<T, Error>;

inline std::unexpected<Error> fail(std::string message) { return std::unexpected(Error{ std::move(message) }); }
std::string describeWin32(unsigned long code);  // "5 (Access is denied.)"
}
