#include "capture/environment.h"
#include "base/text.h"
#include "capture/luid.h"
#include "capture/processor_layout.h"
#include "capture/screens.h"

#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <dxgi.h>
#include <powrprof.h>
#include <algorithm>
#include <cstdio>
#include <format>
#include <memory>
#include <optional>
#include <vector>

extern "C" NTSTATUS NTAPI NtQueryTimerResolution(PULONG coarsest, PULONG finest, PULONG current);

namespace kprof
{
namespace
{
using Value = std::optional<std::string>;

struct Release { void operator()(IUnknown* object) const { object->Release(); } };
template <class T> using ComPtr = std::unique_ptr<T, Release>;

std::string onOff(bool on) { return on ? "on" : "off"; }

template <class... Args>
std::string format(const char* pattern, Args... args)
{
    char text[64];
    snprintf(text, sizeof(text), pattern, args...);
    return text;
}

std::optional<DWORD> readDword(HKEY root, const wchar_t* key, const wchar_t* name)
{
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(root, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) return std::nullopt;
    return value;
}

Value readString(HKEY root, const wchar_t* key, const wchar_t* name)
{
    wchar_t value[256];
    DWORD size = sizeof(value);
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS) return std::nullopt;
    return narrow(value);
}

constexpr wchar_t kWindowsKey[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";

Value osBuild()
{
    RTL_OSVERSIONINFOW version{ sizeof(version) };
    using Query = LONG(WINAPI*)(RTL_OSVERSIONINFOW*);
    auto query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    if (!query || query(&version) != 0) return std::nullopt;
    std::string text = format("%lu.%lu.%lu", version.dwMajorVersion, version.dwMinorVersion, version.dwBuildNumber);
    if (auto revision = readDword(HKEY_LOCAL_MACHINE, kWindowsKey, L"UBR")) text += "." + std::to_string(*revision);
    return text;
}

Value ram()
{
    MEMORYSTATUSEX memory{ sizeof(memory) };
    if (!GlobalMemoryStatusEx(&memory)) return std::nullopt;
    return std::to_string(memory.ullTotalPhys >> 20);
}

// Whether the GPU schedules its own work right now. The registry only has what was asked for, which takes effect after a reboot.
Value hardwareScheduling(LUID adapter)
{
    D3DKMT_OPENADAPTERFROMLUID open{ adapter, 0 };
    if (!NT_SUCCESS(D3DKMTOpenAdapterFromLuid(&open))) return std::nullopt;
    D3DKMT_WDDM_2_7_CAPS caps{};
    D3DKMT_QUERYADAPTERINFO query{ open.hAdapter, KMTQAITYPE_WDDM_2_7_CAPS, &caps, sizeof(caps) };
    bool known = NT_SUCCESS(D3DKMTQueryAdapterInfo(&query));
    D3DKMT_CLOSEADAPTER close{ open.hAdapter };
    D3DKMTCloseAdapter(&close);
    if (!known) return std::nullopt;
    return onOff(caps.HwSchEnabled);
}

void addGpus(Environment& environment)
{
    IDXGIFactory1* rawFactory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&rawFactory)))) return;
    ComPtr<IDXGIFactory1> factory(rawFactory);

    constexpr size_t kMost = 16;
    std::vector<uint64_t> known;
    IDXGIAdapter1* rawAdapter = nullptr;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &rawAdapter)); ++i)
    {
        ComPtr<IDXGIAdapter1> adapter(rawAdapter);
        DXGI_ADAPTER_DESC1 description{};
        if (FAILED(adapter->GetDesc1(&description))) continue;
        const std::string name = narrow(description.Description);
        LARGE_INTEGER version{};
        const Value driver = SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version))
            ? Value(format("%u.%u.%u.%u", HIWORD(version.HighPart), LOWORD(version.HighPart), HIWORD(version.LowPart), LOWORD(version.LowPart))) : std::nullopt;
        const Value hags = hardwareScheduling(description.AdapterLuid);
        // The first one drives the main screen. It also has entries of its own, with its name as people read it.
        if (!i)
        {
            environment.emplace_back("gpu", name);
            if (driver) environment.emplace_back("gpu_driver", *driver);
            if (hags) environment.emplace_back("hags", *hags);
        }
        const uint64_t luid = luidNumber(description.AdapterLuid);
        if ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || known.size() == kMost || std::ranges::contains(known, luid)) continue;
        environment.emplace_back("adapter_" + std::to_string(known.size()), std::format("{:x} {} {} {}", luid, hags.value_or("?"), driver.value_or("?"), name));
        known.push_back(luid);
    }
}

Value gameMode()
{
    // It is on by default: the value only exists once the user has touched the switch.
    return onOff(readDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\GameBar", L"AutoGameModeEnabled").value_or(1) != 0);
}

// Virtualization-based security and memory integrity: whether they are running, not whether they are configured.
void addIsolation(Environment& environment)
{
    constexpr auto kIsolatedUserMode = (SYSTEM_INFORMATION_CLASS)165;
    struct { BYTE running, trustlets, reserved[6]; ULONGLONG spare; } info{};
    if (!NT_SUCCESS(NtQuerySystemInformation(kIsolatedUserMode, &info, sizeof(info), nullptr))) return;
    environment.emplace_back("vbs", onOff(info.running & 1));
    environment.emplace_back("hvci", onOff(info.running & 2));
}

Value powerPlan()
{
    GUID* active = nullptr;
    if (PowerGetActiveScheme(nullptr, &active) != ERROR_SUCCESS) return std::nullopt;
    wchar_t name[256]{};
    DWORD size = sizeof(name);
    DWORD status = PowerReadFriendlyName(nullptr, active, nullptr, nullptr, reinterpret_cast<UCHAR*>(name), &size);
    LocalFree(active);
    if (status != ERROR_SUCCESS || !name[0]) return std::nullopt;
    return narrow(name);
}

Value timerResolution()
{
    ULONG coarsest = 0, finest = 0, current = 0;
    if (!NT_SUCCESS(NtQueryTimerResolution(&coarsest, &finest, &current))) return std::nullopt;
    return format("%.4f", current / 10000.0);
}

Value processorName()
{
    return readString(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
}
}

Environment queryEnvironment()
{
    Environment environment;
    auto add = [&](const char* key, Value value) { if (value) environment.emplace_back(key, std::move(*value)); };
    add("os_build", osBuild());
    add("os_version", readString(HKEY_LOCAL_MACHINE, kWindowsKey, L"DisplayVersion"));
    add("cpu", processorName());
    if (auto mhz = readDword(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz")) add("cpu_mhz", std::to_string(*mhz));
    add("logical_cpus", std::to_string(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)));
    if (const auto layout = queryProcessorLayout()) describe(*layout, environment);
    add("ram_mb", ram());
    addGpus(environment);
    add("game_mode", gameMode());
    addIsolation(environment);
    add("power_plan", powerPlan());
    add("timer_resolution_ms", timerResolution());
    describe(queryScreens(), environment);
    return environment;
}

std::string serializeEnvironment(const Environment& environment)
{
    std::string text;
    for (auto [key, value] : environment)
    {
        // A line break inside a value would create another entry: users can name power plans, for example.
        std::ranges::replace_if(value, [](unsigned char c) { return c < 0x20 || c == 0x7F; }, ' ');
        size_t first = value.find_first_not_of(' '), last = value.find_last_not_of(' ');
        if (first == std::string::npos) continue;
        text += key + "=" + value.substr(first, last - first + 1) + "\n";
    }
    return text;
}
}
