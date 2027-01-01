#include "analysis/formatters.h"
#include "base/text.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace kprof
{
namespace
{
std::string decimal(double value, int digits)
{
    if (std::abs(value) < 0.5 * std::pow(10.0, -digits)) value = 0;     // never "-0.0"
    return std::format("{:.{}f}", value, digits);
}
}

std::string timeText(const Trace& trace, int64_t ticks)
{
    const double ms = trace.ms(ticks), size = std::abs(ms);
    if (size >= 1000) return decimal(ms / 1000, size >= 10'000 ? 1 : 2) + " s";
    if (size >= 0.95) return decimal(ms, 1) + " ms";
    return size >= 0.095 ? decimal(ms, 2) + " ms" : decimal(ms * 1000, 0) + " µs";
}

std::string countText(uint64_t value)
{
    std::string number = std::to_string(value);
    for (size_t at = number.size(); at > 3; at -= 3) number.insert(at - 3, 1, ',');
    return number;
}

std::string countText(uint64_t value, std::string_view one, std::string_view many)
{
    return countText(value) + " " + std::string(value == 1 ? one : many);
}

std::string shareText(double part, double whole)
{
    const double value = whole > 0 ? 100 * part / whole : 0;
    return value > 0 && value < 1 ? "less than 1%" : std::format("{:.0f}%", value);
}

std::string_view moduleOf(std::string_view function)
{
    size_t bang = function.find('!');
    return bang == std::string_view::npos ? std::string_view() : function.substr(0, bang);
}

std::string functionText(const std::string& name)
{
    size_t bang = name.find('!');
    std::string text = bang == std::string::npos ? name : name.substr(bang + 1);
    for (std::string_view noise : { "`anonymous namespace'::", "`anonymous-namespace'::", "(anonymous namespace)::", "(anonymous)::" })
        for (size_t at; (at = text.find(noise)) != std::string::npos;) text.erase(at, noise.size());
    return text;
}

bool isNamed(const std::string& function)
{
    if (function.empty() || function[0] == '?') return false;
    std::string text = functionText(function);
    return !text.empty() && text[0] != '(' && !text.starts_with("sub_") && !text.starts_with("leaf_");
}

bool isSystemFunction(const std::string& name)
{
    static constexpr std::string_view kSystem[] = { "ntoskrnl.exe", "ntkrnlmp.exe", "ntdll.dll", "kernelbase.dll", "kernel32.dll", "win32u.dll", "user32.dll",
        "ucrtbase.dll", "ucrtbased.dll", "msvcrt.dll", "msvcp140.dll", "vcruntime140.dll", "wow64.dll", "wow64cpu.dll", "wow64win.dll", "wow64base.dll", "combase.dll",
        "coreclr.dll", "clr.dll", "system.private.corelib.dll", "mscorlib.ni.dll" };
    static constexpr std::string_view kSystemNamespaces[] = { "System.", "Interop", "Internal.", "Microsoft.Win32.", "dynamicClass.IL_STUB" };
    const std::string text = functionText(name);
    for (std::string_view runtime : { "std::", "thread_start", "invoke_main", "__scrt_", "mainCRTStartup", "WinMainCRTStartup" }) if (text.starts_with(runtime)) return true;
    const std::string_view module = moduleOf(name);
    if (module.empty() || module == "?") return false;
    if (module == kManagedModule) return std::ranges::any_of(kSystemNamespaces, [&](std::string_view s) { return text.starts_with(s); });
    if (module.size() > 4 && equalsNoCase(module.substr(module.size() - 4), ".sys")) return true;
    return std::ranges::any_of(kSystem, [&](std::string_view s) { return equalsNoCase(module, s); });
}
}
