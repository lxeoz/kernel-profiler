#pragma once
// Our own replacement: only what PresentData uses.
#include <cstddef>
#include <functional>

namespace pmon::util::hash
{
template <class T, class U> size_t DualHash(const T& a, const U& b) noexcept
{
    size_t seed = std::hash<T>{}(a);
    return seed ^ (std::hash<U>{}(b) + size_t(0x9E3779B97F4A7C15ull) + (seed << 6) + (seed >> 2));
}
}
