#pragma once
#include "base/capture_extras.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace kprof
{
// How much is recorded. Each profile adds to the previous one, and recording more disturbs the PC more.
enum class CaptureProfile : uint8_t
{
    Cpu,        // samples, context switches, DPCs and ISRs
    Light,      // plus frames, GPU and disk, with little disturbance
    Diagnose    // plus the stack of every context switch and wake-up
};

constexpr std::string_view profileName(CaptureProfile profile)
{
    switch (profile)
    {
    case CaptureProfile::Cpu: return "cpu";
    case CaptureProfile::Light: return "light";
    default: return "diagnose";
    }
}

constexpr std::optional<CaptureProfile> profileFromName(std::string_view name)
{
    for (auto profile : { CaptureProfile::Cpu, CaptureProfile::Light, CaptureProfile::Diagnose })
        if (name == profileName(profile)) return profile;
    return std::nullopt;
}
}
