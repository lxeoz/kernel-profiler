#include "analysis/known_software.h"
#include "base/text.h"

#include <algorithm>

namespace kprof
{
namespace
{
using enum Activity;

// ---- Libraries and drivers -------------------------------------------------

constexpr Known kModules[] = {
    // Shader compilers
    { "d3dcompiler_*.dll", "Direct3D shader compiler", Shaders },
    { "dxcompiler.dll", "DirectX shader compiler", Shaders },
    { "nvgpucomp64.dll", "NVIDIA shader compiler", Shaders },
    { "nvgpucomp32.dll", "NVIDIA shader compiler", Shaders },
    { "igc64.dll", "Intel shader compiler", Shaders },
    { "igc32.dll", "Intel shader compiler", Shaders },
    { "igc1464.dll", "Intel shader compiler", Shaders },
    { "igc1432.dll", "Intel shader compiler", Shaders },

    // Garbage collectors that live in a library of their own
    { "clrgc.dll", ".NET garbage collector", GarbageCollection },
    { "clrgcexp.dll", ".NET garbage collector", GarbageCollection },

    // Overlays and capture inside the game
    { "discordhook.dll", "Discord overlay", Overlay, true },
    { "discordhook64.dll", "Discord overlay", Overlay, true },
    { "gameoverlayrenderer.dll", "Steam overlay", Overlay, true },
    { "gameoverlayrenderer64.dll", "Steam overlay", Overlay, true },
    { "rtsshooks.dll", "RivaTuner Statistics Server", Overlay, true },
    { "rtsshooks64.dll", "RivaTuner Statistics Server", Overlay, true },
    { "nvspcap.dll", "NVIDIA overlay and recording", Overlay, true },
    { "nvspcap64.dll", "NVIDIA overlay and recording", Overlay, true },
    { "nvcamera32.dll", "NVIDIA Ansel and filters", Overlay, true },
    { "nvcamera64.dll", "NVIDIA Ansel and filters", Overlay, true },
    { "amdihk32.dll", "AMD overlay", Overlay, true },
    { "amdihk64.dll", "AMD overlay", Overlay, true },
    { "graphics-hook32.dll", "OBS game capture", Overlay, true },
    { "graphics-hook64.dll", "OBS game capture", Overlay, true },
    { "eosovh-win32-shipping.dll", "Epic Games overlay", Overlay, true },
    { "eosovh-win64-shipping.dll", "Epic Games overlay", Overlay, true },
    { "igo32.dll", "EA overlay", Overlay, true },
    { "igo64.dll", "EA overlay", Overlay, true },
    { "owclient.dll", "Overwolf overlay", Overlay, true },
    { "medal-hook64.dll", "Medal capture", Overlay, true },
    { "bdcam64.dll", "Bandicam", Overlay, true },
    { "fraps64.dll", "Fraps", Overlay, true },
    { "reshade64.dll", "ReShade", Overlay, true },
    { "specialk64.dll", "Special K", Overlay, true },

    // Anti-cheat
    { "easyanticheat*.dll", "Easy Anti-Cheat", AntiCheat, true },
    { "easyanticheat*.sys", "Easy Anti-Cheat", AntiCheat, true },
    { "bedaisy.sys", "BattlEye", AntiCheat, true },
    { "beclient*.dll", "BattlEye", AntiCheat, true },
    { "vgk.sys", "Riot Vanguard", AntiCheat, true },
    { "faceit.sys", "FACEIT anti-cheat", AntiCheat, true },
    { "eaanticheat*.sys", "EA anti-cheat", AntiCheat, true },
    { "ace-base.sys", "Tencent ACE anti-cheat", AntiCheat, true },
    { "xhunter1.sys", "XIGNCODE anti-cheat", AntiCheat, true },
    { "randgrid.sys", "Ricochet anti-cheat", AntiCheat, true },

    // Antivirus
    { "wdfilter.sys", "Microsoft Defender", Antivirus, true },
    { "mpengine.dll", "Microsoft Defender", Antivirus, true },
    { "mpoav.dll", "Microsoft Defender", Antivirus, true },
    { "klif.sys", "Kaspersky", Antivirus, true },
    { "aswsp.sys", "Avast or AVG", Antivirus, true },
    { "aswmonflt.sys", "Avast or AVG", Antivirus, true },
    { "eamonm.sys", "ESET", Antivirus, true },
    { "mbam*.sys", "Malwarebytes", Antivirus, true },
    { "csagent.sys", "CrowdStrike Falcon", Antivirus, true },
    { "sentinelmonitor.sys", "SentinelOne", Antivirus, true },

    // Sound
    { "audioses.dll", "Windows audio", Audio },
    { "xaudio2_*.dll", "XAudio2 sound", Audio },
    { "aksoundengine*.dll", "Wwise sound", Audio },
    { "fmod*.dll", "FMOD sound", Audio },
    { "openal32.dll", "OpenAL sound", Audio },
    { "portcls.sys", "Windows audio driver support" },
    { "hdaudbus.sys", "Windows HD audio bus" },
    { "rtkvhd64.sys", "Realtek audio driver" },
    { "nvhda64v.sys", "NVIDIA audio over HDMI and DisplayPort" },
    { "atihdwt6.sys", "AMD audio over HDMI and DisplayPort" },
    { "usbaudio.sys", "Windows USB audio" },
    { "usbaudio2.sys", "Windows USB audio" },

    // Graphics
    { "nvlddmkm.sys", "NVIDIA graphics driver" },
    { "nvwgf2um*.dll", "NVIDIA Direct3D driver" },
    { "nvd3dum*.dll", "NVIDIA Direct3D 9 driver" },
    { "nvoglv*.dll", "NVIDIA OpenGL and Vulkan driver" },
    { "nvrtum64.dll", "NVIDIA ray tracing" },
    { "nvngx*.dll", "NVIDIA DLSS" },
    { "amdkmdag.sys", "AMD graphics driver" },
    { "atikmdag.sys", "AMD graphics driver" },
    { "amdxc64.dll", "AMD Direct3D 12 driver" },
    { "amdxx64.dll", "AMD Direct3D 11 driver" },
    { "atidxx64.dll", "AMD Direct3D 11 driver" },
    { "amdvlk64.dll", "AMD Vulkan driver" },
    { "igdkmd*.sys", "Intel graphics driver" },
    { "igd10*.dll", "Intel Direct3D driver" },
    { "igd12*.dll", "Intel Direct3D 12 driver" },
    { "dxgkrnl.sys", "Windows graphics" },
    { "dxgmms1.sys", "Windows graphics memory and scheduler" },
    { "dxgmms2.sys", "Windows graphics memory and scheduler" },
    { "win32kfull.sys", "Windows desktop and input" },
    { "win32kbase.sys", "Windows desktop and input" },
    { "win32kbase_rs.sys", "Windows desktop and input" },

    // Disk
    { "storport.sys", "Windows storage" },
    { "stornvme.sys", "Windows NVMe disk driver" },
    { "storahci.sys", "Windows SATA disk driver" },
    { "iastor*.sys", "Intel storage driver" },
    { "secnvme.sys", "Samsung NVMe disk driver" },
    { "rcraid.sys", "AMD RAID driver" },
    { "disk.sys", "Windows disks" },
    { "ntfs.sys", "Windows file system" },
    { "fltmgr.sys", "Windows file filters" },
    { "volsnap.sys", "Windows shadow copies" },
    { "fvevol.sys", "BitLocker" },

    // Network
    { "ndis.sys", "Windows network" },
    { "tcpip.sys", "Windows network (TCP/IP)" },
    { "netio.sys", "Windows network" },
    { "afd.sys", "Windows network sockets" },
    { "rt640x64.sys", "Realtek Ethernet driver" },
    { "rtcx21x64.sys", "Realtek Ethernet driver" },
    { "e1*.sys", "Intel Ethernet driver" },
    { "e2f*.sys", "Intel Ethernet driver" },
    { "netwtw*.sys", "Intel Wi-Fi driver" },
    { "rtwlan*.sys", "Realtek Wi-Fi driver" },
    { "mtkwl*.sys", "MediaTek Wi-Fi driver" },
    { "bthport.sys", "Windows Bluetooth" },
    { "bthusb.sys", "Windows Bluetooth" },
    { "ibtusb.sys", "Intel Bluetooth driver" },
    { "vmswitch.sys", "Hyper-V virtual network" },

    // USB and input
    { "usbxhci.sys", "Windows USB 3 controller" },
    { "ucx01000.sys", "Windows USB 3 support" },
    { "usbport.sys", "Windows USB 2 controller" },
    { "usbhub.sys", "Windows USB hub" },
    { "usbhub3.sys", "Windows USB 3 hub" },
    { "usbccgp.sys", "Windows USB devices with several parts" },
    { "hidusb.sys", "Windows USB mice, keyboards and gamepads" },
    { "hidclass.sys", "Windows mice, keyboards and gamepads" },
    { "mouclass.sys", "Windows mouse" },
    { "kbdclass.sys", "Windows keyboard" },
    { "i8042prt.sys", "Windows PS/2 keyboard and mouse" },

    // The system itself
    { "ntoskrnl.exe", "Windows kernel" },
    { "ntkrnlmp.exe", "Windows kernel" },
    { "hal.dll", "Windows hardware layer" },
    { "acpi.sys", "Windows power and firmware (ACPI)" },
    { "pci.sys", "Windows PCI bus" },
    { "intelppm.sys", "Windows processor power" },
    { "amdppm.sys", "Windows processor power" },
    // Many drivers of other vendors run on top of this framework, and their work is attributed to it.
    { "wdf01000.sys", "Windows driver framework: works for another driver" },
    { "mmcss.sys", "Windows multimedia scheduler" },
    { "hvix64.exe", "Hyper-V" },
    { "hvax64.exe", "Hyper-V" },
};

// ---- Programs --------------------------------------------------------------

constexpr Known kProcesses[] = {
    { "msmpeng.exe", "Microsoft Defender", Antivirus },
    { "mpdefendercoreservice.exe", "Microsoft Defender", Antivirus },
    { "mpcmdrun.exe", "Microsoft Defender", Antivirus },
    { "nissrv.exe", "Microsoft Defender", Antivirus },
    { "avp.exe", "Kaspersky", Antivirus },
    { "avastsvc.exe", "Avast", Antivirus },
    { "avgsvc.exe", "AVG", Antivirus },
    { "ekrn.exe", "ESET", Antivirus },
    { "bdservicehost.exe", "Bitdefender", Antivirus },
    { "mbamservice.exe", "Malwarebytes", Antivirus },
    { "mcshield.exe", "McAfee", Antivirus },
    { "csfalconservice.exe", "CrowdStrike Falcon", Antivirus },
    { "sentinelagent.exe", "SentinelOne", Antivirus },

    { "easyanticheat*.exe", "Easy Anti-Cheat", AntiCheat },
    { "beservice*.exe", "BattlEye", AntiCheat },
    { "vgc.exe", "Riot Vanguard", AntiCheat },
    { "faceitservice.exe", "FACEIT anti-cheat", AntiCheat },
    { "eaanticheat.gameservice.exe", "EA anti-cheat", AntiCheat },
    { "sguard64.exe", "Tencent ACE anti-cheat", AntiCheat },

    { "discord.exe", "Discord", Overlay },
    { "gameoverlayui.exe", "Steam overlay", Overlay },
    { "gameoverlayui64.exe", "Steam overlay", Overlay },
    { "rtss.exe", "RivaTuner Statistics Server", Overlay },
    { "encoderserver.exe", "RivaTuner Statistics Server", Overlay },
    { "msiafterburner.exe", "MSI Afterburner", Overlay },
    { "nvidia overlay.exe", "NVIDIA overlay and recording", Overlay },
    { "nvidia share.exe", "NVIDIA overlay and recording", Overlay },
    { "obs64.exe", "OBS Studio", Overlay },
    { "sharex.exe", "ShareX", Overlay },
    { "medal.exe", "Medal", Overlay },
    { "overwolf.exe", "Overwolf", Overlay },
    { "gamebar.exe", "Xbox Game Bar", Overlay },
    { "gamebarftserver.exe", "Xbox Game Bar", Overlay },
    { "bcastdvr.exe", "Xbox Game Bar recording", Overlay },
    { "eosoverlayrenderer-win64-shipping.exe", "Epic Games overlay", Overlay },
    { "wallpaper32.exe", "Wallpaper Engine" },
    { "wallpaper64.exe", "Wallpaper Engine" },

    { "audiodg.exe", "Windows audio", Audio },
    { "voicemeeter*.exe", "Voicemeeter", Audio },

    { "tiworker.exe", "Windows Update installing", Maintenance },
    { "trustedinstaller.exe", "Windows Update installing", Maintenance },
    { "mousocoreworker.exe", "Windows Update", Maintenance },
    { "usoclient.exe", "Windows Update", Maintenance },
    { "wuauclt.exe", "Windows Update", Maintenance },
    { "wuaucltcore.exe", "Windows Update", Maintenance },
    { "searchindexer.exe", "Windows Search indexing", Maintenance },
    { "searchprotocolhost.exe", "Windows Search indexing", Maintenance },
    { "searchfilterhost.exe", "Windows Search indexing", Maintenance },
    { "compattelrunner.exe", "Windows telemetry", Maintenance },
    { "defrag.exe", "Windows disk optimization", Maintenance },
    { "cleanmgr.exe", "Windows disk cleanup", Maintenance },
    { "mscorsvw.exe", ".NET compiling in the background", Maintenance },
    { "ngen.exe", ".NET compiling in the background", Maintenance },
    { "onedrive.exe", "OneDrive synchronization", Maintenance },

    { "memcompression", "Windows compressing memory", Memory },
    { "memory compression", "Windows compressing memory", Memory },

    { "vmmem*", "virtual machine" },
    { "vmwp.exe", "virtual machine" },
    { "dwm.exe", "Windows desktop" },
    { "csrss.exe", "Windows core" },
    { "system", "Windows kernel and drivers" },
    { "steam.exe", "Steam" },
    { "steamwebhelper.exe", "Steam" },
    { "epicgameslauncher.exe", "Epic Games Launcher" },
    { "nvcontainer.exe", "NVIDIA services" },
    { "wmiprvse.exe", "Windows management (WMI), at the request of another program" },
};

// ---- Functions -------------------------------------------------------------

constexpr KnownFunction kFunctions[] = {
    // The driver usually compiles inside these calls, unless the result is in its cache.
    { "d3d11.dll", "*::createvertexshader*", Shaders },
    { "d3d11.dll", "*::createpixelshader*", Shaders },
    { "d3d11.dll", "*::creategeometryshader*", Shaders },
    { "d3d11.dll", "*::createhullshader*", Shaders },
    { "d3d11.dll", "*::createdomainshader*", Shaders },
    { "d3d11.dll", "*::createcomputeshader*", Shaders },
    { "d3d12*.dll", "*::creategraphicspipelinestate*", Shaders },
    { "d3d12*.dll", "*::createcomputepipelinestate*", Shaders },
    { "d3d12*.dll", "*::createpipelinestate*", Shaders },
    { "d3d12*.dll", "*::createstateobject*", Shaders },
    { "vulkan-1.dll", "vkcreategraphicspipelines", Shaders },
    { "vulkan-1.dll", "vkcreatecomputepipelines", Shaders },
    { "vulkan-1.dll", "vkcreateraytracingpipelineskhr", Shaders },
    { "vulkan-1.dll", "vkcreateshadermodule", Shaders },

    { "coreclr.dll", "*gc_heap::*", GarbageCollection },
    { "clr.dll", "*gc_heap::*", GarbageCollection },
    { "mono-2.0*.dll", "mono_gc_collect*", GarbageCollection },

    { "ntoskrnl.exe", "mmaccessfault", Memory },         // memory used for the first time, or after Windows took it away
    { "ntoskrnl.exe", "kezeropages*", Memory },
    { "ntoskrnl.exe", "kezerosinglepage*", Memory },
    { "ntoskrnl.exe", "mizero*page*", Memory },
    { "ntoskrnl.exe", "ntallocatevirtualmemory*", Memory },
    { "ntoskrnl.exe", "ntfreevirtualmemory", Memory },
    { "ntoskrnl.exe", "mitrimworkingset*", Memory },
    { "ntoskrnl.exe", "miemptyworkingset*", Memory },
};

// ---- Files and threads -----------------------------------------------------

constexpr Known kFiles[] = {
    { "*\\pagefile.sys", "Windows page file" },
    { "*\\swapfile.sys", "Windows page file for apps" },
    { "*\\$mft", "list of files of the disk" },
    { "*\\$mftmirr", "list of files of the disk" },
    { "*\\$logfile", "journal of the file system" },
    { "*\\$bitmap", "map of free space of the disk" },
    { "*\\$extend\\*", "record keeping of the file system" },
    { "*\\nvidia\\dxcache\\*", "NVIDIA shader cache", Shaders },
    { "*\\nvidia\\glcache\\*", "NVIDIA shader cache", Shaders },
    { "*\\amd\\dxcache\\*", "AMD shader cache", Shaders },
    { "*\\amd\\dxccache\\*", "AMD shader cache", Shaders },
    { "*\\amd\\vkcache\\*", "AMD shader cache", Shaders },
    { "*\\intel\\shadercache\\*", "Intel shader cache", Shaders },
    { "*\\d3dscache\\*", "Windows shader cache", Shaders },
};

constexpr Known kThreads[] = {
    { ".net server gc", ".NET garbage collector", GarbageCollection },
    { ".net bgc", ".NET garbage collector", GarbageCollection },
};

std::string lowered(std::string_view text)
{
    std::string out(text);
    for (char& c : out) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return out;
}

const Known* find(std::span<const Known> table, std::string_view name)
{
    const std::string text = lowered(name);
    auto found = std::ranges::find_if(table, [&](const Known& known) { return matchesPattern(text, known.pattern); });
    return found == table.end() ? nullptr : &*found;
}
}

std::string_view activityKey(Activity activity)
{
    switch (activity)
    {
    case Shaders:           return "shaders";
    case GarbageCollection: return "gc";
    case Memory:            return "memory";
    case Antivirus:         return "antivirus";
    case AntiCheat:         return "anticheat";
    case Overlay:           return "overlay";
    case Audio:             return "audio";
    case Maintenance:       return "maintenance";
    case None:              break;
    }
    return "";
}

std::string_view activityTitle(Activity activity)
{
    switch (activity)
    {
    case Shaders:           return "Compiling shaders";
    case GarbageCollection: return "Garbage collection";
    case Memory:            return "Memory management";
    case Antivirus:         return "Antivirus";
    case AntiCheat:         return "Anti-cheat";
    case Overlay:           return "Overlay or capture";
    case Audio:             return "Audio";
    case Maintenance:       return "Windows maintenance";
    case None:              break;
    }
    return "";
}

bool matchesPattern(std::string_view text, std::string_view pattern)
{
    // On a mismatch, the last * takes one more character and the rest is tried again.
    size_t t = 0, p = 0, star = pattern.npos, taken = 0;
    while (t < text.size())
    {
        if (p < pattern.size() && pattern[p] == '*') { star = p++; taken = t; }
        else if (p < pattern.size() && pattern[p] == text[t]) { ++p; ++t; }
        else if (star != pattern.npos) { p = star + 1; t = ++taken; }
        else return false;
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

const Known* knownModule(std::string_view fileName) { return find(kModules, fileName); }
const Known* knownProcess(std::string_view name) { return find(kProcesses, name); }

const Known* knownFile(std::string_view path) { return find(kFiles, path); }
const Known* knownThread(std::string_view name) { return find(kThreads, name); }

const KnownFunction* knownFunction(std::string_view name)
{
    const size_t bang = name.find('!');
    if (bang == name.npos) return nullptr;
    const std::string module = lowered(name.substr(0, bang)), function = lowered(name.substr(bang + 1));
    auto found = std::ranges::find_if(kFunctions, [&](const KnownFunction& known) {
        return matchesPattern(module, known.module) && matchesPattern(function, known.function);
    });
    return found == std::end(kFunctions) ? nullptr : found;
}

bool hasKnownFunctions(std::string_view module)
{
    const std::string text = lowered(module);
    return std::ranges::any_of(kFunctions, [&](const KnownFunction& known) { return matchesPattern(text, known.module); });
}

std::string withLabel(std::string_view name, const Known* known)
{
    std::string text(name);
    if (known) text.append(" (").append(known->label).append(")");
    return text;
}

bool isWindowsKernel(std::string_view module)
{
    return equalsNoCase(module, "ntoskrnl.exe") || equalsNoCase(module, "hal.dll");
}

std::span<const Known> knownModules() { return kModules; }
std::span<const Known> knownProcesses() { return kProcesses; }
std::span<const Known> knownFiles() { return kFiles; }
std::span<const KnownFunction> knownFunctions() { return kFunctions; }
}
